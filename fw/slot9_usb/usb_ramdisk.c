/* SPDX-License-Identifier: GPL-3.0-or-later */
/* On-Demand 4 MB Warm-Persistent RAM/ROM Disk, '?' Screen Prompt & Flash Reload */

#include "usb_ramdisk.h"

#ifdef HOST_UNIT_TEST

typedef uint8_t (*rd_stream_byte_fn)(void *ctx);
typedef uint8_t (*rd_mem_read_fn)(uint32_t pos, void *ctx);
typedef void    (*rd_mem_write_fn)(uint32_t pos, uint8_t val, void *ctx);

static int lz4_stream_decode(uint32_t src_len, uint32_t max_dst_len,
                             rd_stream_byte_fn src_next,
                             rd_mem_read_fn mem_rd,
                             rd_mem_write_fn mem_wr,
                             void *ctx)

#else

#include "usb_hid.h"

#define FLASH_RD_OFF_4MB   0x00130000u
#define PMRD_MAGIC         0x504D5244u
#define MAX_RD_LZ4_BYTES   0x002C0000u
#define SYS_PWR_WARM_BIT   (1u << 16)

#define SYS_ROMDISK_REG    (*(volatile uint32_t *)(usb9_sys_base() + 0x0020u))
#define SYS_RD_PAGE_REG    (*(volatile uint32_t *)(usb9_sys_base() + 0x0024u))
#define SYS_VIDEO_REG      (*(volatile uint32_t *)(usb9_sys_base() + 0x0018u))
#define SYS_TIME_US_REG    (*(volatile uint32_t *)(usb9_sys_base() + 0x001Cu))
#define SYS_PWR_REG        (*(volatile uint32_t *)(usb9_sys_base() + 0x0028u))
#define SPI_CTRL_REG       (*(volatile uint32_t *)(usb9_sys_base() + 0x2000u))
#define SPI_STAT_REG       (*(volatile uint32_t *)(usb9_sys_base() + 0x2004u))
#define SPI_XFER8_REG      (*(volatile uint32_t *)(usb9_sys_base() + 0x2008u))

#define MAC_VCB_QHDR_HEAD  (*(volatile uint32_t *)0x0358u)
#define MAC_BOOT_DRIVE     (*(volatile int16_t  *)0x0210u)
#define MAC_SCRN_BASE      (*(volatile uint32_t *)0x0824u)
#define MAC_START_BOOT_EL  (*(volatile uint16_t *)0x0B0Eu)

#endif

#ifdef HOST_UNIT_TEST
{
    uint32_t src_rem = src_len;
    uint32_t dst_pos = 0u;

    while (src_rem > 0u) {
        uint8_t tok = src_next(ctx);
        src_rem--;
        uint32_t lit_len = (uint32_t)(tok >> 4);

        if (lit_len == 15u) {
            uint8_t extra;
            do {
                if (src_rem == 0u)
                    return -1;
                extra = src_next(ctx);
                src_rem--;
                lit_len += extra;
            } while (extra == 255u);
        }

        if (src_rem < lit_len || (max_dst_len - dst_pos) < lit_len)
            return -1;

        for (uint32_t i = 0u; i < lit_len; i++) {
            mem_wr(dst_pos++, src_next(ctx), ctx);
        }
        src_rem -= lit_len;

        if (src_rem == 0u)
            break;

        if (src_rem < 2u)
            return -1;
        uint32_t lo = src_next(ctx);
        uint32_t hi = src_next(ctx);
        src_rem -= 2u;
        uint32_t offset = lo | (hi << 8);
        if (offset == 0u || offset > dst_pos)
            return -1;

        uint32_t match_len = (uint32_t)(tok & 0x0Fu) + 4u;
        if ((tok & 0x0Fu) == 15u) {
            uint8_t extra;
            do {
                if (src_rem == 0u)
                    return -1;
                extra = src_next(ctx);
                src_rem--;
                match_len += extra;
            } while (extra == 255u);
        }

        if ((max_dst_len - dst_pos) < match_len)
            return -1;

        uint32_t mp = dst_pos - offset;
        for (uint32_t i = 0u; i < match_len; i++) {
            uint8_t b = mem_rd(mp + i, ctx);
            mem_wr(dst_pos++, b, ctx);
        }
    }

    return (int)dst_pos;
}

int usb9_lz4_decompress_stream(uint32_t src_len, uint32_t max_dst_len,
                               rd_stream_byte_fn src_next,
                               rd_mem_read_fn mem_rd,
                               rd_mem_write_fn mem_wr,
                               void *ctx)
{
    return lz4_stream_decode(src_len, max_dst_len, src_next, mem_rd, mem_wr, ctx);
}

#else

typedef struct {
    volatile uint8_t *base;
    uint16_t          w;
    uint16_t          h;
    uint16_t          rowbytes;
    uint8_t           dshift;
    uint8_t           black_val;
} fb_geom_t;

static void fb_put_pixel(const fb_geom_t *g, uint16_t x, uint16_t y, uint8_t black)
{
    uint8_t bpp = (uint8_t)(1u << g->dshift);
    uint32_t bit_off = (uint32_t)x * bpp;
    volatile uint8_t *p = &g->base[(uint32_t)y * g->rowbytes + (bit_off >> 3)];
    if (bpp == 8u) {
        *p = black ? 0xFFu : 0x00u;
        return;
    }
    uint8_t sh = (uint8_t)(8u - bpp - (bit_off & 7u));
    uint8_t mask = (uint8_t)(((1u << bpp) - 1u) << sh);
    uint8_t cur = *p;
    if (black)
        *p = (uint8_t)(cur | mask);
    else
        *p = (uint8_t)(cur & ~mask);
}

static void fb_fill_rect(const fb_geom_t *g, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint8_t black)
{
    for (uint16_t dy = 0u; dy < h; dy++) {
        for (uint16_t dx = 0u; dx < w; dx++)
            fb_put_pixel(g, (uint16_t)(x + dx), (uint16_t)(y + dy), black);
    }
}

static void rd_progress_tick(usb9_state_t *st, const fb_geom_t *fb,
                             uint32_t *last_us, uint16_t *prev_px,
                             uint16_t target_px, uint8_t force)
{
    uint32_t now = SYS_TIME_US_REG;
    if (!force && (uint32_t)(now - *last_us) < 16000u)
        return;
    *last_us = now;
    usb9_poll_mouse_now(st);
    if (!fb)
        return;
    if (target_px > 148u)
        target_px = 148u;
    if (target_px > *prev_px) {
        uint16_t bx = (uint16_t)((fb->w - 176u) / 2u);
        uint16_t by = (uint16_t)((fb->h - 32u) / 2u + 48u);
        fb_fill_rect(fb, (uint16_t)(bx + 14u + *prev_px), (uint16_t)(by + 21u),
                     (uint16_t)(target_px - *prev_px), 6u, 1u);
        *prev_px = target_px;
    }
}

/* Dedicated inlined LZ4 decoder: pipelined 32-bit SPI read + 32 KB paged LPDDR writes */
static int lz4_spi_to_rd(usb9_state_t *st, const fb_geom_t *prog_fb,
                         uint32_t *last_us, uint16_t *prev_px,
                         uint32_t sys_base, uint32_t src_len, uint32_t max_dst_len)
{
    volatile uint32_t *spi_st  = (volatile uint32_t *)(uintptr_t)(sys_base + 0x2004u);
    volatile uint32_t *spi_x32 = (volatile uint32_t *)(uintptr_t)(sys_base + 0x200Cu);
    volatile uint32_t *rd_page = (volatile uint32_t *)(uintptr_t)(sys_base + 0x0024u);
    volatile uint8_t  *win     = (volatile uint8_t  *)(uintptr_t)(sys_base + 0x8000u);

    uint32_t cur_page  = 0xFFFFFFFFu;
    uint32_t last_mark = 0xFFFFFFFFu;
    uint32_t max_blks  = max_dst_len >> 9;
    uint32_t src_rem   = src_len;
    uint32_t dst_pos   = 0u;
    uint32_t spi_w     = 0u;
    uint8_t  spi_avail = 0u;

    /* Pre-kick first 32-bit flash word after the caller's 0x03 read command */
    while ((*spi_st & 1u) != 0u) {
    }
    *spi_x32 = 0xFFFFFFFFu;

#define SPI_NEXT_BYTE(out_b)                                \
    do {                                                    \
        if (spi_avail == 0u) {                              \
            while ((*spi_st & 1u) != 0u) {                  \
            }                                               \
            spi_w = *spi_x32;                               \
            *spi_x32 = 0xFFFFFFFFu;                         \
            spi_avail = 4u;                                 \
        }                                                   \
        (out_b) = (uint8_t)(spi_w >> 24);                   \
        spi_w <<= 8;                                        \
        spi_avail--;                                        \
    } while (0)

    while (src_rem > 0u) {
        if ((dst_pos >> 13) != last_mark) {
            last_mark = dst_pos >> 13;
            uint16_t px = max_blks ? (uint16_t)(((dst_pos >> 9) * 133u) / max_blks) : 0u;
            rd_progress_tick(st, prog_fb, last_us, prev_px, px, 0u);
        }

        uint8_t tok;
        SPI_NEXT_BYTE(tok);
        src_rem--;
        uint32_t lit_len = (uint32_t)(tok >> 4);

        if (lit_len == 15u) {
            uint8_t extra;
            do {
                if (src_rem == 0u)
                    goto fail;
                SPI_NEXT_BYTE(extra);
                src_rem--;
                lit_len += extra;
            } while (extra == 255u);
        }

        if (src_rem < lit_len || (max_dst_len - dst_pos) < lit_len)
            goto fail;

        src_rem -= lit_len;
        while (lit_len > 0u) {
            uint32_t pg  = dst_pos >> 15;
            uint32_t off = dst_pos & 0x7FFFu;
            uint32_t avail_pg = 32768u - off;
            uint32_t chunk = (lit_len < avail_pg) ? lit_len : avail_pg;
            if (chunk > 8192u)
                chunk = 8192u;
            if (pg != cur_page) {
                cur_page = pg;
                *rd_page = pg;
            }
            volatile uint8_t *d = win + off;
            for (uint32_t i = 0u; i < chunk; i++) {
                uint8_t b;
                SPI_NEXT_BYTE(b);
                d[i] = b;
            }
            dst_pos += chunk;
            lit_len -= chunk;
            if (lit_len > 0u) {
                uint16_t px = max_blks ? (uint16_t)(((dst_pos >> 9) * 133u) / max_blks) : 0u;
                rd_progress_tick(st, prog_fb, last_us, prev_px, px, 0u);
            }
        }

        if (src_rem == 0u)
            break;

        if (src_rem < 2u)
            goto fail;
        uint8_t lo_b, hi_b;
        SPI_NEXT_BYTE(lo_b);
        SPI_NEXT_BYTE(hi_b);
        src_rem -= 2u;
        uint32_t offset = (uint32_t)lo_b | ((uint32_t)hi_b << 8);
        if (offset == 0u || offset > dst_pos)
            goto fail;

        uint32_t match_len = (uint32_t)(tok & 0x0Fu) + 4u;
        if ((tok & 0x0Fu) == 15u) {
            uint8_t extra;
            do {
                if (src_rem == 0u)
                    goto fail;
                SPI_NEXT_BYTE(extra);
                src_rem--;
                match_len += extra;
            } while (extra == 255u);
        }

        if ((max_dst_len - dst_pos) < match_len)
            goto fail;

        uint32_t mp = dst_pos - offset;
        uint32_t src_pg = mp >> 15;
        uint32_t dst_pg = dst_pos >> 15;
        if (src_pg == dst_pg && ((mp + match_len - 1u) >> 15) == src_pg &&
            ((dst_pos + match_len - 1u) >> 15) == dst_pg) {
            if (dst_pg != cur_page) {
                cur_page = dst_pg;
                *rd_page = dst_pg;
            }
            volatile uint8_t *s = win + (mp & 0x7FFFu);
            volatile uint8_t *d = win + (dst_pos & 0x7FFFu);
            for (uint32_t i = 0u; i < match_len; i++)
                d[i] = s[i];
            dst_pos += match_len;
        } else {
            for (uint32_t i = 0u; i < match_len; i++) {
                uint32_t spg = (mp + i) >> 15;
                if (spg != cur_page) {
                    cur_page = spg;
                    *rd_page = spg;
                }
                uint8_t b = win[(mp + i) & 0x7FFFu];
                uint32_t dpg = dst_pos >> 15;
                if (dpg != cur_page) {
                    cur_page = dpg;
                    *rd_page = dpg;
                }
                win[dst_pos & 0x7FFFu] = b;
                dst_pos++;
            }
        }
    }

#undef SPI_NEXT_BYTE
    while ((*spi_st & 1u) != 0u) {
    }
    return (int)dst_pos;

fail:
    while ((*spi_st & 1u) != 0u) {
    }
    return -1;
}

static int read_flash_pmrd_hdr(uint32_t hdr[4])
{
    if (!usb9_spi_read_jedec_4mb() && (SYS_ROMDISK_REG & SYS_RD_FLAG_FLASH) == 0u)
        return 0;
    usb9_spi_read_words(FLASH_RD_OFF_4MB, hdr, 4u);
    if (hdr[0] != PMRD_MAGIC || hdr[1] == 0u || (hdr[1] & 511u) != 0u ||
        hdr[1] > (SYS_RD_MAX_BLOCKS * 512u) || hdr[2] == 0u || hdr[2] > MAX_RD_LZ4_BYTES)
        return 0;
    return 1;
}

static usb_msc_drive_t *find_ramdisk_drive(usb9_state_t *st)
{
    if (!st)
        return 0;
    for (uint8_t i = 0u; i < st->drive_count && i < USB9_MAX_DRIVES; i++) {
        if (st->drives[i].active && st->drives[i].is_romdisk)
            return &st->drives[i];
    }
    return 0;
}

static void update_ramdisk_drive_size(usb_msc_drive_t *drv, uint32_t blocks)
{
    if (!drv)
        return;
    drv->block_count   = blocks;
    drv->part_blocks   = blocks;
    drv->dqe.dQDrvSz   = (uint16_t)(blocks & 0xFFFFu);
    drv->dqe.dQDrvSz2  = (uint16_t)(blocks >> 16);
}

void usb9_ramdisk_cold_init(void)
{
    uint32_t rd = SYS_ROMDISK_REG;
    if ((SYS_PWR_REG & SYS_PWR_WARM_BIT) == 0u && (rd & SYS_RD_BLKS_MASK) != 0u) {
        if ((rd & SYS_RD_FLAG_FLASH) == 0u) {
            /* Legacy boot ROM already unpacked PMRD into LPDDR */
            SYS_ROMDISK_REG = (rd & SYS_RD_BLKS_MASK) | SYS_RD_FLAG_FLASH | SYS_RD_FLAG_LOADED;
        } else {
            /* Deferred boot ROM probed header only: keep LOADED=0, ACTIVE=0 */
            SYS_ROMDISK_REG = (rd & SYS_RD_BLKS_MASK) | SYS_RD_FLAG_FLASH;
        }
    }
}

uint8_t usb9_ramdisk_has_hfs(usb9_state_t *st)
{
    uint8_t *sec = st->sec_buf;
    if (usb9_romdisk_rw(2u, 1u, sec, 0u) != 0)
        return 0u;
    return (*(uint16_t *)sec == 0x4244u) ? 1u : 0u;
}

static uint8_t hid_report_has_r(hid_input_state_t *hid, const uint8_t *buf, uint16_t len)
{
    usb_hid_mac_evt_t evts[16];
    (void)usb_hid_decode_report(hid, buf, len, evts, 16u);
    for (uint8_t i = 0u; i < hid->active_key_count; i++) {
        if (hid->active_keys[i] == 0x15u) /* HID Keyboard 'R' */
            return 1u;
    }
    return 0u;
}

uint8_t usb9_check_r_key_startup(usb9_state_t *st)
{
    if (!st || !st->usb_ready || st->hid_ctx_count == 0u)
        return 0u;

    for (uint8_t i = 0u; i < st->hid_ctx_count && i < USB9_MAX_HID_CTXS; i++) {
        usb9_hid_ctx_t *ctx = &st->hid_ctxs[i];
        if (!ctx->active || ctx->dev_idx >= USB_MAX_DEVS ||
            (ctx->hid.caps.cap_flags & HID_CAP_KEYBOARD) == 0u)
            continue;
        usb_device_t *dev = &st->bus.devs[ctx->dev_idx];
        if (dev->addr == 0u)
            continue;

        for (uint8_t r = 0u; r < ctx->hid.caps.report_count; r++) {
            const hid_input_report_t *rep = &ctx->hid.caps.reports[r];
            if ((rep->kinds & HID_CAP_KEYBOARD) == 0u)
                continue;
            uint16_t rbytes = (uint16_t)((rep->total_bits + 7u) >> 3);
            if (rbytes == 0u || rbytes > (uint16_t)sizeof(st->rx_buf))
                rbytes = 8u;
            int gl = usb_ctrl_xfer(st, dev, 0xA1u, 0x01u,
                                   (uint16_t)(0x0100u | rep->report_id),
                                   dev->hid_eps[ctx->ep_idx].iface,
                                   st->rx_buf, rbytes);
            if (gl > 0 && hid_report_has_r(&ctx->hid, st->rx_buf, (uint16_t)gl))
                return 1u;
        }
    }

    /* Brief interrupt-IN poll (up to ~20 ms) in case device queued a fresh key report */
    for (uint8_t pass = 0u; pass < 4u; pass++) {
        for (uint8_t i = 0u; i < st->hid_ctx_count && i < USB9_MAX_HID_CTXS; i++) {
            usb9_hid_ctx_t *ctx = &st->hid_ctxs[i];
            if (!ctx->active || ctx->dev_idx >= USB_MAX_DEVS ||
                (ctx->hid.caps.cap_flags & HID_CAP_KEYBOARD) == 0u)
                continue;
            usb_device_t *dev = &st->bus.devs[ctx->dev_idx];
            if (dev->addr == 0u)
                continue;
            int rlen = usb_int_in_poll_slot(st, dev, ctx->ep_idx, ctx->slot,
                                            st->rx_buf, (uint16_t)sizeof(st->rx_buf));
            if (rlen > 0 && hid_report_has_r(&ctx->hid, st->rx_buf, (uint16_t)rlen))
                return 1u;
        }
        usb_delay_ms(5u);
    }
    return 0u;
}

static int usb9_ramdisk_load_from_flash_ui(usb9_state_t *st, const fb_geom_t *prog_fb)
{
    uint32_t hdr[4];
    uint8_t prev_poll = st ? st->in_poll : 0u;
    if (st)
        st->in_poll = 1u;

    volatile uint32_t *gpio_out = (volatile uint32_t *)(uintptr_t)(usb9_gpio_base() + 0x0000u);
    uint32_t resets = *gpio_out & 0x70u;
    *gpio_out = resets | 0x06u; /* Cyan LED while unpacking PMRD */

    if (!read_flash_pmrd_hdr(hdr)) {
        *gpio_out = resets | 0x02u;
        if (st) st->in_poll = prev_poll;
        return -20;
    }
    uint32_t rd_raw = hdr[1];
    uint32_t rd_lz4 = hdr[2];
    uint32_t rd_exp = hdr[3];

    uint32_t sys_base = usb9_sys_base();
    uint32_t last_us  = SYS_TIME_US_REG;
    uint16_t prev_px  = 0u;

    SPI_CTRL_REG = 0x0001u;
    (void)usb9_spi_xfer32((0x03u << 24) | (FLASH_RD_OFF_4MB + 16u));
    int dec_len = lz4_spi_to_rd(st, prog_fb, &last_us, &prev_px, sys_base, rd_lz4, rd_raw);
    SPI_CTRL_REG = 0x0000u;

    if (dec_len != (int)rd_raw) {
        SYS_RD_PAGE_REG = 0u;
        *gpio_out = resets | 0x02u;
        if (st) st->in_poll = prev_poll;
        return -20;
    }

    uint32_t sum = 0u;
    uint32_t nwords = rd_raw >> 2;
    uint32_t nchunks = nwords >> 7;
    uint32_t widx = 0u;
    uint32_t page = 0u;
    while (widx < nwords) {
        SYS_RD_PAGE_REG = page++;
        volatile uint32_t *wptr = (volatile uint32_t *)(uintptr_t)(sys_base + 0x8000u);
        uint32_t chunk = ((nwords - widx) > 8192u) ? 8192u : (nwords - widx);
        for (uint32_t i = 0u; i < chunk; i++)
            sum += wptr[i];
        widx += chunk;
        uint16_t px = nchunks ? (uint16_t)(133u + (((widx >> 7) * 15u) / nchunks)) : 148u;
        rd_progress_tick(st, prog_fb, &last_us, &prev_px, px, 0u);
    }
    rd_progress_tick(st, prog_fb, &last_us, &prev_px, 148u, 1u);
    SYS_RD_PAGE_REG = 0u;
    *gpio_out = resets | 0x02u; /* steady Green idle */
    if (st)
        st->in_poll = prev_poll;

    if (sum != rd_exp)
        return -20;

    SYS_ROMDISK_REG = (rd_raw >> 9) | SYS_RD_FLAG_FLASH | SYS_RD_FLAG_LOADED | SYS_RD_FLAG_ACTIVE;
    return 0;
}

int usb9_ramdisk_load_from_flash(usb9_state_t *st)
{
    return usb9_ramdisk_load_from_flash_ui(st, 0);
}

static void activate_and_mount_boot_rd_ui(usb9_state_t *st, const fb_geom_t *prog_fb)
{
    uint32_t cur = SYS_ROMDISK_REG;
    if ((cur & SYS_RD_BLKS_MASK) == 0u || st->rd_registered || usb9_vol_mounted())
        return;

    if ((cur & SYS_RD_FLAG_LOADED) == 0u && (cur & SYS_RD_FLAG_FLASH) != 0u) {
        if (usb9_ramdisk_load_from_flash_ui(st, prog_fb) != 0)
            return;
        cur = SYS_ROMDISK_REG;
    }

    SYS_ROMDISK_REG = cur | SYS_RD_FLAG_ACTIVE;
    usb_msc_drive_t *drv = usb9_register_romdisk_drive(st, cur & SYS_RD_BLKS_MASK);
    if (drv && drv->drv_num > 0 && drv->drv_num < 16)
        MAC_START_BOOT_EL |= (uint16_t)(1u << drv->drv_num);
}

/* 5x7 MSB-first font bitmaps for "Press R for ROM Disk" and "Loading ROM Disk..." */
static const uint8_t *lookup_glyph(char ch)
{
    static const struct { char ch; uint8_t rows[7]; } glyphs[] = {
        { 'P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 } },
        { 'r', { 0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10 } },
        { 'e', { 0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E } },
        { 's', { 0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E } },
        { ' ', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
        { 'R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 } },
        { 'f', { 0x06, 0x09, 0x08, 0x1E, 0x08, 0x08, 0x08 } },
        { 'o', { 0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E } },
        { 'O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
        { 'M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 } },
        { 'D', { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E } },
        { 'i', { 0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E } },
        { 'k', { 0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12 } },
        { 'L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F } },
        { 'a', { 0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F } },
        { 'd', { 0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F } },
        { 'n', { 0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11 } },
        { 'g', { 0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x0E } },
        { '.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C } }
    };
    for (uint32_t i = 0u; i < (uint32_t)(sizeof(glyphs) / sizeof(glyphs[0])); i++) {
        if (glyphs[i].ch == ch)
            return glyphs[i].rows;
    }
    return glyphs[4].rows;
}

static int fb_get_geom(fb_geom_t *g)
{
    uint32_t vid = SYS_VIDEO_REG;
    if ((vid & (1u << 3)) == 0u)
        return 0;

    uint32_t scrn = MAC_SCRN_BASE;
    if (scrn == 0u || scrn == 0xFFFFFFFFu)
        return 0;
    if (usb9_mmu32() && (scrn >> 20) == 0x00Bu)
        scrn |= 0xFB000000u;
    else if (!usb9_mmu32() && (scrn >> 24) == 0xFBu)
        scrn &= 0x00FFFFFFu;

    uint8_t sense = (uint8_t)(vid & 7u);
    g->w = (sense == 2u) ? 512u : 640u;
    g->h = (sense == 2u) ? 384u : 480u;
    g->dshift = (uint8_t)((vid >> 4) & 3u);
    g->rowbytes = (uint16_t)((g->w << g->dshift) >> 3);
    g->black_val = (uint8_t)((1u << (1u << g->dshift)) - 1u);
    if (g->dshift == 3u) g->black_val = 0xFFu;
    g->base = (volatile uint8_t *)(uintptr_t)scrn;
    return 1;
}

static uint8_t fb_get_pixel(const fb_geom_t *g, uint16_t x, uint16_t y)
{
    uint8_t bpp = (uint8_t)(1u << g->dshift);
    uint32_t bit_off = (uint32_t)x * bpp;
    uint8_t cur = g->base[(uint32_t)y * g->rowbytes + (bit_off >> 3)];
    if (bpp == 8u)
        return cur ? 1u : 0u;
    uint8_t sh = (uint8_t)(8u - bpp - (bit_off & 7u));
    uint8_t mask = (uint8_t)((1u << bpp) - 1u);
    return (((cur >> sh) & mask) != 0u) ? 1u : 0u;
}

static void render_prompt_box(const fb_geom_t *g, const char *msg, uint16_t bh)
{
    const uint16_t bx = (uint16_t)((g->w - 176u) / 2u);
    const uint16_t by = (uint16_t)((g->h - 32u) / 2u + 48u);
    const uint16_t bw = 176u;
    uint8_t phase = 0u;
    if (!msg)
        phase = (uint8_t)(fb_get_pixel(g, (uint16_t)(bx - 1u), by) ^ (((bx - 1u) ^ by) & 1u));

    for (uint16_t dy = 0u; dy < bh; dy++) {
        uint16_t py = (uint16_t)(by + dy);
        for (uint16_t dx = 0u; dx < bw; dx++) {
            uint16_t px = (uint16_t)(bx + dx);
            uint8_t black;
            if (msg) {
                black = (dy == 0u || dy == bh - 1u || dx == 0u || dx == bw - 1u) ? 1u : 0u;
                if (bh >= 36u && dx >= 12u && dx < 164u && dy >= 19u && dy < 29u &&
                    (dy == 19u || dy == 28u || dx == 12u || dx == 163u))
                    black = 1u;
            } else {
                black = (uint8_t)(((px ^ py) & 1u) ^ phase);
            }
            fb_put_pixel(g, px, py, black);
        }
    }

    if (!msg)
        return;

    uint16_t len = 0u;
    while (msg[len] != '\0')
        len++;
    uint16_t tw = (len > 0u) ? (uint16_t)(len * 6u - 1u) : 0u;
    uint16_t tx = (uint16_t)(bx + (bw - tw) / 2u);
    uint16_t ty = (bh >= 36u) ? (uint16_t)(by + 6u) : (uint16_t)(by + 9u);
    for (uint16_t c = 0u; c < len; c++) {
        const uint8_t *rows = lookup_glyph(msg[c]);
        for (uint16_t r = 0u; r < 7u; r++) {
            uint8_t bits = rows[r];
            for (uint16_t col = 0u; col < 5u; col++) {
                if (bits & (0x10u >> col))
                    fb_put_pixel(g, (uint16_t)(tx + c * 6u + col), (uint16_t)(ty + r), 1u);
            }
        }
    }
}

void usb9_ramdisk_on_key(usb9_state_t *st, uint8_t usage, uint8_t down)
{
    if (!st || !down || usage != 0x15u) /* 'R' */
        return;
    if ((SYS_ROMDISK_REG & SYS_RD_BLKS_MASK) == 0u || st->rd_registered || usb9_vol_mounted())
        return;

    fb_geom_t g;
    uint8_t has_fb = (st->rd_prompt_drawn && fb_get_geom(&g)) ? 1u : 0u;
    if (has_fb && (SYS_ROMDISK_REG & SYS_RD_FLAG_LOADED) == 0u &&
        (SYS_ROMDISK_REG & SYS_RD_FLAG_FLASH) != 0u) {
        render_prompt_box(&g, "Loading ROM Disk...", 36u);
        activate_and_mount_boot_rd_ui(st, &g);
        render_prompt_box(&g, 0, 36u);
        st->rd_prompt_drawn = 0u;
        return;
    }
    if (has_fb) {
        render_prompt_box(&g, 0, 24u);
        st->rd_prompt_drawn = 0u;
    }
    activate_and_mount_boot_rd_ui(st, 0);
}

void usb9_ramdisk_vbl_prompt(usb9_state_t *st)
{
    if (!st)
        return;
    if (usb9_vol_mounted()) {
        st->scsi.rd_boot_defer_scsi = 0u;
        if (st->rd_prompt_drawn) {
            fb_geom_t g;
            if (fb_get_geom(&g))
                render_prompt_box(&g, 0, 24u);
            st->rd_prompt_drawn = 0u;
        }
        return;
    }
    if (st->rd_registered || (SYS_ROMDISK_REG & SYS_RD_BLKS_MASK) == 0u)
        return;

    uint32_t misses = st->scsi_boot_misses;
    uint32_t delta  = misses - st->last_scsi_misses;
    st->last_scsi_misses = misses;

    if (misses >= 16u && delta > 0u) {
        st->rd_idle_vbls = 0u;
        if (!st->rd_prompt_drawn) {
            fb_geom_t g;
            if (fb_get_geom(&g)) {
                render_prompt_box(&g, "Press R for ROM Disk", 24u);
                st->rd_prompt_drawn = 1u;
                usb_uart_puts("RD ?\r\n");
            }
        }
    } else if (st->rd_prompt_drawn && ++st->rd_idle_vbls >= 180u) {
        fb_geom_t g;
        if (fb_get_geom(&g))
            render_prompt_box(&g, 0, 24u);
        st->rd_prompt_drawn = 0u;
    }
}

int16_t usb9_ramdisk_status_cs(usb9_state_t *st, uint16_t cs, uint8_t *pb)
{
    if (cs != PANOMAC_CS_RD_INFO)
        return -18;

    uint32_t hdr[4];
    uint16_t flash_blks = 0u;
    st->in_poll = 1u;
    if (read_flash_pmrd_hdr(hdr))
        flash_blks = (uint16_t)(hdr[1] >> 9);
    st->in_poll = 0u;

    uint32_t reg = SYS_ROMDISK_REG;
    usb_msc_drive_t *drv = find_ramdisk_drive(st);
    uint8_t mounted = (drv && drv->drv_num > 0) ? usb9_drive_is_mounted(drv->drv_num) : 0u;

    uint8_t flags = 0u;
    if ((reg & SYS_RD_FLAG_ACTIVE) != 0u) flags |= (1u << 0);
    if ((reg & SYS_RD_FLAG_FLASH)  != 0u) flags |= (1u << 1);
    if (mounted)                          flags |= (1u << 2);
    if (flash_blks > 0u)                  flags |= (1u << 3);
    if (mounted && drv->drv_num == MAC_BOOT_DRIVE) flags |= (1u << 4);

    uint16_t cur_blks = ((reg & SYS_RD_FLAG_LOADED) != 0u)
                      ? (uint16_t)(reg & SYS_RD_BLKS_MASK)
                      : 0u;
    *(uint32_t *)(pb + 28u) = PMRD_MAGIC;
    *(uint16_t *)(pb + 32u) = cur_blks;
    pb[34] = flags;
    pb[35] = 0u;
    *(int16_t *)(pb + 36u)  = drv ? drv->drv_num : 0;
    *(uint16_t *)(pb + 38u) = flash_blks;
    return 0;
}

int16_t usb9_ramdisk_ctl_cs(usb9_state_t *st, uint16_t cs, uint8_t *pb)
{
    if (cs == PANOMAC_CS_RD_ENABLE) {
        uint16_t want_blks = *(uint16_t *)(pb + 28u);
        uint32_t reg = SYS_ROMDISK_REG;
        uint32_t blks;
        if ((reg & SYS_RD_FLAG_LOADED) == 0u) {
            /* Deferred flash image was NOT requested via 'R': initialize a clean RAM disk */
            uint32_t sys_base = usb9_sys_base();
            SYS_RD_PAGE_REG = 0u;
            volatile uint32_t *w32 = (volatile uint32_t *)(uintptr_t)(sys_base + 0x8000u);
            for (uint32_t w = 0u; w < 512u; w++)
                w32[w] = 0u;
            blks = (want_blks > 0u && want_blks <= SYS_RD_MAX_BLOCKS)
                 ? (uint32_t)want_blks
                 : SYS_RD_MAX_BLOCKS;
        } else {
            blks = (want_blks > 0u && want_blks <= SYS_RD_MAX_BLOCKS)
                 ? (uint32_t)want_blks
                 : ((reg & SYS_RD_BLKS_MASK) ? (reg & SYS_RD_BLKS_MASK) : SYS_RD_MAX_BLOCKS);
        }

        SYS_ROMDISK_REG = (reg & SYS_RD_FLAG_FLASH) | SYS_RD_FLAG_LOADED | SYS_RD_FLAG_ACTIVE | blks;

        usb_msc_drive_t *drv = find_ramdisk_drive(st);
        if (!drv) {
            drv = usb9_register_romdisk_drive(st, blks);
        } else {
            update_ramdisk_drive_size(drv, blks);
        }
        if (!drv)
            return -56;

        *(int16_t *)(pb + 28u)  = drv->drv_num;
        *(uint16_t *)(pb + 30u) = (uint16_t)blks;
        return 0;
    }

    if (cs == PANOMAC_CS_RD_RELOAD) {
        int rc = usb9_ramdisk_load_from_flash(st);
        if (rc != 0)
            return (int16_t)rc;
        uint32_t blks = SYS_ROMDISK_REG & SYS_RD_BLKS_MASK;
        usb_msc_drive_t *drv = find_ramdisk_drive(st);
        if (!drv)
            drv = usb9_register_romdisk_drive(st, blks);
        else
            update_ramdisk_drive_size(drv, blks);
        return drv ? 0 : -56;
    }

    return -17;
}

void usb9_ramdisk_init_icon(uint32_t out[69])
{
    static const uint32_t pat[16] = {
        0x00000000u, /* 0: blank */
        0x3FFFFFC0u, /* 1: y=2, mask[2] */
        0x20000020u, /* 2: y=3 */
        0x23FFFC18u, /* 3: y=4 */
        0x22000404u, /* 4: y=5,8 */
        0x22038404u, /* 5: y=6,7 */
        0x23FFFC04u, /* 6: y=9 */
        0x20000004u, /* 7: y=10,11,26..28 */
        0x23FFFFC4u, /* 8: y=12,25 */
        0x22000044u, /* 9: y=13,14,24 */
        0x223C3C44u, /* 10: y=15 chip notch */
        0x22FFFE44u, /* 11: y=16,18,20,22 chip pins */
        0x223FFC44u, /* 12: y=17,19,21,23 chip body */
        0x3FFFFFFCu, /* 13: y=29, mask[5..29] */
        0x3FFFFFE0u, /* 14: mask[3] */
        0x3FFFFFF8u  /* 15: mask[4] */
    };
    static const uint8_t ico_map[28] = {
        1u, 2u, 3u, 4u, 5u, 5u, 4u, 6u,
        7u, 7u, 8u, 9u, 9u, 10u, 11u, 12u,
        11u, 12u, 11u, 12u, 11u, 12u, 9u, 8u,
        7u, 7u, 7u, 13u
    };
    static const uint8_t loc_str[17] = "\x10PanoMac RAM Disk";

    for (uint32_t i = 0u; i < 64u; i++)
        out[i] = 0u;
    for (uint32_t y = 2u; y < 30u; y++) {
        out[y]      = pat[ico_map[y - 2u]];
        out[32u + y] = pat[(y == 2u) ? 1u : (y == 3u) ? 14u : (y == 4u) ? 15u : 13u];
    }
    uint8_t *s = (uint8_t *)&out[64];
    for (uint32_t i = 0u; i < 17u; i++)
        s[i] = loc_str[i];
}

#endif /* !HOST_UNIT_TEST */
