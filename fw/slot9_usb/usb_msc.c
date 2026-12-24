/* SPDX-License-Identifier: GPL-3.0-or-later */
/* USB Mass Storage BOT + CBI UFI Driver, Apple Partition Map Parser, and SCSI TIB Engine */

#include "usb_msc.h"

static void msc_zero(void *p, uint32_t n)
{
    uint8_t *b = (uint8_t *)p;
    for (uint32_t i = 0u; i < n; i++)
        b[i] = 0u;
}

static void wr32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t rd32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd16be(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | (uint16_t)p[1];
}

static void wr32be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static uint32_t rd32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static int str_eq(const uint8_t *a, const char *b, uint32_t len)
{
    for (uint32_t i = 0u; i < len; i++) {
        if ((char)a[i] != b[i])
            return 0;
    }
    return b[len] == '\0';
}

void usb_msc_build_cbw(uint8_t cbw[31], uint32_t tag, uint32_t data_len,
                       uint8_t dir_in, const uint8_t *cdb, uint8_t cdb_len)
{
    msc_zero(cbw, 31u);
    wr32le(cbw + 0u, 0x43425355u); /* 'USBC' */
    wr32le(cbw + 4u, tag);
    wr32le(cbw + 8u, data_len);
    cbw[12] = dir_in ? 0x80u : 0x00u;
    cbw[13] = 0u;
    cbw[14] = (cdb_len > 16u) ? 16u : cdb_len;
    for (uint8_t i = 0u; i < cbw[14]; i++)
        cbw[15u + i] = cdb[i];
}

int usb_msc_check_csw(const uint8_t csw[13], uint32_t expect_tag)
{
    if (!csw)
        return -1;
    if (rd32le(csw + 0u) != 0x53425355u || rd32le(csw + 4u) != expect_tag || csw[12] == 2u)
        return -1;
    if (csw[12] != 0u)
        return -(100 + (int)csw[12]);
    return 0;
}

int usb_msc_parse_apm_entry(const uint8_t blk[512], uint32_t *out_start,
                             uint32_t *out_count, uint32_t *out_map_entries)
{
    if (!blk)
        return -1;
    if (rd16be(blk + 0u) != 0x504Du) /* 'PM' */
        return -1;
    if (out_map_entries)
        *out_map_entries = rd32be(blk + 4u);
    if (out_start)
        *out_start = rd32be(blk + 8u);
    if (out_count)
        *out_count = rd32be(blk + 12u);

    /* Offset +48: 32-byte null-terminated pmParType string */
    if (str_eq(blk + 48u, "Apple_HFS", 9u) && blk[48u + 9u] == 0u)
        return 1;
    return 0;
}

uint8_t usb_msc_has_ddm_driver(const uint8_t blk0[512], uint32_t disk_blocks)
{
    if (!blk0 || disk_blocks <= 2u)
        return 0u;
    if (rd16be(blk0 + 0u) != 0x4552u || rd16be(blk0 + 2u) != 512u)
        return 0u;

    uint16_t drv_cnt = rd16be(blk0 + 16u);
    if (drv_cnt > 61u)
        drv_cnt = 61u;

    for (uint16_t i = 0u; i < drv_cnt; i++) {
        uint32_t off      = 18u + (uint32_t)i * 8u;
        uint32_t dd_block = rd32be(blk0 + off);
        uint16_t dd_size  = rd16be(blk0 + off + 4u);
        uint16_t dd_type  = rd16be(blk0 + off + 6u);
        if ((dd_type == 0x0001u || dd_type == 0xFFFFu) &&
            dd_block > 0u && dd_size > 0u &&
            dd_block < disk_blocks && (uint32_t)dd_size <= (disk_blocks - dd_block)) {
            return 1u;
        }
    }
    return 0u;
}

uint8_t usb_msc_collect_apm_parts(usb_apm_read_fn read_blk, void *ctx,
                                  uint8_t sec_buf[512], uint32_t disk_blocks,
                                  usb_apm_part_t *out_parts, uint8_t max_parts)
{
    if (!read_blk || !sec_buf || !out_parts || max_parts == 0u || disk_blocks <= 2u)
        return 0u;

    if (read_blk(ctx, 1u, sec_buf) < 0)
        return 0u;

    uint32_t pstart = 0u, pcnt = 0u, me = 0u;
    int apm = usb_msc_parse_apm_entry(sec_buf, &pstart, &pcnt, &me);
    if (apm < 0)
        return 0u;

    uint32_t limit = (me == 0u) ? 1u : ((me > 64u) ? 64u : me);
    uint8_t  found = 0u;

    for (uint32_t lba = 1u; lba <= limit && found < max_parts; lba++) {
        if (lba > 1u) {
            if (read_blk(ctx, lba, sec_buf) < 0)
                break;
            apm = usb_msc_parse_apm_entry(sec_buf, &pstart, &pcnt, &me);
            if (apm < 0)
                break;
        }
        if (apm == 1 && pcnt > 0u &&
            pstart < disk_blocks && pcnt <= (disk_blocks - pstart)) {
            out_parts[found].start_lba   = pstart;
            out_parts[found].block_count = pcnt;
            found++;
        }
    }
    return found;
}

/* Macintosh SCSI Transfer Instruction Block (TIB) interpreter:
 * Each instruction is 10 bytes (big-endian):
 *   +0: scOpcode (int16)
 *   +2: scParam1 (uint32, e.g. buffer ptr)
 *   +6: scParam2 (uint32, e.g. byte count or loop count)
 * Per Inside Macintosh: Devices, scInc/scComp update scParam1 in-place and
 * scLoop decrements scParam2 in-place in the caller's TIB.
 */
void usb_scsi_tib_init(usb_tib_cursor_t *c, uint8_t *tib_ptr)
{
    msc_zero(c, (uint32_t)sizeof(*c));
    c->cur = tib_ptr;
}

int usb_scsi_tib_step(usb_tib_cursor_t *c, uint8_t *buf, uint32_t max_bytes,
                      uint8_t is_write, uint32_t *out_bytes)
{
    if (!c || !c->cur)
        return -1;

    uint32_t offset = 0u;
    while (c->steps < 4096u) {
        c->steps++;
        uint16_t op = rd16be(c->cur + 0u);
        uint32_t p1 = rd32be(c->cur + 2u);
        uint32_t p2 = rd32be(c->cur + 6u);

        if (op == 7u /* scStop */) {
            if (out_bytes)
                *out_bytes = offset;
            return 0;
        } else if (op == 6u /* scNop */) {
            c->cur     += 10u;
            c->elem_off = 0u;
        } else if (op == 1u /* scInc */ || op == 2u /* scNoInc */ || op == 8u /* scComp */) {
            uint32_t addr = (op == 2u) ? (p1 + c->elem_off) : p1;
            uint32_t cnt  = p2;
            if ((op == 1u || op == 2u) && is_write <= 1u) {
                uint32_t avail_elem = (c->elem_off < cnt) ? (cnt - c->elem_off) : 0u;
                uint32_t avail_buf  = (offset < max_bytes) ? (max_bytes - offset) : 0u;
                uint32_t step       = (avail_elem < avail_buf) ? avail_elem : avail_buf;
                if (step > 0u && buf) {
                    typedef uint32_t __attribute__((may_alias, aligned(1))) msc_u32_ua_t;
                    uint8_t *mac_ptr        = (uint8_t *)(uintptr_t)addr;
                    uint8_t *io_ptr         = buf + offset;
                    const uint8_t *src_b    = is_write ? mac_ptr : io_ptr;
                    uint8_t *dst_b          = is_write ? io_ptr : mac_ptr;
                    const msc_u32_ua_t *s32 = (const msc_u32_ua_t *)src_b;
                    msc_u32_ua_t *d32       = (msc_u32_ua_t *)dst_b;
                    uint32_t wcnt           = step >> 2;
                    uint32_t b_i            = wcnt << 2;
                    while (wcnt-- > 0u)
                        *d32++ = *s32++;
                    while (b_i < step) {
                        dst_b[b_i] = src_b[b_i];
                        b_i++;
                    }
                }
                addr        += step;
                c->elem_off += step;
                offset      += step;
                if (c->elem_off < cnt) {
                    if (op == 1u)
                        wr32be(c->cur + 2u, addr);
                    if (out_bytes)
                        *out_bytes = offset;
                    return 1;
                }
                if (op == 1u)
                    wr32be(c->cur + 2u, addr);
                c->cur     += 10u;
                c->elem_off = 0u;
                continue;
            }
            while (c->elem_off < cnt) {
                if (offset >= max_bytes) {
                    if (op == 1u || op == 8u)
                        wr32be(c->cur + 2u, addr);
                    if (out_bytes)
                        *out_bytes = offset;
                    return 1;
                }
                uint8_t *dst = (uint8_t *)(uintptr_t)addr;
                if (op == 8u) {
                    if (is_write == 1u && buf)
                        buf[offset] = *dst;
                    else if (buf && *dst != buf[offset])
                        return -101;
                } else if (is_write == 2u) {
                    if (buf && *dst != buf[offset])
                        return -101;
                } else {
                    if (is_write) {
                        if (buf)
                            buf[offset] = *dst;
                    } else {
                        if (buf)
                            *dst = buf[offset];
                    }
                }
                addr++;
                c->elem_off++;
                offset++;
            }
            if (op == 1u || op == 8u)
                wr32be(c->cur + 2u, addr);
            c->cur     += 10u;
            c->elem_off = 0u;
        } else if (op == 3u /* scAdd */) {
            uint8_t *slot = (uint8_t *)(uintptr_t)p1;
            wr32be(slot, rd32be(slot) + p2);
            c->cur     += 10u;
            c->elem_off = 0u;
        } else if (op == 4u /* scMove */) {
            const uint8_t *src = (const uint8_t *)(uintptr_t)p1;
            uint8_t *dst       = (uint8_t *)(uintptr_t)p2;
            for (uint32_t b = 0u; b < 4u; b++)
                dst[b] = src[b];
            c->cur     += 10u;
            c->elem_off = 0u;
        } else if (op == 5u /* scLoop */) {
            if (p2 > 1u) {
                wr32be(c->cur + 6u, p2 - 1u);
                c->cur += (int32_t)p1;
            } else {
                wr32be(c->cur + 6u, 0u);
                c->cur += 10u;
            }
            c->elem_off = 0u;
        } else {
            return -1;
        }
    }
    return -1;
}

uint32_t usb_scsi_tib_measure(const uint8_t *tib_ptr)
{
    if (!tib_ptr)
        return 0u;

    const uint8_t *cur = tib_ptr;
    const uint8_t *loop_ptr[4];
    uint32_t       loop_rem[4];
    uint8_t        loop_depth = 0u;
    uint32_t       steps      = 0u;
    uint32_t       total      = 0u;

    while (steps < 4096u) {
        steps++;
        uint16_t op = rd16be(cur + 0u);
        uint32_t p1 = rd32be(cur + 2u);
        uint32_t p2 = rd32be(cur + 6u);

        if (op == 7u)
            return total;
        if (op == 1u || op == 2u || op == 8u) {
            total += p2;
            cur += 10u;
        } else if (op == 5u) {
            if (loop_depth == 0u || loop_ptr[loop_depth - 1u] != cur) {
                if (loop_depth >= 4u)
                    return total;
                loop_ptr[loop_depth] = cur;
                loop_rem[loop_depth] = p2;
                loop_depth++;
            }
            if (loop_rem[loop_depth - 1u] > 1u) {
                loop_rem[loop_depth - 1u]--;
                cur += (int32_t)p1;
            } else {
                loop_depth--;
                cur += 10u;
            }
        } else {
            cur += 10u;
        }
    }
    return total;
}

int usb_scsi_run_tib(uint8_t *tib_ptr, uint8_t *xfer_buf, uint32_t max_len,
                     uint8_t is_write, uint32_t *out_bytes)
{
    usb_tib_cursor_t c;
    usb_scsi_tib_init(&c, tib_ptr);
    int rc = usb_scsi_tib_step(&c, xfer_buf, max_len, is_write, out_bytes);
    return (rc < 0) ? -1 : 0;
}

#ifndef HOST_UNIT_TEST

static inline uint32_t msc_time_us(void)
{
    return *(volatile uint32_t *)(usb9_sys_base() + 0x001Cu);
}

static void msc_delay_ms(uint32_t ms)
{
    uint32_t us = ms * 1000u;
    uint32_t t0 = msc_time_us();
    while ((uint32_t)(msc_time_us() - t0) < us) {
    }
}

static void clear_halt(usb9_state_t *st, usb_device_t *dev, uint8_t ep, uint8_t *dt)
{
    (void)usb_ctrl_xfer(st, dev, 0x02u, 0x01u, 0x0000u, ep, 0, 0u);
    *dt = 0u;
}

static void bot_reset_recovery(usb9_state_t *st, usb_device_t *dev)
{
    (void)usb_ctrl_xfer(st, dev, 0x21u, 0xFFu, 0x0000u, dev->msc_iface, 0, 0u);
    msc_delay_ms(5u);
    clear_halt(st, dev, dev->msc_ep_in, &dev->msc_dt_in);
    clear_halt(st, dev, dev->msc_ep_out, &dev->msc_dt_out);
}

static void cbi_reset_recovery(usb9_state_t *st, usb_device_t *dev)
{
    uint8_t rst[12] = {
        0x1Du, 0x04u, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
        0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu
    };
    (void)usb_ctrl_xfer(st, dev, 0x21u, 0x00u, 0x0000u, dev->msc_iface, rst, 12u);
    msc_delay_ms(50u);
    clear_halt(st, dev, dev->msc_ep_in, &dev->msc_dt_in);
    clear_halt(st, dev, dev->msc_ep_out, &dev->msc_dt_out);
    if (dev->msc_ep_int != 0u)
        clear_halt(st, dev, dev->msc_ep_int, &dev->msc_dt_int);
}

int usb_msc_scsi_cmd(usb9_state_t *st, usb_msc_drive_t *drv,
                     const uint8_t *cdb, uint8_t cdb_len,
                     void *data, uint32_t data_len, uint8_t dir_in)
{
    if (!st || !drv || drv->dev_idx >= USB_MAX_DEVS)
        return -1;
    usb_device_t *dev = &st->bus.devs[drv->dev_idx];
    if (dev->addr == 0u || !dev->has_msc)
        return -1;

    if (drv->is_cbi) {
        uint8_t cdb12[12];
        msc_zero(cdb12, sizeof(cdb12));
        for (uint8_t i = 0u; i < cdb_len && i < 12u; i++)
            cdb12[i] = cdb[i];
        int rc = usb_ctrl_xfer(st, dev, 0x21u, 0x00u, 0u, dev->msc_iface, cdb12, 12u);
        if (rc < 0)
            return -1;
        int data_err = 0;
        if (data_len > 0u) {
            uint8_t  ep  = dir_in ? dev->msc_ep_in  : dev->msc_ep_out;
            uint16_t mps = dir_in ? dev->msc_mps_in : dev->msc_mps_out;
            uint8_t *dt  = dir_in ? &dev->msc_dt_in : &dev->msc_dt_out;
            rc = usb_bulk_xfer(st, dev, ep, dir_in, mps, dt, data, data_len);
            if (rc == -2) {
                clear_halt(st, dev, ep, dt);
                data_err = -2;
            } else if (rc < 0 || (uint32_t)rc < data_len) {
                data_err = -1;
            }
        }
        if (dev->msc_proto == 0x00u && dev->msc_ep_int != 0u) {
            uint8_t istat[2] = {0u, 0u};
            int irc = usb_int_in_xfer_once(st, dev, dev->msc_ep_int,
                                           dev->msc_mps_int ? dev->msc_mps_int : 2u,
                                           dev->msc_interval, &dev->msc_dt_int,
                                           istat, 2u, 5000u);
            if (irc == -2) {
                clear_halt(st, dev, dev->msc_ep_int, &dev->msc_dt_int);
                return -2;
            }
            if (irc < 0) {
                cbi_reset_recovery(st, dev);
                return irc;
            }
            if (irc >= 2 && istat[0] != 0u)
                return -(200 + (int)istat[0]);
        }
        return (data_err < 0) ? data_err : 0;
    }

    uint8_t cbw[31];
    usb_msc_build_cbw(cbw, ++drv->tag, data_len, dir_in, cdb, cdb_len);
    int rc = usb_bulk_xfer(st, dev, dev->msc_ep_out, 0u, dev->msc_mps_out,
                           &dev->msc_dt_out, cbw, 31u);
    if (rc < 0) {
        bot_reset_recovery(st, dev);
        return -1;
    }

    if (data_len > 0u) {
        uint8_t  ep  = dir_in ? dev->msc_ep_in  : dev->msc_ep_out;
        uint16_t mps = dir_in ? dev->msc_mps_in : dev->msc_mps_out;
        uint8_t *dt  = dir_in ? &dev->msc_dt_in : &dev->msc_dt_out;
        rc = usb_bulk_xfer(st, dev, ep, dir_in, mps, dt, data, data_len);
        if (rc == -2) {
            clear_halt(st, dev, ep, dt);
        } else if (rc < 0 || ((!dir_in || cdb[0] == 0x28u) && rc < (int)data_len)) {
            bot_reset_recovery(st, dev);
            return -1;
        }
    }

    uint8_t csw[13];
    msc_zero(csw, sizeof(csw));
    rc = usb_bulk_xfer(st, dev, dev->msc_ep_in, 1u, dev->msc_mps_in,
                       &dev->msc_dt_in, csw, 13u);
    if (rc == -2) {
        clear_halt(st, dev, dev->msc_ep_in, &dev->msc_dt_in);
        rc = usb_bulk_xfer(st, dev, dev->msc_ep_in, 1u, dev->msc_mps_in,
                           &dev->msc_dt_in, csw, 13u);
    }
    if (rc < 13) {
        bot_reset_recovery(st, dev);
        return -1;
    }
    int csw_rc = usb_msc_check_csw(csw, drv->tag);
    if (csw_rc == -1)
        bot_reset_recovery(st, dev);
    return csw_rc;
}

#if PANOMAC_UART_DEBUG
static void log_msc_dev(const usb_device_t *dev, const usb_msc_drive_t *drv,
                        uint8_t has_mdb, uint16_t mdb_sig, int b0_rc,
                        uint16_t b0_sig, uint16_t b0_bsz,
                        uint16_t b0_cnt, uint16_t b0_type)
{
    if (!pm_dbg_enabled(usb9_sys_base()))
        return;
    usb_uart_puts("USB: MSC dev ");
    usb_uart_dec(dev->addr);
    usb_uart_puts(" prt=");
    usb_uart_hex(dev->msc_proto, 2u);
    usb_uart_puts(" ep=");
    usb_uart_hex(dev->msc_ep_in, 2u);
    usb_uart_puts("/");
    usb_uart_hex(dev->msc_ep_out, 2u);
    usb_uart_puts("/");
    usb_uart_hex(dev->msc_ep_int, 2u);
    usb_uart_puts(" blks=");
    usb_uart_dec(drv->block_count);
    usb_uart_puts(" media=");
    usb_uart_dec(drv->media_present);
    usb_uart_puts(" ddm=");
    usb_uart_dec(drv->has_scsi_driver);
    if (!drv->is_ufi && !drv->has_scsi_driver) {
        usb_uart_puts(" b0=");
        if (b0_rc != 0) {
            usb_uart_puts("err");
        } else {
            usb_uart_hex(b0_sig, 4u);
            usb_uart_puts("/");
            usb_uart_hex(b0_bsz, 4u);
            usb_uart_puts("/");
            usb_uart_hex(b0_cnt, 4u);
            usb_uart_puts("/");
            usb_uart_hex(b0_type, 4u);
        }
    }
    if (drv->part_lba != 0u) {
        usb_uart_puts(" plba=");
        usb_uart_dec(drv->part_lba);
        usb_uart_puts(" pblks=");
        usb_uart_dec(drv->part_blocks);
    }
    if (has_mdb) {
        usb_uart_puts(" mdb=");
        usb_uart_hex(mdb_sig, 4u);
    }
    usb_uart_puts(" [");
    usb_uart_puts(drv->vendor);
    usb_uart_puts(" ");
    usb_uart_puts(drv->product);
    usb_uart_puts("]\r\n");
}
#else
static inline void log_msc_dev(const usb_device_t *dev, const usb_msc_drive_t *drv,
                               uint8_t has_mdb, uint16_t mdb_sig, int b0_rc,
                               uint16_t b0_sig, uint16_t b0_bsz,
                               uint16_t b0_cnt, uint16_t b0_type)
{
    (void)dev;
    (void)drv;
    (void)has_mdb;
    (void)mdb_sig;
    (void)b0_rc;
    (void)b0_sig;
    (void)b0_bsz;
    (void)b0_cnt;
    (void)b0_type;
}
#endif

static int ufi_query_capacity(usb9_state_t *st, usb_msc_drive_t *drv,
                              uint32_t *out_blocks, uint32_t *out_bsz)
{
    uint8_t cap[8];
    uint8_t cdb_cap[10] = { 0x25u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    int cap_rc = -1;
    for (int retry = 0; retry < 3; retry++) {
        cap_rc = usb_msc_scsi_cmd(st, drv, cdb_cap, 10u, cap, 8u, 1u);
        if (cap_rc == 0)
            break;
        uint8_t sense[18];
        uint8_t cdb_rs[6] = { 0x03u, 0u, 0u, 0u, 18u, 0u };
        (void)usb_msc_scsi_cmd(st, drv, cdb_rs, 6u, sense, 18u, 1u);
        msc_delay_ms(5u);
    }
    if (cap_rc == 0) {
        uint32_t last_lba = rd32be(cap + 0u);
        *out_blocks = (last_lba == 0xFFFFFFFFu) ? 0xFFFFFFFFu : (last_lba + 1u);
        *out_bsz    = rd32be(cap + 4u);
        return 1;
    }

    uint8_t fc[12];
    msc_zero(fc, sizeof(fc));
    uint8_t cdb_fc[10] = { 0x23u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 12u, 0u };
    if (usb_msc_scsi_cmd(st, drv, cdb_fc, 10u, fc, 12u, 1u) >= 0 && fc[3] >= 8u) {
        uint8_t desc_code = (uint8_t)(fc[8] & 0x03u);
        if (desc_code == 0x01u || desc_code == 0x02u) {
            *out_blocks = rd32be(fc + 4u);
            *out_bsz    = ((uint32_t)fc[9] << 16) | ((uint32_t)fc[10] << 8) | fc[11];
            return 1;
        }
    }
    return 0;
}

typedef struct {
    usb9_state_t    *st;
    usb_msc_drive_t *drv;
} usb_apm_scan_ctx_t;

static int apm_read_block(void *ctx_ptr, uint32_t lba, uint8_t buf[512])
{
    usb_apm_scan_ctx_t *ctx = (usb_apm_scan_ctx_t *)ctx_ptr;
    uint8_t cdb_r[10] = {
        0x28u, 0u,
        (uint8_t)(lba >> 24), (uint8_t)(lba >> 16),
        (uint8_t)(lba >> 8),  (uint8_t)(lba & 0xFFu),
        0u, 0u, 1u, 0u
    };
    return usb_msc_scsi_cmd(ctx->st, ctx->drv, cdb_r, 10u, buf, 512u, 1u);
}

uint8_t usb_msc_scan_apm(usb9_state_t *st, usb_msc_drive_t *drv,
                         usb_apm_part_t *out_parts, uint8_t max_parts)
{
    if (!st || !drv || drv->is_ufi || drv->is_romdisk || drv->block_count <= 16u)
        return 0u;

    usb_apm_scan_ctx_t ctx;
    ctx.st  = st;
    ctx.drv = drv;
    return usb_msc_collect_apm_parts(apm_read_block, &ctx, st->sec_buf,
                                     drv->block_count, out_parts, max_parts);
}

void usb_msc_refresh_apm(usb9_state_t *st, usb_msc_drive_t *drv)
{
    if (!st || !drv || drv->is_ufi || drv->is_romdisk || drv->drv_num <= 0 || drv->block_count <= 16u)
        return;

    usb_apm_part_t parts[USB9_MAX_APM_PARTS];
    uint8_t n = usb_msc_scan_apm(st, drv, parts, USB9_MAX_APM_PARTS);
    if (n > 0u) {
        drv->part_lba    = parts[0].start_lba;
        drv->part_blocks = parts[0].block_count;
    } else {
        drv->part_lba    = 0u;
        drv->part_blocks = drv->block_count;
    }
    drv->dqe.dQDrvSz  = (uint16_t)(drv->part_blocks & 0xFFFFu);
    drv->dqe.dQDrvSz2 = (uint16_t)(drv->part_blocks >> 16);

    for (uint8_t j = 0u; j < st->drive_count && j < USB9_MAX_DRIVES; j++) {
        usb_msc_drive_t *child = &st->drives[j];
        if (!child->active || child->is_romdisk || child->is_ufi ||
            child->dev_idx != drv->dev_idx || child == drv)
            continue;
        if (child->part_index < n) {
            child->part_lba        = parts[child->part_index].start_lba;
            child->part_blocks     = parts[child->part_index].block_count;
            child->media_present   = 1u;
            child->dqe.disk_in_plc = 0x08u;
        } else {
            child->part_lba        = 0u;
            child->part_blocks     = 0u;
            child->media_present   = 0u;
            child->dqe.disk_in_plc = 0x00u;
        }
        child->dqe.dQDrvSz  = (uint16_t)(child->part_blocks & 0xFFFFu);
        child->dqe.dQDrvSz2 = (uint16_t)(child->part_blocks >> 16);
    }
}

int usb_msc_init_drive(usb9_state_t *st, usb_msc_drive_t *drv, uint8_t dev_idx,
                       usb_apm_part_t *out_parts, uint8_t max_parts,
                       uint8_t *out_part_count)
{
    if (out_part_count)
        *out_part_count = 0u;
    if (!st || !drv || dev_idx >= USB_MAX_DEVS)
        return -1;
    usb_device_t *dev = &st->bus.devs[dev_idx];
    if (dev->addr == 0u || !dev->has_msc)
        return -1;

    msc_zero(drv, (uint32_t)sizeof(*drv));
    drv->dev_idx       = dev_idx;
    drv->vid           = dev->vid;
    drv->pid           = dev->pid;
    drv->parent_addr   = dev->parent_addr;
    drv->parent_port   = dev->parent_port;
    drv->is_ufi        = (dev->msc_subclass == 0x04u) ? 1u : 0u;
    drv->is_cbi        = (dev->msc_proto != 0x50u) ? 1u : 0u;
    drv->ufi_max_chunk = drv->is_ufi ? 18u : 8u;

    uint8_t inq[36];
    uint8_t cdb_inq[6] = { 0x12u, 0u, 0u, 0u, 36u, 0u };
    if (usb_msc_scsi_cmd(st, drv, cdb_inq, 6u, inq, 36u, 1u) < 0)
        return -2;

    for (uint8_t i = 0u; i < 8u; i++) {
        uint8_t ch = inq[8u + i];
        drv->vendor[i] = (ch >= 0x20u && ch <= 0x7Eu) ? (char)ch : ' ';
    }
    for (uint8_t i = 0u; i < 16u; i++) {
        uint8_t ch = inq[16u + i];
        drv->product[i] = (ch >= 0x20u && ch <= 0x7Eu) ? (char)ch : ' ';
    }
    for (uint8_t i = 0u; i < 4u; i++) {
        uint8_t ch = inq[32u + i];
        drv->rev[i] = (ch >= 0x20u && ch <= 0x7Eu) ? (char)ch : ' ';
    }

    int tur_ok = 0;
    for (int retry = 0; retry < 4; retry++) {
        uint8_t cdb_tur[6] = { 0u, 0u, 0u, 0u, 0u, 0u };
        if (usb_msc_scsi_cmd(st, drv, cdb_tur, 6u, 0, 0u, 0u) == 0) {
            tur_ok = 1;
            break;
        }
        uint8_t sense[18];
        uint8_t cdb_rs[6] = { 0x03u, 0u, 0u, 0u, 18u, 0u };
        (void)usb_msc_scsi_cmd(st, drv, cdb_rs, 6u, sense, 18u, 1u);
        msc_delay_ms((drv->is_cbi && dev->msc_proto == 0x00u) ? 50u : 5u);
    }

    if (drv->is_ufi) {
        uint32_t blks = 0u, bsz = 0u;
        if (tur_ok && ufi_query_capacity(st, drv, &blks, &bsz) > 0 && bsz == 512u && blks > 0u) {
            drv->block_count   = blks;
            drv->block_size    = bsz;
            drv->media_present = 1u;
        } else {
            drv->block_count   = 2880u;
            drv->block_size    = 512u;
            drv->media_present = 0u;
        }
    } else {
        uint32_t blks = 0u, bsz = 0u;
        if (ufi_query_capacity(st, drv, &blks, &bsz) <= 0 || bsz != 512u || blks == 0u)
            return -3;
        drv->block_count   = blks;
        drv->block_size    = bsz;
        drv->media_present = 1u;
    }

    drv->ready       = 1u;
    drv->active      = 1u;
    drv->part_lba    = 0u;
    drv->part_blocks = drv->block_count;

    int      b0_rc   = -1;
    uint16_t b0_sig  = 0u;
    uint16_t b0_bsz  = 0u;
    uint16_t b0_cnt  = 0u;
    uint16_t b0_type = 0u;
    if (!drv->is_ufi && drv->block_count > 16u) {
        usb_apm_scan_ctx_t ddm_ctx;
        ddm_ctx.st  = st;
        ddm_ctx.drv = drv;
        for (int retry = 0; retry < 8; retry++) {
            b0_rc = apm_read_block(&ddm_ctx, 0u, st->sec_buf);
            if (b0_rc == 0) {
                b0_sig  = rd16be(st->sec_buf + 0u);
                b0_bsz  = rd16be(st->sec_buf + 2u);
                b0_cnt  = rd16be(st->sec_buf + 16u);
                b0_type = rd16be(st->sec_buf + 24u);
                drv->has_scsi_driver = usb_msc_has_ddm_driver(st->sec_buf, drv->block_count);
                break;
            }
            uint8_t sense[18];
            uint8_t cdb_rs[6] = { 0x03u, 0u, 0u, 0u, 18u, 0u };
            (void)usb_msc_scsi_cmd(st, drv, cdb_rs, 6u, sense, 18u, 1u);
            msc_delay_ms(20u);
        }
        if (b0_rc != 0)
            return -4;
    }

    usb_apm_part_t parts[USB9_MAX_APM_PARTS];
    uint8_t n = usb_msc_scan_apm(st, drv, parts, USB9_MAX_APM_PARTS);
    if (n > 0u) {
        drv->part_lba    = parts[0].start_lba;
        drv->part_blocks = parts[0].block_count;
    }
    if (out_parts && max_parts > 0u) {
        uint8_t copy_n = (n < max_parts) ? n : max_parts;
        for (uint8_t i = 0u; i < copy_n; i++)
            out_parts[i] = parts[i];
        if (out_part_count)
            *out_part_count = copy_n;
    } else if (out_part_count) {
        *out_part_count = n;
    }

    uint8_t  has_mdb = 0u;
    uint16_t mdb_sig = 0xFFFFu;
    if ((!drv->is_ufi || drv->media_present) && drv->part_blocks >= 3u) {
        has_mdb = 1u;
        uint32_t mdb_lba = drv->part_lba + 2u;
        uint8_t cdb_mdb[10] = {
            0x28u, 0u,
            (uint8_t)(mdb_lba >> 24), (uint8_t)(mdb_lba >> 16),
            (uint8_t)(mdb_lba >> 8),  (uint8_t)(mdb_lba & 0xFFu),
            0u, 0u, 1u, 0u
        };
        if (usb_msc_scsi_cmd(st, drv, cdb_mdb, 10u, st->sec_buf, 512u, 1u) == 0)
            mdb_sig = rd16be(st->sec_buf);
    }

    log_msc_dev(dev, drv, has_mdb, mdb_sig, b0_rc, b0_sig, b0_bsz, b0_cnt, b0_type);
    return 0;
}

int usb_msc_poll_ufi_media(usb9_state_t *st, usb_msc_drive_t *drv)
{
    if (!st || !drv || !drv->active || !drv->is_ufi)
        return 0;

    uint8_t cdb_tur[6] = { 0u, 0u, 0u, 0u, 0u, 0u };
    int trc = usb_msc_scsi_cmd(st, drv, cdb_tur, 6u, 0, 0u, 0u);
    if (trc != 0) {
        uint8_t sense[18];
        uint8_t cdb_rs[6] = { 0x03u, 0u, 0u, 0u, 18u, 0u };
        (void)usb_msc_scsi_cmd(st, drv, cdb_rs, 6u, sense, 18u, 1u);
        trc = usb_msc_scsi_cmd(st, drv, cdb_tur, 6u, 0, 0u, 0u);
    }

    if (trc == 0) {
        if (!drv->media_present && !drv->ejected) {
            uint32_t blks = 0u, bsz = 0u;
            if (ufi_query_capacity(st, drv, &blks, &bsz) > 0 && bsz == 512u && blks > 0u) {
                drv->block_count   = blks;
                drv->block_size    = bsz;
                drv->part_lba      = 0u;
                drv->part_blocks   = blks;
                drv->dqe.dQDrvSz   = (uint16_t)(blks & 0xFFFFu);
                drv->dqe.dQDrvSz2  = (uint16_t)(blks >> 16);
                drv->media_present = 1u;
                drv->dqe.disk_in_plc = 0x01u;
                return 1;
            }
        }
        return 0;
    }

    drv->ejected = 0u;
    if (drv->media_present) {
        drv->media_present   = 0u;
        drv->dqe.disk_in_plc = 0x00u;
        return -1;
    }
    return 0;
}

int usb_msc_rw_blocks(usb9_state_t *st, usb_msc_drive_t *drv,
                      uint32_t lba, uint32_t count, void *buf, uint8_t dir_in)
{
    if (!st || !drv || !drv->ready || !buf)
        return -1;
    uint8_t *ptr = (uint8_t *)buf;
    uint32_t rem = count;
    uint32_t cur = lba;
    uint8_t  op  = dir_in ? 0x28u : 0x2Au;

    drv->last_sense_key = 0u;
    drv->last_sense_asc = 0u;

    usb_device_t *dev = (drv->dev_idx < USB_MAX_DEVS) ? &st->bus.devs[drv->dev_idx] : 0;

    while (rem > 0u) {
        uint32_t max_chunk = drv->is_ufi ? (drv->ufi_max_chunk ? (uint32_t)drv->ufi_max_chunk : 18u) : 64u;
        uint32_t chunk = (rem > max_chunk) ? max_chunk : rem;
        int max_try = (drv->is_ufi && chunk > 1u) ? 4 : 3;
        int xrc = -1;
        for (int attempt = 0; attempt < max_try; attempt++) {
            uint8_t cdb[10] = {
                op, 0u,
                (uint8_t)(cur >> 24), (uint8_t)(cur >> 16),
                (uint8_t)(cur >> 8),  (uint8_t)(cur & 0xFFu),
                0u,
                (uint8_t)(chunk >> 8), (uint8_t)(chunk & 0xFFu),
                0u
            };
            xrc = usb_msc_scsi_cmd(st, drv, cdb, 10u, ptr, chunk * 512u, dir_in);
            if (xrc == 0)
                break;

            if (!drv->is_cbi && xrc <= -100) {
                uint8_t sense[18];
                msc_zero(sense, sizeof(sense));
                uint8_t cdb_rs[6] = { 0x03u, 0u, 0u, 0u, 18u, 0u };
                if (usb_msc_scsi_cmd(st, drv, cdb_rs, 6u, sense, 18u, 1u) == 0) {
                    drv->last_sense_key = (uint8_t)(sense[2] & 0x0Fu);
                    drv->last_sense_asc = sense[12];
                    usb_uart_puts("USB: BOT sense sk=");
                    usb_uart_hex(drv->last_sense_key, 2u);
                    usb_uart_puts(" asc=");
                    usb_uart_hex(drv->last_sense_asc, 2u);
                    usb_uart_puts(" lba=");
                    usb_uart_dec(cur);
                    usb_uart_puts("\r\n");
                    if (drv->last_sense_key != 0x06u &&
                        drv->last_sense_key != 0x02u &&
                        drv->last_sense_key != 0x00u)
                        break;
                }
                msc_delay_ms(20u);
            } else if (!drv->is_cbi) {
                msc_delay_ms(25u);
            } else {
                if (xrc <= -200) {
                    uint8_t sense[18];
                    msc_zero(sense, sizeof(sense));
                    uint8_t cdb_rs[6] = { 0x03u, 0u, 0u, 0u, 18u, 0u };
                    if (usb_msc_scsi_cmd(st, drv, cdb_rs, 6u, sense, 18u, 1u) == 0) {
                        drv->last_sense_key = (uint8_t)(sense[2] & 0x0Fu);
                        drv->last_sense_asc = sense[12];
                    }
                } else if (dev && dev->msc_proto == 0x00u) {
                    cbi_reset_recovery(st, dev);
                }
                if (chunk > 1u) {
                    uint8_t next_max = (chunk > 9u) ? 9u : ((chunk > 4u) ? 4u : 1u);
                    if (next_max < drv->ufi_max_chunk)
                        drv->ufi_max_chunk = next_max;
                    chunk = next_max;
                }
            }
        }
        if (xrc < 0)
            return xrc;
        cur += chunk;
        ptr += chunk * 512u;
        rem -= chunk;
    }
    return 0;
}

#endif /* !HOST_UNIT_TEST */
