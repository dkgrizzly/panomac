/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Macintosh SCSI Manager (_SCSIDispatch 0xA815) Shim for USB BOT Drives */

#include "usb9_state.h"
#include "usb_msc.h"

#define SCSI_TRAP_NUM      0x0015u

#define SC_RESET           0u
#define SC_GET             1u
#define SC_SELECT          2u
#define SC_CMD             3u
#define SC_COMPLETE        4u
#define SC_READ            5u
#define SC_WRITE           6u
#define SC_RBLIND          8u
#define SC_WBLIND          9u
#define SC_STAT            10u
#define SC_SEL_ATN         11u
#define SC_MSG_IN          12u
#define SC_MSG_OUT         13u

#define SC_NO_ERR          0
#define SC_COMM_ERR        (-2)
#define SC_PHASE_ERR       (-5)
#define SC_BAD_PARMS_ERR   (-4)

static inline uint32_t mac_get_tool_trap(uint16_t trap_num)
{
    register uint32_t d0 __asm__("d0") = (uint32_t)trap_num;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA746\n\t" /* _GetToolTrapAddress */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return a0;
}

static inline void mac_set_tool_trap(uint32_t addr, uint16_t trap_num)
{
    register uint32_t d0 __asm__("d0") = (uint32_t)trap_num;
    register uint32_t a0 __asm__("a0") = addr;
    __asm__ volatile (
        ".short 0xA647\n\t" /* _SetToolTrapAddress */
        : "+a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static int find_drive_by_scsi_id(const usb9_state_t *st, int16_t target_id)
{
    if (!st || target_id < 0 || target_id > 6)
        return -1;
    for (uint8_t i = 0u; i < st->drive_count && i < USB9_MAX_DRIVES; i++) {
        const usb_msc_drive_t *drv = &st->drives[i];
        if (drv->active && !drv->is_ufi && drv->scsi_id == (uint8_t)target_id)
            return (int)i;
    }
    return -1;
}

static uint32_t tib_measure_bytes(const uint8_t *tib_ptr)
{
    if (!tib_ptr)
        return 0u;
    const uint8_t *cur = tib_ptr;
    uint32_t total = 0u;
    for (uint32_t steps = 0u; steps < 64u; steps++) {
        uint16_t op = (uint16_t)(((uint16_t)cur[0] << 8) | cur[1]);
        uint32_t p2 = ((uint32_t)cur[6] << 24) | ((uint32_t)cur[7] << 16) |
                      ((uint32_t)cur[8] << 8)  | (uint32_t)cur[9];
        if (op == 7u || op == 8u)
            return total;
        if (op == 1u || op == 2u) {
            total += p2;
            cur += 10u;
        } else if (op == 5u) {
            uint32_t lcnt = p2;
            int32_t disp = (int32_t)(((uint32_t)cur[2] << 24) | ((uint32_t)cur[3] << 16) |
                                     ((uint32_t)cur[4] << 8)  | (uint32_t)cur[5]);
            if (lcnt > 1u && disp == -10) {
                uint32_t prev_p2 = ((uint32_t)(cur - 10)[6] << 24) | ((uint32_t)(cur - 10)[7] << 16) |
                                   ((uint32_t)(cur - 10)[8] << 8)  | (uint32_t)(cur - 10)[9];
                return total + (lcnt - 1u) * prev_p2;
            }
            cur += 10u;
        } else {
            cur += 10u;
        }
    }
    return total;
}

static int scsi_exec_drive_cmd(usb9_state_t *st, usb_msc_drive_t *drv,
                               const uint8_t *cdb, uint8_t cdb_len,
                               void *buf, uint32_t len, uint8_t dir_in)
{
    if (!drv->is_romdisk) {
        st->in_poll = 1u;
        int rc = usb_msc_scsi_cmd(st, drv, cdb, cdb_len, buf, len, dir_in);
        st->in_poll = 0u;
        return rc;
    }
    if (cdb_len == 0u)
        return -101;

    uint8_t op = cdb[0];
    uint8_t *out = (uint8_t *)buf;
    if (op == 0x00u) /* TEST UNIT READY */
        return 0;
    if (op == 0x03u && out) { /* REQUEST SENSE */
        uint32_t n = (len < 18u) ? len : 18u;
        for (uint32_t i = 0u; i < n; i++) out[i] = 0u;
        if (n > 0u) out[0] = 0x70u;
        return 0;
    }
    if (op == 0x12u && out) { /* INQUIRY */
        static const uint8_t inq_hdr[8] = { 0x00u, 0x00u, 0x02u, 0x02u, 31u, 0u, 0u, 0u };
        static const char id_str[25] = "PANOMAC ROM DISK        ";
        uint32_t n = (len < 36u) ? len : 36u;
        for (uint32_t i = 0u; i < n; i++) {
            if (i < 8u) out[i] = inq_hdr[i];
            else if (i < 32u) out[i] = (uint8_t)id_str[i - 8u];
            else out[i] = 0u;
        }
        return 0;
    }
    if (op == 0x25u && out && len >= 8u) { /* READ CAPACITY(10) */
        uint32_t last_lba = drv->block_count - 1u;
        out[0] = (uint8_t)(last_lba >> 24);
        out[1] = (uint8_t)(last_lba >> 16);
        out[2] = (uint8_t)(last_lba >> 8);
        out[3] = (uint8_t)(last_lba);
        out[4] = 0u; out[5] = 0u; out[6] = 0x02u; out[7] = 0u;
        return 0;
    }
    if ((op == 0x08u || op == 0x0Au) && cdb_len >= 6u && out) {
        uint32_t lba = ((uint32_t)(cdb[1] & 0x1Fu) << 16) | ((uint32_t)cdb[2] << 8) | cdb[3];
        uint32_t cnt = (cdb[4] == 0u) ? 256u : cdb[4];
        return (cnt * 512u <= len) ? usb9_romdisk_rw(lba, cnt, out, (op == 0x0Au) ? 1u : 0u) : -1;
    }
    if ((op == 0x28u || op == 0x2Au) && cdb_len >= 10u && out) {
        uint32_t lba = ((uint32_t)cdb[2] << 24) | ((uint32_t)cdb[3] << 16) |
                       ((uint32_t)cdb[4] << 8)  | (uint32_t)cdb[5];
        uint32_t cnt = ((uint32_t)cdb[7] << 8) | (uint32_t)cdb[8];
        return (cnt * 512u <= len) ? usb9_romdisk_rw(lba, cnt, out, (op == 0x2Au) ? 1u : 0u) : -1;
    }
    return -101;
}

static int exec_data_phase(usb9_state_t *st, const uint8_t *tib_ptr, uint8_t is_write)
{
    if (st->scsi.drive_idx < 0 || (uint8_t)st->scsi.drive_idx >= USB9_MAX_DRIVES || !st->scsi.cmd_pending)
        return SC_PHASE_ERR;

    usb_msc_drive_t *drv = &st->drives[(uint8_t)st->scsi.drive_idx];
    uint16_t op0 = (uint16_t)(((uint16_t)tib_ptr[0] << 8) | tib_ptr[1]);
    uint16_t op1 = (uint16_t)(((uint16_t)tib_ptr[10] << 8) | tib_ptr[11]);

    int rc;
    st->scsi.cmd_pending = 0u;
    /* Fast direct zero-copy path for simple [scInc(buf, len), scStop] TIBs */
    if (op0 == 1u && (op1 == 7u || op1 == 8u)) {
        uint8_t *buf = (uint8_t *)(uintptr_t)(
            ((uint32_t)tib_ptr[2] << 24) | ((uint32_t)tib_ptr[3] << 16) |
            ((uint32_t)tib_ptr[4] << 8)  | (uint32_t)tib_ptr[5]);
        uint32_t len = ((uint32_t)tib_ptr[6] << 24) | ((uint32_t)tib_ptr[7] << 16) |
                       ((uint32_t)tib_ptr[8] << 8)  | (uint32_t)tib_ptr[9];
        rc = scsi_exec_drive_cmd(st, drv, st->scsi.cdb, st->scsi.cdb_len,
                                 buf, len, is_write ? 0u : 1u);
    } else {
        uint32_t need = tib_measure_bytes(tib_ptr);
        uint32_t xfer = (need > 512u) ? 512u : need;
        if (is_write && xfer > 0u) {
            uint32_t out_b = 0u;
            if (usb_scsi_run_tib(tib_ptr, st->sec_buf, xfer, 1u, &out_b) < 0)
                return SC_COMM_ERR;
        }
        rc = scsi_exec_drive_cmd(st, drv, st->scsi.cdb, st->scsi.cdb_len,
                                 xfer ? st->sec_buf : 0, xfer, is_write ? 0u : 1u);
        if (rc == 0 && !is_write && xfer > 0u) {
            uint32_t out_b = 0u;
            if (usb_scsi_run_tib(tib_ptr, st->sec_buf, xfer, 0u, &out_b) < 0)
                return SC_COMM_ERR;
        }
    }

    if (rc == -101 || rc < -100) {
        st->scsi.last_stat = 0x0002; /* Check Condition */
        st->scsi.last_msg  = 0x0000;
        return SC_NO_ERR;
    } else if (rc < 0) {
        st->scsi.last_stat = 0x0000;
        return SC_COMM_ERR;
    }
    st->scsi.last_stat = 0x0000;
    st->scsi.last_msg  = 0x0000;
    return SC_NO_ERR;
}

void usb9_scsi_install(usb9_state_t *st, void *tramp_fn)
{
    if (!st || !tramp_fn || st->scsi.orig_dispatch != 0u)
        return;

    st->scsi.orig_dispatch = mac_get_tool_trap(SCSI_TRAP_NUM);
    st->scsi.selected_id   = -1;
    st->scsi.drive_idx     = -1;

    /* 12-byte 68020 trampoline:
     *   0x2F3C, st_hi, st_lo    ; move.l #st, -(%sp)
     *   0x4EF9, fn_hi, fn_lo    ; jmp    tramp_fn
     */
    uint32_t st_addr = (uint32_t)(uintptr_t)st;
    uint32_t fn_addr = (uint32_t)(uintptr_t)tramp_fn;
    st->scsi.stub[0] = 0x2F3Cu;
    st->scsi.stub[1] = (uint16_t)(st_addr >> 16);
    st->scsi.stub[2] = (uint16_t)(st_addr & 0xFFFFu);
    st->scsi.stub[3] = 0x4EF9u;
    st->scsi.stub[4] = (uint16_t)(fn_addr >> 16);
    st->scsi.stub[5] = (uint16_t)(fn_addr & 0xFFFFu);

    mac_set_tool_trap((uint32_t)(uintptr_t)&st->scsi.stub[0], SCSI_TRAP_NUM);
}

void usb9_scsi_uninstall(usb9_state_t *st)
{
    if (!st || st->scsi.orig_dispatch == 0u)
        return;
    mac_set_tool_trap(st->scsi.orig_dispatch, SCSI_TRAP_NUM);
    st->scsi.orig_dispatch = 0u;
}

/* Returns bytes to add to SP starting at &st (6 + arg_bytes), or -1 to pass through */
int32_t usb9_scsi_dispatch_c(usb9_state_t *st, uint8_t *frame)
{
    uint32_t ret_pc   = *(uint32_t *)(frame + 0u);
    uint16_t selector = *(uint16_t *)(frame + 4u);
    uint32_t arg_bytes = 0u;
    int16_t  err = SC_NO_ERR;

    if (!st)
        return -1;

    /* Determine exact Pascal argument byte count and whether we own the transaction */
    switch (selector) {
    case SC_RESET:
        arg_bytes            = 0u;
        st->scsi.busy        = 0u;
        st->scsi.selected_id = -1;
        st->scsi.drive_idx   = -1;
        st->scsi.cmd_pending = 0u;
        err = SC_NO_ERR;
        break;

    case SC_GET:
        arg_bytes = 0u;
        if (st->scsi.busy) {
            err = -1; /* scArbNBErr */
        } else {
            st->scsi.busy        = 1u;
            st->scsi.selected_id = -1;
            st->scsi.drive_idx   = -1;
            err = SC_NO_ERR;
        }
        break;

    case SC_SELECT:
    case SC_SEL_ATN: {
        arg_bytes = 2u;
        int16_t target_id = *(int16_t *)(frame + 6u);
        int idx = find_drive_by_scsi_id(st, target_id);
        if (idx >= 0) {
            st->scsi.selected_id = (int8_t)target_id;
            st->scsi.drive_idx   = (int8_t)idx;
            st->scsi.busy        = 1u;
            st->scsi.cmd_pending = 0u;
            err = SC_NO_ERR;
        } else {
            st->scsi.selected_id = -1;
            st->scsi.drive_idx   = -1;
            st->scsi.busy        = 0u;
            err = SC_COMM_ERR;
        }
        break;
    }

    case SC_CMD: {
        arg_bytes = 6u;
        if (st->scsi.drive_idx < 0)
            goto passthrough;
        int16_t count = *(int16_t *)(frame + 6u);
        const uint8_t *cdb = (const uint8_t *)(uintptr_t)(*(uint32_t *)(frame + 8u));
        if (!cdb || count <= 0 || count > 16) {
            err = SC_BAD_PARMS_ERR;
            break;
        }
        st->scsi.cdb_len = (uint8_t)count;
        for (int16_t i = 0; i < count; i++)
            st->scsi.cdb[i] = cdb[i];
        st->scsi.cmd_pending = 1u;
        st->scsi.last_stat   = 0;
        st->scsi.last_msg    = 0;
        err = SC_NO_ERR;
        break;
    }

    case SC_READ:
    case SC_RBLIND: {
        arg_bytes = 4u;
        if (st->scsi.drive_idx < 0)
            goto passthrough;
        const uint8_t *tib = (const uint8_t *)(uintptr_t)(*(uint32_t *)(frame + 6u));
        err = (int16_t)exec_data_phase(st, tib, 0u);
        break;
    }

    case SC_WRITE:
    case SC_WBLIND: {
        arg_bytes = 4u;
        if (st->scsi.drive_idx < 0)
            goto passthrough;
        const uint8_t *tib = (const uint8_t *)(uintptr_t)(*(uint32_t *)(frame + 6u));
        err = (int16_t)exec_data_phase(st, tib, 1u);
        break;
    }

    case SC_COMPLETE: {
        arg_bytes = 12u;
        if (st->scsi.drive_idx < 0)
            goto passthrough;
        int16_t *msg_ptr  = (int16_t *)(uintptr_t)(*(uint32_t *)(frame + 10u));
        int16_t *stat_ptr = (int16_t *)(uintptr_t)(*(uint32_t *)(frame + 14u));

        if (st->scsi.cmd_pending) {
            usb_msc_drive_t *drv = &st->drives[(uint8_t)st->scsi.drive_idx];
            st->scsi.cmd_pending = 0u;
            int rc = scsi_exec_drive_cmd(st, drv, st->scsi.cdb, st->scsi.cdb_len, 0, 0u, 0u);
            if (rc <= -100) {
                st->scsi.last_stat = 0x0002;
                err = SC_NO_ERR;
            } else if (rc < 0) {
                err = SC_COMM_ERR;
            }
        }
        if (stat_ptr) *stat_ptr = st->scsi.last_stat;
        if (msg_ptr)  *msg_ptr  = st->scsi.last_msg;
        st->scsi.busy        = 0u;
        st->scsi.selected_id = -1;
        st->scsi.drive_idx   = -1;
        break;
    }

    case SC_STAT:
        arg_bytes = 0u;
        err = st->scsi.busy ? 0x0040 : 0x0000;
        break;

    case SC_MSG_IN: {
        arg_bytes = 4u;
        if (st->scsi.drive_idx < 0)
            goto passthrough;
        int16_t *mp = (int16_t *)(uintptr_t)(*(uint32_t *)(frame + 6u));
        if (mp) *mp = st->scsi.last_msg;
        err = SC_NO_ERR;
        break;
    }

    case SC_MSG_OUT:
        arg_bytes = 2u;
        if (st->scsi.drive_idx < 0)
            goto passthrough;
        err = SC_NO_ERR;
        break;

    default:
        goto passthrough;
    }

    *(int16_t *)(frame + 6u + arg_bytes)  = err;
    *(uint32_t *)(frame + 2u + arg_bytes) = ret_pc;
    return (int32_t)(6u + arg_bytes);

passthrough:
    *(uint32_t *)(frame - 4u) = st->scsi.orig_dispatch;
    return -1;
}
