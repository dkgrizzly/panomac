/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 2 MB Slot $9 Paged LPDDR Floppy Read-Ahead & Write-Back Cache */

#include "usb9_state.h"
#include "usb_msc.h"
#include "usb_floppy_cache.h"

#ifdef HOST_UNIT_TEST
extern void     fcache_host_set_page(uint8_t page);
extern uint8_t  fcache_host_get_page(void);
extern uint8_t *fcache_host_win_ptr(void);
extern int      fcache_host_rw_blocks(usb9_state_t *st, usb_msc_drive_t *drv,
                                      uint32_t lba, uint32_t count, void *buf, uint8_t dir_in);
extern void     fcache_host_log(const char *msg);

static inline void fcache_set_page(const usb9_state_t *st, uint8_t page)
{
    (void)st;
    fcache_host_set_page(page & 7u);
}

static inline uint8_t fcache_get_page(const usb9_state_t *st)
{
    (void)st;
    return fcache_host_get_page();
}

static inline uint8_t *fcache_win_ptr(const usb9_state_t *st, uint32_t off)
{
    (void)st;
    return fcache_host_win_ptr() + off;
}

static inline int fcache_phys_rw(usb9_state_t *st, usb_msc_drive_t *drv,
                                 uint32_t lba, uint32_t count, void *buf, uint8_t dir_in)
{
    return fcache_host_rw_blocks(st, drv, lba, count, buf, dir_in);
}

static inline void fcache_log_drop(uint16_t dirty)
{
    (void)dirty;
    fcache_host_log("USB: fcache drop dirty\r\n");
}
#else
static inline void fcache_set_page(const usb9_state_t *st, uint8_t page)
{
    *(volatile uint32_t *)(usb9_slot_base(st->slot) + FCACHE_PAGE_REG_OFF) = (uint32_t)(page & 7u);
}

static inline uint8_t fcache_get_page(const usb9_state_t *st)
{
    return (uint8_t)(*(volatile uint32_t *)(usb9_slot_base(st->slot) + FCACHE_PAGE_REG_OFF) & 7u);
}

static inline uint8_t *fcache_win_ptr(const usb9_state_t *st, uint32_t off)
{
    return (uint8_t *)(uintptr_t)(usb9_slot_base(st->slot) + FCACHE_WIN_OFF + off);
}

static inline int fcache_phys_rw(usb9_state_t *st, usb_msc_drive_t *drv,
                                 uint32_t lba, uint32_t count, void *buf, uint8_t dir_in)
{
    return usb_msc_rw_blocks(st, drv, lba, count, buf, dir_in);
}

static inline void fcache_log_drop(uint16_t dirty)
{
    (void)dirty;
    usb_uart_puts("fc drop ");
    usb_uart_dec((uint32_t)dirty);
    usb_uart_puts("\r\n");
}
#endif

static inline uint8_t bm_get(const uint8_t *bm, uint32_t idx)
{
    return (uint8_t)((bm[idx >> 3] >> (idx & 7u)) & 1u);
}

static inline void bm_set(uint8_t *bm, uint32_t idx)
{
    bm[idx >> 3] |= (uint8_t)(1u << (idx & 7u));
}

static inline void bm_clr(uint8_t *bm, uint32_t idx)
{
    bm[idx >> 3] &= (uint8_t)~(1u << (idx & 7u));
}

#ifndef HOST_UNIT_TEST
extern void usb9_copy_fast(void *dst, const void *src, uint32_t n);
#endif

static void copy512(uint8_t *dst, const uint8_t *src)
{
#ifndef HOST_UNIT_TEST
    usb9_copy_fast(dst, src, 512u);
#else
    if ((((uintptr_t)dst | (uintptr_t)src) & 3u) == 0u) {
        volatile uint32_t *d32 = (volatile uint32_t *)dst;
        const volatile uint32_t *s32 = (const volatile uint32_t *)src;
        for (uint32_t i = 0u; i < 128u; i++)
            d32[i] = s32[i];
    } else {
        volatile uint8_t *d8 = (volatile uint8_t *)dst;
        const volatile uint8_t *s8 = (const volatile uint8_t *)src;
        for (uint32_t i = 0u; i < 512u; i++)
            d8[i] = s8[i];
    }
#endif
}

void usb9_fcache_invalidate(usb9_state_t *st, uint8_t warn_dirty)
{
    if (!st)
        return;
    usb9_fcache_t *fc = &st->fcache;
    if (warn_dirty && fc->dirty_count > 0u)
        fcache_log_drop(fc->dirty_count);
    for (uint32_t i = 0u; i < FCACHE_BITMAP_BYTES; i++) {
        fc->valid[i] = 0u;
        fc->dirty[i] = 0u;
    }
    fc->drive_idx    = -1;
    fc->spt          = 18u;
    fc->total_blocks = 0u;
    fc->dirty_count  = 0u;
    fc->idle_ticks   = 0u;
}

void usb9_fcache_probe(usb9_state_t *st)
{
    if (!st)
        return;
    usb9_fcache_invalidate(st, 0u);
    st->fcache.hw_ok = 0u;

    fcache_set_page(st, 0u);
    if (fcache_get_page(st) != 0u)
        return;
    volatile uint32_t *p0 = (volatile uint32_t *)fcache_win_ptr(st, 0u);
    *p0 = 0x504D4630u;

    fcache_set_page(st, FCACHE_SCRATCH_PAGE);
    if (fcache_get_page(st) != FCACHE_SCRATCH_PAGE)
        return;
    volatile uint32_t *p7 = (volatile uint32_t *)fcache_win_ptr(st, 0u);
    *p7 = 0x504D4637u;
    if (*p7 != 0x504D4637u)
        return;

    fcache_set_page(st, 0u);
    if (*p0 != 0x504D4630u)
        return;

    st->fcache.hw_ok = 1u;
}

static uint16_t detect_spt(const usb_msc_drive_t *drv)
{
    return (drv->block_count >= 2880u) ? 18u : 9u;
}

static int bind_floppy_drive(usb9_state_t *st, usb_msc_drive_t *drv)
{
    usb9_fcache_t *fc = &st->fcache;
    int8_t d_idx = (int8_t)(drv - &st->drives[0]);

    if (fc->drive_idx == d_idx && fc->total_blocks == (uint16_t)drv->block_count)
        return 0;

    if (fc->drive_idx >= 0 && (uint8_t)fc->drive_idx < USB9_MAX_DRIVES && fc->dirty_count > 0u) {
        usb_msc_drive_t *prev = &st->drives[(uint8_t)fc->drive_idx];
        if (prev->active && prev->media_present && prev->is_ufi)
            (void)usb9_fcache_flush(st, prev, 0u);
    }

    usb9_fcache_invalidate(st, 1u);
    fc->drive_idx    = d_idx;
    fc->total_blocks = (uint16_t)drv->block_count;
    fc->spt          = detect_spt(drv);
    return 0;
}

static int fetch_track(usb9_state_t *st, usb_msc_drive_t *drv, uint32_t lba)
{
    usb9_fcache_t *fc = &st->fcache;
    uint32_t spt     = fc->spt ? fc->spt : 18u;
    uint32_t t_start = (lba / spt) * spt;
    uint32_t t_end   = t_start + spt - 1u;
    if (t_end >= fc->total_blocks)
        t_end = (uint32_t)fc->total_blocks - 1u;
    uint32_t t_cnt = t_end - t_start + 1u;

    uint8_t has_dirty = 0u;
    for (uint32_t k = t_start; k <= t_end; k++) {
        if (bm_get(fc->dirty, k)) {
            has_dirty = 1u;
            break;
        }
    }

    uint8_t same_page = ((t_start >> 9) == (t_end >> 9)) ? 1u : 0u;
    if (!has_dirty && same_page) {
        fcache_set_page(st, (uint8_t)(t_start >> 9));
        uint8_t *dst = fcache_win_ptr(st, (t_start & 511u) << 9);
        int rc = fcache_phys_rw(st, drv, t_start, t_cnt, dst, 1u);
        if (rc < 0)
            return rc;
    } else {
        fcache_set_page(st, FCACHE_SCRATCH_PAGE);
        uint8_t *scratch = fcache_win_ptr(st, 0u);
        int rc = fcache_phys_rw(st, drv, t_start, t_cnt, scratch, 1u);
        if (rc < 0)
            return rc;
        for (uint32_t k = t_start; k <= t_end; k++) {
            if (bm_get(fc->dirty, k))
                continue;
            fcache_set_page(st, FCACHE_SCRATCH_PAGE);
            copy512(st->sec_buf, fcache_win_ptr(st, (k - t_start) << 9));
            fcache_set_page(st, (uint8_t)(k >> 9));
            copy512(fcache_win_ptr(st, (k & 511u) << 9), st->sec_buf);
        }
    }

    for (uint32_t k = t_start; k <= t_end; k++)
        bm_set(fc->valid, k);
    return 0;
}

int usb9_fcache_rw(usb9_state_t *st, usb_msc_drive_t *drv,
                   uint32_t lba, uint32_t blocks, void *buf, uint8_t is_write)
{
    if (!st || !drv || !buf)
        return -1;
    if (blocks == 0u)
        return 0;

    usb9_fcache_t *fc = &st->fcache;
    if (!fc->hw_ok || !drv->is_ufi || drv->block_count == 0u ||
        drv->block_count > FCACHE_MAX_SECTORS || lba + blocks > drv->block_count) {
        return fcache_phys_rw(st, drv, lba, blocks, buf, is_write ? 0u : 1u);
    }

    (void)bind_floppy_drive(st, drv);
    fc->idle_ticks = 0u;

    uint8_t *ubuf = (uint8_t *)buf;
    if (is_write) {
        for (uint32_t s = lba; s < lba + blocks; s++) {
            fcache_set_page(st, (uint8_t)(s >> 9));
            copy512(fcache_win_ptr(st, (s & 511u) << 9), ubuf);
            bm_set(fc->valid, s);
            if (!bm_get(fc->dirty, s)) {
                bm_set(fc->dirty, s);
                fc->dirty_count++;
            }
            ubuf += 512u;
        }
        return 0;
    }

    for (uint32_t s = lba; s < lba + blocks; s++) {
        if (!bm_get(fc->valid, s)) {
            int rc = fetch_track(st, drv, s);
            if (rc < 0)
                return rc;
        }
        fcache_set_page(st, (uint8_t)(s >> 9));
        copy512(ubuf, fcache_win_ptr(st, (s & 511u) << 9));
        ubuf += 512u;
    }
    return 0;
}

int usb9_fcache_flush(usb9_state_t *st, usb_msc_drive_t *drv, uint8_t max_runs)
{
    if (!st || !drv)
        return -1;
    usb9_fcache_t *fc = &st->fcache;
    int8_t d_idx = (int8_t)(drv - &st->drives[0]);
    if (!fc->hw_ok || fc->drive_idx != d_idx || fc->dirty_count == 0u)
        return 0;
    if (!drv->active || !drv->ready || !drv->media_present || drv->write_prot)
        return -1;

    uint32_t total = fc->total_blocks;
    uint32_t spt   = fc->spt ? fc->spt : 18u;
    uint8_t  runs  = 0u;
    uint32_t s     = 0u;

    while (fc->dirty_count > 0u && s < total) {
        if (!bm_get(fc->dirty, s)) {
            s++;
            continue;
        }
        uint32_t run_start = s;
        uint32_t run_end   = s;
        while ((run_end + 1u) < total &&
               (run_end - run_start + 1u) < spt &&
               bm_get(fc->dirty, run_end + 1u)) {
            run_end++;
        }
        uint32_t run_len = run_end - run_start + 1u;

        uint8_t same_page = ((run_start >> 9) == (run_end >> 9)) ? 1u : 0u;
        int rc;
        if (same_page) {
            fcache_set_page(st, (uint8_t)(run_start >> 9));
            uint8_t *src = fcache_win_ptr(st, (run_start & 511u) << 9);
            rc = fcache_phys_rw(st, drv, run_start, run_len, src, 0u);
        } else {
            for (uint32_t k = 0u; k < run_len; k++) {
                uint32_t sec = run_start + k;
                fcache_set_page(st, (uint8_t)(sec >> 9));
                copy512(st->sec_buf, fcache_win_ptr(st, (sec & 511u) << 9));
                fcache_set_page(st, FCACHE_SCRATCH_PAGE);
                copy512(fcache_win_ptr(st, k << 9), st->sec_buf);
            }
            fcache_set_page(st, FCACHE_SCRATCH_PAGE);
            rc = fcache_phys_rw(st, drv, run_start, run_len, fcache_win_ptr(st, 0u), 0u);
        }
        if (rc < 0)
            return rc;

        for (uint32_t sec = run_start; sec <= run_end; sec++) {
            if (bm_get(fc->dirty, sec)) {
                bm_clr(fc->dirty, sec);
                if (fc->dirty_count > 0u)
                    fc->dirty_count--;
            }
        }
        s = run_end + 1u;
        runs++;
        if (max_runs > 0u && runs >= max_runs)
            break;
    }
    return 0;
}

void usb9_fcache_vbl_tick(usb9_state_t *st)
{
    if (!st || !st->fcache.hw_ok || st->fcache.dirty_count == 0u)
        return;

    usb9_fcache_t *fc = &st->fcache;
    if (fc->idle_ticks < 60u) {
        fc->idle_ticks++;
        return;
    }
    if (fc->drive_idx < 0 || (uint8_t)fc->drive_idx >= USB9_MAX_DRIVES)
        return;
    usb_msc_drive_t *drv = &st->drives[(uint8_t)fc->drive_idx];
    if (!drv->active || !drv->media_present || drv->write_prot)
        return;

    if (usb9_fcache_flush(st, drv, 1u) < 0)
        fc->idle_ticks = 30u; /* back off 0.5 s on transient flush error */
}
