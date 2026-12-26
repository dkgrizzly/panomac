/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Lightweight UART I/O Trap Profiler for PanoFast (compiled when PANOFAST_PROFILE=1) */

#include "panofast_state.h"

#ifdef PANOFAST_PROFILE

static inline uint32_t pf_gpio_base(void)
{
    return (*(volatile uint8_t *)0x0CB2u) ? 0x50FF1000u : 0x00FF1000u;
}

static void pf_putc(char c)
{
    uint32_t base = pf_gpio_base();
    while ((*(volatile uint32_t *)(uintptr_t)(base + 0x14u)) & 1u) {
    }
    *(volatile uint32_t *)(uintptr_t)(base + 0x10u) = (uint32_t)(uint8_t)c;
}

static void pf_puts(const char *s)
{
    while (*s)
        pf_putc(*s++);
}

static void pf_dec(uint32_t v)
{
    char buf[12];
    int i = 0;
    if (v == 0u) {
        pf_putc('0');
        return;
    }
    while (v > 0u) {
        buf[i++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (i > 0)
        pf_putc(buf[--i]);
}

static void pf_hex(uint32_t v)
{
    for (int sh = 28; sh >= 0; sh -= 4) {
        uint32_t d = (v >> sh) & 0xFu;
        pf_putc((char)(d < 10u ? ('0' + d) : ('A' + d - 10u)));
    }
}

static uint32_t pf_get_tool_trap(uint16_t trap_num)
{
    register uint32_t d0 __asm__("d0") = trap_num;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA746\n\t" /* _GetToolTrapAddress */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return a0;
}

static void pf_set_tool_trap(uint16_t trap_num, uint32_t addr)
{
    register uint32_t d0 __asm__("d0") = trap_num;
    register uint32_t a0 __asm__("a0") = addr;
    __asm__ volatile (
        ".short 0xA647\n\t" /* _SetToolTrapAddress */
        : "+a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

void pf_prof_maybe_dump(panofast_resident_t *st, uint32_t now_us)
{
    if (!st || !st->prof_en || st->in_prof)
        return;
    uint32_t dt = now_us - st->last_dump_us;
    if (dt < 1000000u)
        return;

    /* Lazily re-hook _WaitNextEvent ($A860) once Process Manager replaces it */
    if (st->wne_entry) {
        uint32_t cur_wne = pf_get_tool_trap(0xA860u);
        if (cur_wne != st->wne_entry && cur_wne != st->orig_wne) {
            st->orig_wne = cur_wne;
            pf_set_tool_trap(0xA860u, st->wne_entry);
        }
    }

    if (st->rd_bytes < 65536u && st->wr_bytes < 65536u) {
        st->last_dump_us = now_us;
        return;
    }
    st->in_prof = 1u;
    st->last_dump_us = now_us;

    pf_puts("PF dt="); pf_dec(dt);
    pf_puts(" RD="); pf_dec(st->rd_calls);
    pf_putc('/'); pf_dec(st->rd_bytes);
    pf_putc('/'); pf_dec(st->rd_us);
    pf_puts(" WR="); pf_dec(st->wr_calls);
    pf_putc('/'); pf_dec(st->wr_bytes);
    pf_putc('/'); pf_dec(st->wr_us);
    pf_puts(" WNE="); pf_dec(st->wne_calls);
    pf_putc('+'); pf_dec(st->wne_fast);
    pf_putc('/'); pf_dec(st->wne_us);
    pf_puts(" r"); pf_dec(st->wne_rej_mask);
    pf_putc(':'); pf_dec(st->wne_sleep_sample);
    pf_puts(" GAP="); pf_dec(st->gap_rw_wne_us);
    pf_putc(','); pf_dec(st->gap_wne_rw_us);
    pf_putc(','); pf_dec(st->gap_rw_rw_us);
    if (st->pc_cnt) {
        uint32_t n = st->pc_cnt < 16u ? st->pc_cnt : 16u;
        pf_puts(" PCS("); pf_dec(st->pc_cnt); pf_puts(")=");
        for (uint32_t i = 0u; i < n; i++) {
            if (i) pf_putc(',');
            pf_hex(st->pc_buf[i]);
        }
        st->pc_cnt = 0u;
    }
    pf_puts("\r\n");

    st->bm_calls      = 0u;
    st->bm_bytes      = 0u;
    st->bm_us         = 0u;
    st->rd_calls      = 0u;
    st->rd_bytes      = 0u;
    st->rd_us         = 0u;
    st->wr_calls      = 0u;
    st->wr_bytes      = 0u;
    st->wr_us         = 0u;
    st->wne_calls     = 0u;
    st->wne_us        = 0u;
    st->wne_fast      = 0u;
    st->wne_rej_mask  = 0u;
    st->gap_rw_wne_us = 0u;
    st->gap_wne_rw_us = 0u;
    st->gap_rw_rw_us  = 0u;
    st->in_prof       = 0u;
}

void pf_prof_record_rw(panofast_resident_t *st, uint32_t flags, uint32_t bytes, uint32_t dt_us, uint32_t t0_us, uint32_t t1_us)
{
    if (!st || !st->prof_en || st->in_prof)
        return;
    if (bytes > 0x01000000u)
        bytes = 0u;
    uint32_t is_wr  = flags & 1u;
    uint32_t is_drv = (flags >> 2) & 1u;
    if (is_drv)
        return;

    /* Gap before this RW started */
    uint32_t gap = t0_us - st->last_end_us;
    if (gap < 500000u) {
        if (st->last_kind == 2u)
            st->gap_wne_rw_us += gap;
        else if (st->last_kind == 1u)
            st->gap_rw_rw_us += gap;
    }
    st->last_end_us = t1_us;
    st->last_kind   = 1u;

    if (bytes >= 4096u)
        st->last_io_us = t1_us;

    if (is_wr) {
        st->wr_calls++;
        st->wr_bytes += bytes;
        st->wr_us    += dt_us;
    } else {
        st->rd_calls++;
        st->rd_bytes += bytes;
        st->rd_us    += dt_us;
    }
    pf_prof_maybe_dump(st, t1_us);
}

#endif
