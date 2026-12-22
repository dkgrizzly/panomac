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

#define SC_NO_ERR           0
#define SC_COMM_ERR         (-2)
#define SC_BAD_PARMS_ERR    (-4)
#define SC_PHASE_ERR        (-5)

/* NCR 53C80 CBSR-style phase bits reported by SCSIStat() */
#define SCSI_PHASE_FREE     0x0000u
#define SCSI_PHASE_BSY      0x0040u
#define SCSI_PHASE_DATA_OUT 0x0060u /* BSY | REQ */
#define SCSI_PHASE_DATA_IN  0x0064u /* BSY | REQ | I/O */
#define SCSI_PHASE_CMD      0x0068u /* BSY | REQ | C/D */
#define SCSI_PHASE_STATUS   0x006Cu /* BSY | REQ | C/D | I/O */
#define SCSI_PHASE_MSG_OUT  0x0078u /* BSY | REQ | MSG | C/D */
#define SCSI_PHASE_MSG_IN   0x007Cu /* BSY | REQ | MSG | C/D | I/O */

static uint32_t tib_rd32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static void tib_wr32be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static uint16_t tib_rd16be(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static int scsi_decode_rw(const uint8_t *cdb, uint8_t cdb_len,
                          uint32_t *out_lba, uint32_t *out_cnt, uint8_t *out_is_wr)
{
    if (!cdb || cdb_len == 0u)
        return 0;
    uint8_t op = cdb[0];
    if ((op == 0x08u || op == 0x0Au) && cdb_len >= 6u) {
        *out_lba   = ((uint32_t)(cdb[1] & 0x1Fu) << 16) | ((uint32_t)cdb[2] << 8) | cdb[3];
        *out_cnt   = (cdb[4] == 0u) ? 256u : cdb[4];
        *out_is_wr = (op == 0x0Au) ? 1u : 0u;
        return 1;
    }
    if ((op == 0x28u || op == 0x2Au || op == 0x2Eu) && cdb_len >= 10u) {
        *out_lba   = tib_rd32be(cdb + 2u);
        *out_cnt   = ((uint32_t)cdb[7] << 8) | cdb[8];
        *out_is_wr = (op == 0x28u) ? 0u : 1u;
        return 1;
    }
    if (op == 0x2Fu && cdb_len >= 10u && (cdb[1] & 0x02u) != 0u) {
        *out_lba   = tib_rd32be(cdb + 2u);
        *out_cnt   = ((uint32_t)cdb[7] << 8) | cdb[8];
        *out_is_wr = 2u; /* VERIFY(10) BYTCHK=1 Data-Out compare */
        return 1;
    }
    return 0;
}

static void scsi_log_err(uint8_t op, int rc)
{
    usb_uart_puts("USB: SCSI op=");
    usb_uart_hex(op, 2u);
    usb_uart_puts(" rc=-");
    usb_uart_dec((uint32_t)(-rc));
    usb_uart_puts("\r\n");
}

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
    if (st->scsi.rd_boot_defer_scsi && !usb9_vol_mounted())
        return -1;
    for (uint8_t i = 0u; i < st->drive_count && i < USB9_MAX_DRIVES; i++) {
        const usb_msc_drive_t *drv = &st->drives[i];
        if (drv->active && !drv->is_ufi && drv->scsi_id == (uint8_t)target_id)
            return (int)i;
    }
    return -1;
}

static int scsi_build_inquiry(const usb_msc_drive_t *drv, uint8_t lun,
                              const uint8_t *cdb, uint8_t cdb_len,
                              uint8_t *out, uint32_t max_len, uint16_t *out_len,
                              uint8_t *out_sk, uint8_t *out_asc)
{
    if (!drv || !out || !out_len || cdb_len < 6u)
        return -101;

    uint32_t alloc = cdb[4];
    uint8_t  pdt   = (lun == 0u) ? 0x00u : 0x7Fu;
    uint8_t  tmp[36];
    for (uint32_t i = 0u; i < sizeof(tmp); i++)
        tmp[i] = 0u;

    uint32_t avail = 0u;
    if (cdb[1] & 1u) { /* EVPD */
        uint8_t page = cdb[2];
        if (page == 0x00u) {
            tmp[0] = pdt;
            tmp[1] = 0x00u;
            tmp[2] = 0x00u;
            tmp[3] = 0x02u;
            tmp[4] = 0x00u;
            tmp[5] = 0x80u;
            avail  = 6u;
        } else if (page == 0x80u) {
            tmp[0]  = pdt;
            tmp[1]  = 0x80u;
            tmp[2]  = 0x00u;
            tmp[3]  = 0x08u;
            tmp[4]  = 'P'; tmp[5]  = 'M'; tmp[6]  = 'U'; tmp[7]  = 'S';
            tmp[8]  = 'B'; tmp[9]  = '0'; tmp[10] = '0';
            tmp[11] = (uint8_t)('0' + (drv->scsi_id & 7u));
            avail   = 12u;
        } else {
            if (out_sk)  *out_sk  = 0x05u;
            if (out_asc) *out_asc = 0x24u;
            return -101;
        }
    } else {
        tmp[0] = pdt;
        tmp[1] = 0x00u; /* RMB=0 fixed disk */
        tmp[2] = 0x02u; /* SCSI-2 */
        tmp[3] = 0x02u;
        tmp[4] = 31u;

        for (uint32_t i = 0u; i < 8u; i++) {
            uint8_t ch = (uint8_t)drv->vendor[i];
            tmp[8u + i] = (ch >= 0x20u && ch <= 0x7Eu) ? ch : (uint8_t)' ';
        }
        for (uint32_t i = 0u; i < 16u; i++) {
            uint8_t ch = (uint8_t)drv->product[i];
            tmp[16u + i] = (ch >= 0x20u && ch <= 0x7Eu) ? ch : (uint8_t)' ';
        }
        uint8_t rev_nonempty = 0u;
        for (uint32_t i = 0u; i < 4u; i++) {
            uint8_t ch = (uint8_t)drv->rev[i];
            if (ch > 0x20u && ch <= 0x7Eu)
                rev_nonempty = 1u;
            tmp[32u + i] = (ch >= 0x20u && ch <= 0x7Eu) ? ch : (uint8_t)' ';
        }
        if (!rev_nonempty) {
            tmp[32] = '1'; tmp[33] = '.'; tmp[34] = '0'; tmp[35] = '0';
        }
        avail = 36u;
    }

    uint32_t n = (avail < alloc) ? avail : alloc;
    if (n > max_len)
        n = max_len;
    for (uint32_t i = 0u; i < n; i++)
        out[i] = tmp[i];
    *out_len = (uint16_t)n;
    return 0;
}

static int scsi_build_mode_sense(const usb_msc_drive_t *drv, const uint8_t *cdb,
                                 uint8_t cdb_len, uint8_t *out, uint32_t max_len,
                                 uint16_t *out_len)
{
    uint8_t is10 = (cdb[0] == 0x5Au) ? 1u : 0u;
    if (!out || !out_len || cdb_len < (is10 ? 10u : 6u))
        return -101;

    uint8_t  dbd   = (uint8_t)((cdb[1] >> 3) & 1u);
    uint8_t  pc    = (uint8_t)((cdb[2] >> 6) & 3u);
    uint8_t  page  = (uint8_t)(cdb[2] & 0x3Fu);
    uint32_t alloc = is10 ? (((uint32_t)cdb[7] << 8) | cdb[8]) : cdb[4];

    uint8_t ms[160];
    for (uint32_t i = 0u; i < sizeof(ms); i++)
        ms[i] = 0u;

    uint32_t pos = is10 ? 8u : 4u;
    uint32_t blks = drv ? drv->block_count : 0u;
    if (!dbd) {
        /* SCSI-2 short block descriptor block count is 24-bit max (0xFFFFFF) */
        uint32_t bd_blks = (blks > 0x00FFFFFFu) ? 0x00FFFFFFu : blks;
        ms[pos + 1u] = (uint8_t)(bd_blks >> 16);
        ms[pos + 2u] = (uint8_t)(bd_blks >> 8);
        ms[pos + 3u] = (uint8_t)(bd_blks);
        ms[pos + 6u] = 0x02u; /* 512 bytes/sector */
        pos += 8u;
    }

    if (page == 0x01u || page == 0x3Fu) {
        ms[pos + 0u] = 0x01u;
        ms[pos + 1u] = 0x0Au;
        if (pc != 1u) {
            ms[pos + 3u] = 0x03u;
            ms[pos + 8u] = 0x03u;
        }
        pos += 12u;
    }
    if (page == 0x02u || page == 0x3Fu) {
        ms[pos + 0u] = 0x02u;
        ms[pos + 1u] = 0x0Eu;
        pos += 16u;
    }
    if (page == 0x03u || page == 0x3Fu) {
        ms[pos + 0u]  = 0x03u;
        ms[pos + 1u]  = 0x16u;
        if (pc != 1u) {
            ms[pos + 11u] = 64u;   /* 64 sectors/track */
            ms[pos + 12u] = 0x02u; /* 512 bytes/sector */
            ms[pos + 15u] = 1u;    /* interleave 1 */
            ms[pos + 20u] = 0x40u; /* soft sectored */
        }
        pos += 24u;
    }
    if (page == 0x04u || page == 0x3Fu) {
        uint32_t cyls = blks >> 10; /* 16 heads * 64 spt = 1024 sectors/cyl */
        if (cyls == 0u)
            cyls = 1u;
        if (cyls > 0x00FFFFFFu)
            cyls = 0x00FFFFFFu;
        ms[pos + 0u]  = 0x04u;
        ms[pos + 1u]  = 0x16u;
        if (pc != 1u) {
            ms[pos + 2u]  = (uint8_t)(cyls >> 16);
            ms[pos + 3u]  = (uint8_t)(cyls >> 8);
            ms[pos + 4u]  = (uint8_t)(cyls);
            ms[pos + 5u]  = 16u;
            ms[pos + 20u] = 0x0Eu; /* 3600 RPM */
            ms[pos + 21u] = 0x10u;
        }
        pos += 24u;
    }
    if (page == 0x08u || page == 0x3Fu) {
        ms[pos + 0u] = 0x08u;
        ms[pos + 1u] = 0x0Au;
        if (pc != 1u)
            ms[pos + 2u] = 0x04u; /* WCE=1 */
        pos += 12u;
    }
    if (page == 0x30u || page == 0x3Fu) {
        static const char apple_id[29] = "APPLE COMPUTER, INC.        ";
        ms[pos + 0u] = 0x30u;
        ms[pos + 1u] = 0x1Cu;
        if (pc != 1u) {
            for (uint32_t i = 0u; i < 28u; i++)
                ms[pos + 2u + i] = (uint8_t)apple_id[i];
        }
        pos += 30u;
    }

    uint32_t bd_len = dbd ? 0u : 8u;
    if (is10) {
        ms[0] = (uint8_t)((pos - 2u) >> 8);
        ms[1] = (uint8_t)(pos - 2u);
        ms[3] = drv->write_prot ? 0x80u : 0x00u;
        ms[7] = (uint8_t)bd_len;
    } else {
        ms[0] = (uint8_t)(pos - 1u);
        ms[2] = drv->write_prot ? 0x80u : 0x00u;
        ms[3] = (uint8_t)bd_len;
    }

    uint32_t n = (pos < alloc) ? pos : alloc;
    if (n > max_len)
        n = max_len;
    for (uint32_t i = 0u; i < n; i++)
        out[i] = ms[i];
    *out_len = (uint16_t)n;
    return 0;
}

static void scsi_prepare_cmd(usb9_state_t *st, usb_msc_drive_t *drv)
{
    const uint8_t *cdb     = st->scsi.cdb;
    uint8_t        cdb_len = st->scsi.cdb_len;
    uint8_t        op      = cdb[0];

    st->scsi.resp_active = 0u;
    st->scsi.resp_len    = 0u;
    st->scsi.resp_off    = 0u;
    st->scsi.cmd_pending = 0u;
    st->scsi.last_stat   = 0x0000;
    st->scsi.last_msg    = 0x0000;
    if (op != 0x03u) {
        drv->last_sense_key = 0u;
        drv->last_sense_asc = 0u;
    }

    uint8_t lun = st->scsi.lun ? st->scsi.lun : (uint8_t)((cdb[1] >> 5) & 7u);

    if (op == 0x12u) { /* INQUIRY */
        uint16_t rlen = 0u;
        uint8_t  sk   = 0x05u, asc = 0x24u;
        int rc = scsi_build_inquiry(drv, lun, cdb, cdb_len,
                                    st->scsi.resp_buf, (uint32_t)sizeof(st->scsi.resp_buf),
                                    &rlen, &sk, &asc);
        if (rc < 0) {
            st->scsi.last_stat = 0x0002;
            st->scsi.sense_key = sk;
            st->scsi.sense_asc = asc;
            st->scsi.phase     = SCSI_PHASE_STATUS;
            return;
        }
        st->scsi.sense_key   = 0u;
        st->scsi.sense_asc   = 0u;
        st->scsi.resp_len    = rlen;
        st->scsi.resp_active = (rlen > 0u) ? 1u : 0u;
        st->scsi.phase       = (rlen > 0u) ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
        return;
    }

    if (op == 0x03u) { /* REQUEST SENSE */
        uint32_t alloc = (cdb_len >= 5u) ? cdb[4] : 18u;
        uint32_t n = (alloc < 18u) ? alloc : 18u;
        if (n > (uint32_t)sizeof(st->scsi.resp_buf))
            n = (uint32_t)sizeof(st->scsi.resp_buf);
        for (uint32_t i = 0u; i < n; i++)
            st->scsi.resp_buf[i] = 0u;
        if (n > 0u)  st->scsi.resp_buf[0]  = 0x70u;
        if (n > 2u)  st->scsi.resp_buf[2]  = st->scsi.sense_key;
        if (n > 7u)  st->scsi.resp_buf[7]  = 10u;
        if (n > 12u) st->scsi.resp_buf[12] = st->scsi.sense_asc;
        st->scsi.sense_key   = 0u;
        st->scsi.sense_asc   = 0u;
        st->scsi.resp_len    = (uint16_t)n;
        st->scsi.resp_active = (n > 0u) ? 1u : 0u;
        st->scsi.phase       = (n > 0u) ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
        return;
    }

    if (lun != 0u) {
        st->scsi.last_stat = 0x0002;
        st->scsi.sense_key = 0x05u; /* ILLEGAL REQUEST */
        st->scsi.sense_asc = 0x25u; /* LOGICAL UNIT NOT SUPPORTED */
        st->scsi.phase     = SCSI_PHASE_STATUS;
        return;
    }

    uint32_t lba = 0u, cnt = 0u;
    uint8_t  is_wr = 0u;
    if (scsi_decode_rw(cdb, cdb_len, &lba, &cnt, &is_wr)) {
        st->scsi.sense_key   = 0u;
        st->scsi.sense_asc   = 0u;
        st->scsi.cmd_pending = (cnt > 0u) ? 1u : 0u;
        st->scsi.phase       = (cnt > 0u)
                             ? (is_wr ? SCSI_PHASE_DATA_OUT : SCSI_PHASE_DATA_IN)
                             : SCSI_PHASE_STATUS;
        return;
    }

    if (op == 0x25u) { /* READ CAPACITY(10) */
        uint32_t blks     = drv->block_count;
        uint32_t last_lba = (blks > 0u) ? (blks - 1u) : 0u;
        st->scsi.resp_buf[0] = (uint8_t)(last_lba >> 24);
        st->scsi.resp_buf[1] = (uint8_t)(last_lba >> 16);
        st->scsi.resp_buf[2] = (uint8_t)(last_lba >> 8);
        st->scsi.resp_buf[3] = (uint8_t)(last_lba);
        st->scsi.resp_buf[4] = 0u;
        st->scsi.resp_buf[5] = 0u;
        st->scsi.resp_buf[6] = 0x02u;
        st->scsi.resp_buf[7] = 0u;
        st->scsi.sense_key   = 0u;
        st->scsi.sense_asc   = 0u;
        st->scsi.resp_len    = 8u;
        st->scsi.resp_active = 1u;
        st->scsi.phase       = SCSI_PHASE_DATA_IN;
        return;
    }

    if (op == 0x1Au || op == 0x5Au) { /* MODE SENSE(6)/(10) */
        uint16_t rlen = 0u;
        if (scsi_build_mode_sense(drv, cdb, cdb_len, st->scsi.resp_buf,
                                  (uint32_t)sizeof(st->scsi.resp_buf), &rlen) < 0) {
            st->scsi.last_stat = 0x0002;
            st->scsi.sense_key = 0x05u;
            st->scsi.sense_asc = 0x24u;
            st->scsi.phase     = SCSI_PHASE_STATUS;
            return;
        }
        st->scsi.sense_key   = 0u;
        st->scsi.sense_asc   = 0u;
        st->scsi.resp_len    = rlen;
        st->scsi.resp_active = (rlen > 0u) ? 1u : 0u;
        st->scsi.phase       = (rlen > 0u) ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
        return;
    }

    if (op == 0x37u && cdb_len >= 10u) { /* READ DEFECT DATA(10) */
        uint32_t alloc = ((uint32_t)cdb[7] << 8) | cdb[8];
        uint32_t n = (alloc < 4u) ? alloc : 4u;
        st->scsi.resp_buf[0] = 0x00u;
        st->scsi.resp_buf[1] = (uint8_t)(cdb[2] & 0x1Fu);
        st->scsi.resp_buf[2] = 0x00u;
        st->scsi.resp_buf[3] = 0x00u;
        st->scsi.sense_key   = 0u;
        st->scsi.sense_asc   = 0u;
        st->scsi.resp_len    = (uint16_t)n;
        st->scsi.resp_active = (n > 0u) ? 1u : 0u;
        st->scsi.phase       = (n > 0u) ? SCSI_PHASE_DATA_IN : SCSI_PHASE_STATUS;
        return;
    }

    /* Data-OUT control/configuration commands */
    if (op == 0x15u || op == 0x55u || op == 0x07u || op == 0x1Du || op == 0x3Bu) {
        uint32_t plen = 0u;
        if (op == 0x15u && cdb_len >= 5u)      plen = cdb[4];
        else if (op == 0x55u && cdb_len >= 9u) plen = ((uint32_t)cdb[7] << 8) | cdb[8];
        else if (op == 0x07u)                  plen = 4u;
        else if (op == 0x1Du && cdb_len >= 5u) plen = ((uint32_t)cdb[3] << 8) | cdb[4];
        else if (op == 0x3Bu && cdb_len >= 9u) plen = ((uint32_t)cdb[6] << 16) | ((uint32_t)cdb[7] << 8) | cdb[8];

        st->scsi.sense_key   = 0u;
        st->scsi.sense_asc   = 0u;
        st->scsi.cmd_pending = (plen > 0u) ? 1u : 0u;
        st->scsi.phase       = (plen > 0u) ? SCSI_PHASE_DATA_OUT : SCSI_PHASE_STATUS;
        return;
    }

    /* No-data commands (TUR, Rezero, Format Unit, Start/Stop, Prevent/Allow, Verify, Sync Cache) */
    if (op == 0x00u || op == 0x01u || op == 0x04u || op == 0x1Bu ||
        op == 0x1Eu || op == 0x2Fu || op == 0x35u) {
        if (op == 0x1Bu && cdb_len >= 5u && (cdb[4] & 0x02u) != 0u) {
            usb_uart_puts("USB: LoEj id=");
            usb_uart_dec(drv->scsi_id);
            usb_uart_puts("\r\n");
        }
        if (!drv->media_present) {
            st->scsi.last_stat = 0x0002;
            st->scsi.sense_key = 0x02u; /* NOT READY */
            st->scsi.sense_asc = 0x3Au; /* MEDIUM NOT PRESENT */
        } else {
            st->scsi.sense_key = 0u;
            st->scsi.sense_asc = 0u;
        }
        st->scsi.phase = SCSI_PHASE_STATUS;
        return;
    }

    if (st->scsi.dbg_unk_logs < 32u) {
        st->scsi.dbg_unk_logs++;
        usb_uart_puts("USB: SCSI unk op=");
        usb_uart_hex(op, 2u);
        usb_uart_puts(" id=");
        usb_uart_dec(drv->scsi_id);
        usb_uart_puts("\r\n");
    }
    st->scsi.last_stat = 0x0002;
    st->scsi.sense_key = 0x05u; /* ILLEGAL REQUEST */
    st->scsi.sense_asc = 0x20u; /* INVALID COMMAND OPERATION CODE */
    st->scsi.phase     = SCSI_PHASE_STATUS;
}

static int exec_buffered_read(usb9_state_t *st, uint8_t *tib_ptr)
{
    uint32_t need  = usb_scsi_tib_measure(tib_ptr);
    uint32_t avail = (st->scsi.resp_off < st->scsi.resp_len)
                   ? (uint32_t)(st->scsi.resp_len - st->scsi.resp_off)
                   : 0u;
    uint32_t to_send = (need < avail) ? need : avail;

    if (to_send > 0u) {
        usb_tib_cursor_t cur;
        uint32_t out_b = 0u;
        usb_scsi_tib_init(&cur, tib_ptr);
        if (usb_scsi_tib_step(&cur, st->scsi.resp_buf + st->scsi.resp_off, to_send, 0u, &out_b) < 0)
            return SC_COMM_ERR;
        st->scsi.resp_off = (uint16_t)(st->scsi.resp_off + to_send);
    }

    if (st->scsi.resp_off >= st->scsi.resp_len) {
        st->scsi.resp_active = 0u;
        st->scsi.phase       = SCSI_PHASE_STATUS;
    } else {
        st->scsi.phase       = SCSI_PHASE_DATA_IN;
    }
    st->scsi.last_stat = 0x0000;
    st->scsi.last_msg  = 0x0000;
    return (need > avail) ? SC_PHASE_ERR : SC_NO_ERR;
}

static int scsi_exec_rw(usb9_state_t *st, usb_msc_drive_t *drv,
                        uint32_t lba, uint32_t cnt, uint8_t is_wr, void *buf)
{
    if (cnt == 0u)
        return 0;
    if (!buf || lba >= drv->block_count || cnt > (drv->block_count - lba))
        return -101;
    int rc;
    usb9_led_scsi_io(st, is_wr);
    if (drv->is_romdisk) {
        rc = usb9_romdisk_rw(lba, cnt, buf, is_wr);
    } else {
        st->in_poll = 1u;
        rc = usb_msc_rw_blocks(st, drv, lba, cnt, buf, is_wr ? 0u : 1u);
        if (rc == 0 && is_wr && lba <= 64u)
            usb_msc_refresh_apm(st, drv);
        st->in_poll = 0u;
        if (rc < 0 && rc > -100)
            scsi_log_err(is_wr ? 0x2Au : 0x28u, rc);
    }
    if (st)
        st->scsi_led_ticks = USB9_SCSI_LED_HOLD_TICKS;
    return rc;
}

static int scsi_exec_drive_cmd(usb9_state_t *st, usb_msc_drive_t *drv,
                               const uint8_t *cdb, uint8_t cdb_len,
                               void *buf, uint32_t len, uint8_t dir_in)
{
    (void)dir_in;
    if (!drv || cdb_len == 0u)
        return -101;

    uint32_t lba = 0u, cnt = 0u;
    uint8_t  is_wr = 0u;

    if (scsi_decode_rw(cdb, cdb_len, &lba, &cnt, &is_wr)) {
        if (is_wr == 2u || cnt > (len >> 9))
            return -101;
        return scsi_exec_rw(st, drv, lba, cnt, is_wr, buf);
    }

    uint8_t op = cdb[0];
    if (op == 0x15u || op == 0x55u || op == 0x07u || op == 0x1Du || op == 0x3Bu)
        return 0;

    return -101;
}

static int exec_rw_streaming(usb9_state_t *st, usb_msc_drive_t *drv,
                             uint8_t *tib_ptr, uint32_t lba, uint32_t cnt, uint8_t is_wr)
{
    if (cnt == 0u)
        return 0;
    if (lba >= drv->block_count || cnt > (drv->block_count - lba))
        return -101;

    usb_tib_cursor_t cur;
    usb_scsi_tib_init(&cur, tib_ptr);
    st->in_poll = 1u;
    usb9_led_scsi_io(st, (is_wr == 1u) ? 1u : 0u);

    int rc = 0;
    for (uint32_t s = 0u; s < cnt; s++) {
        uint32_t got = 0u;
        if (is_wr == 1u) {
            for (uint32_t i = 0u; i < 512u; i++)
                st->sec_buf[i] = 0u;
            if (usb_scsi_tib_step(&cur, st->sec_buf, 512u, 1u, &got) < 0) {
                rc = -2;
                break;
            }
            rc = drv->is_romdisk ? usb9_romdisk_rw(lba + s, 1u, st->sec_buf, 1u)
                                 : usb_msc_rw_blocks(st, drv, lba + s, 1u, st->sec_buf, 0u);
            if (rc < 0)
                break;
        } else {
            rc = drv->is_romdisk ? usb9_romdisk_rw(lba + s, 1u, st->sec_buf, 0u)
                                 : usb_msc_rw_blocks(st, drv, lba + s, 1u, st->sec_buf, 1u);
            if (rc < 0)
                break;
            int trc = usb_scsi_tib_step(&cur, st->sec_buf, 512u, (is_wr == 2u) ? 2u : 0u, &got);
            if (trc == -101) {
                drv->last_sense_key = 0x0Eu;
                drv->last_sense_asc = 0x1Du;
                rc = -101;
                break;
            }
            if (trc < 0) {
                rc = -2;
                break;
            }
        }
    }
    if (rc == 0 && is_wr == 1u && !drv->is_romdisk && lba <= 64u)
        usb_msc_refresh_apm(st, drv);
    st->scsi_led_ticks = USB9_SCSI_LED_HOLD_TICKS;
    st->in_poll = 0u;
    if (rc < 0 && rc > -100)
        scsi_log_err((is_wr == 1u) ? 0x2Au : 0x28u, rc);
    return rc;
}

static int exec_data_phase(usb9_state_t *st, uint8_t *tib_ptr, uint8_t is_write)
{
    if (st->scsi.drive_idx < 0 || (uint8_t)st->scsi.drive_idx >= USB9_MAX_DRIVES || !st->scsi.cmd_pending)
        return SC_PHASE_ERR;

    usb_msc_drive_t *drv = &st->drives[(uint8_t)st->scsi.drive_idx];
    uint16_t op0 = tib_rd16be(tib_ptr + 0u);
    uint16_t op1 = tib_rd16be(tib_ptr + 10u);
    uint16_t op2 = tib_rd16be(tib_ptr + 20u);

    uint32_t lba = 0u, cnt = 0u;
    uint8_t  cdb_wr = 0u;
    int      is_rw = scsi_decode_rw(st->scsi.cdb, st->scsi.cdb_len, &lba, &cnt, &cdb_wr);

    int rc;
    st->scsi.cmd_pending = 0u;
    /* Fast direct zero-copy path 1: [scInc/scNoInc(buf, len), scStop] */
    if (cdb_wr != 2u && (op0 == 1u || op0 == 2u) && op1 == 7u) {
        uint8_t *buf = (uint8_t *)(uintptr_t)tib_rd32be(tib_ptr + 2u);
        uint32_t len = tib_rd32be(tib_ptr + 6u);
        rc = scsi_exec_drive_cmd(st, drv, st->scsi.cdb, st->scsi.cdb_len,
                                 buf, len, is_write ? 0u : 1u);
        if (rc == 0 && op0 == 1u)
            tib_wr32be(tib_ptr + 2u, (uint32_t)(uintptr_t)buf + (is_rw ? (cnt * 512u) : len));
    /* Fast direct zero-copy path 2: [scInc(buf, blk), scLoop(-10, cnt), scStop] */
    } else if (is_rw && cdb_wr != 2u && op0 == 1u && op1 == 5u &&
               (int32_t)tib_rd32be(tib_ptr + 12u) == -10 && op2 == 7u) {
        uint8_t *buf   = (uint8_t *)(uintptr_t)tib_rd32be(tib_ptr + 2u);
        uint32_t bsz   = tib_rd32be(tib_ptr + 6u);
        uint32_t lcnt  = tib_rd32be(tib_ptr + 16u);
        uint32_t total = (lcnt > 0u && bsz <= 0x10000000u / lcnt) ? (bsz * lcnt) : 0u;
        rc = scsi_exec_drive_cmd(st, drv, st->scsi.cdb, st->scsi.cdb_len,
                                 buf, total, is_write ? 0u : 1u);
        if (rc == 0) {
            tib_wr32be(tib_ptr + 2u, (uint32_t)(uintptr_t)buf + (cnt * 512u));
            tib_wr32be(tib_ptr + 16u, 0u);
        }
    } else if (is_rw) {
        rc = exec_rw_streaming(st, drv, tib_ptr, lba, cnt,
                               (cdb_wr == 2u) ? 2u : (is_write ? 1u : 0u));
    } else {
        uint32_t need = usb_scsi_tib_measure(tib_ptr);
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

    st->scsi.phase = SCSI_PHASE_STATUS;
    if (rc == -101 || rc < -100) {
        st->scsi.last_stat = 0x0002; /* Check Condition */
        st->scsi.last_msg  = 0x0000;
        if (drv->last_sense_key != 0u) {
            st->scsi.sense_key = drv->last_sense_key;
            st->scsi.sense_asc = drv->last_sense_asc;
        } else {
            st->scsi.sense_key = 0x05u;
            st->scsi.sense_asc = 0x21u; /* LBA OUT OF RANGE */
        }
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
    st->scsi.phase         = SCSI_PHASE_FREE;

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

void usb9_scsi_ensure_trap(usb9_state_t *st)
{
    if (!st || st->scsi.stub[0] != 0x2F3Cu)
        return;
    uint32_t stub_addr = (uint32_t)(uintptr_t)&st->scsi.stub[0];
    uint32_t cur = mac_get_tool_trap(SCSI_TRAP_NUM);
    if (cur != stub_addr) {
        if (cur != st->scsi.orig_dispatch)
            st->scsi.patched_dispatch = cur;
        mac_set_tool_trap(stub_addr, SCSI_TRAP_NUM);
        usb_uart_puts("USB: SCSI re-hook\r\n");
    }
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
        st->scsi.resp_active = 0u;
        st->scsi.lun         = 0u;
        st->scsi.phase       = SCSI_PHASE_FREE;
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
            st->scsi.cmd_pending = 0u;
            st->scsi.resp_active = 0u;
            st->scsi.lun         = 0u;
            st->scsi.phase       = SCSI_PHASE_BSY;
            err = SC_NO_ERR;
        }
        break;

    case SC_SELECT:
    case SC_SEL_ATN: {
        arg_bytes = 2u;
        int16_t target_id = *(int16_t *)(frame + 6u);
        int idx = find_drive_by_scsi_id(st, target_id);
        st->scsi.resp_active = 0u;
        st->scsi.cmd_pending = 0u;
        st->scsi.lun         = 0u;
        if (idx >= 0) {
            st->scsi.selected_id = (int8_t)target_id;
            st->scsi.drive_idx   = (int8_t)idx;
            st->scsi.busy        = 1u;
            st->scsi.phase       = (selector == SC_SEL_ATN) ? SCSI_PHASE_MSG_OUT : SCSI_PHASE_CMD;
            err = SC_NO_ERR;
        } else {
            st->scsi.selected_id = -1;
            st->scsi.drive_idx   = -1;
            st->scsi.busy        = 0u;
            st->scsi.phase       = SCSI_PHASE_FREE;
            if (!usb9_vol_mounted())
                st->scsi_boot_misses++;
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
        scsi_prepare_cmd(st, &st->drives[(uint8_t)st->scsi.drive_idx]);
        err = SC_NO_ERR;
        break;
    }

    case SC_READ:
    case SC_RBLIND: {
        arg_bytes = 4u;
        if (st->scsi.drive_idx < 0)
            goto passthrough;
        uint8_t *tib = (uint8_t *)(uintptr_t)(*(uint32_t *)(frame + 6u));
        if (!tib) {
            err = SC_BAD_PARMS_ERR;
            break;
        }
        err = st->scsi.resp_active ? (int16_t)exec_buffered_read(st, tib)
                                   : (int16_t)exec_data_phase(st, tib, 0u);
        break;
    }

    case SC_WRITE:
    case SC_WBLIND: {
        arg_bytes = 4u;
        if (st->scsi.drive_idx < 0)
            goto passthrough;
        uint8_t *tib = (uint8_t *)(uintptr_t)(*(uint32_t *)(frame + 6u));
        if (!tib) {
            err = SC_BAD_PARMS_ERR;
            break;
        }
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
        st->scsi.resp_active = 0u;
        st->scsi.lun         = 0u;
        st->scsi.busy        = 0u;
        st->scsi.selected_id = -1;
        st->scsi.drive_idx   = -1;
        st->scsi.phase       = SCSI_PHASE_FREE;
        break;
    }

    case SC_STAT:
        arg_bytes = 0u;
        err = (int16_t)st->scsi.phase;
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

    case SC_MSG_OUT: {
        arg_bytes = 2u;
        if (st->scsi.drive_idx < 0)
            goto passthrough;
        int16_t msg = *(int16_t *)(frame + 6u);
        if ((msg & 0x0080) != 0)
            st->scsi.lun = (uint8_t)(msg & 0x0007);
        st->scsi.phase = SCSI_PHASE_CMD;
        err = SC_NO_ERR;
        break;
    }

    default:
        if (st->scsi.patched_dispatch != 0u) {
            *(uint32_t *)(frame - 4u) = st->scsi.patched_dispatch;
            return -1;
        }
        goto passthrough;
    }

    if (st->scsi.dbg_unk_logs < 32u &&
        ((selector == SC_COMPLETE && st->scsi.last_stat != 0) ||
         (err != SC_NO_ERR && selector != SC_SELECT && selector != SC_SEL_ATN &&
          selector != SC_STAT && selector != SC_GET))) {
        st->scsi.dbg_unk_logs++;
        usb_uart_puts("USB: SC ");
        usb_uart_hex(((uint32_t)(selector & 0xFFu) << 24) |
                     ((uint32_t)st->scsi.cdb[0] << 16) |
                     (uint16_t)err, 8u);
        usb_uart_puts(" ");
        usb_uart_hex((uint16_t)st->scsi.last_stat, 4u);
        usb_uart_puts("\r\n");
    }

    *(int16_t *)(frame + 6u + arg_bytes)  = err;
    *(uint32_t *)(frame + 2u + arg_bytes) = ret_pc;
    return (int32_t)(6u + arg_bytes);

passthrough:
    *(uint32_t *)(frame - 4u) = st->scsi.orig_dispatch;
    return -1;
}
