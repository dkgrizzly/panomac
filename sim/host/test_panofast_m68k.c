/* SPDX-License-Identifier: GPL-3.0-or-later */
/* QEMU m68k Verification Suite for PanoFast 68020 _BlockMove Assembly */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void _pf_bm_entry(void);

volatile const void *g_src;
volatile void *g_dst;
volatile int32_t g_len;
volatile uint32_t g_out_d0;
volatile uint32_t g_bad;

static int32_t call_bm_check_regs(const void *src, void *dst, int32_t len, uint32_t *reg_err)
{
    g_src = src;
    g_dst = dst;
    g_len = len;
    g_out_d0 = 0xDEADBEEFu;
    g_bad = 0u;
    __asm__ volatile (
        "movem.l %%d2-%%d7/%%a2-%%a5, -(%%sp)\n\t"
        "move.l  #0x11111111, %%d1\n\t"
        "move.l  #0x22222222, %%d2\n\t"
        "move.l  #0x33333333, %%d3\n\t"
        "move.l  #0x44444444, %%d4\n\t"
        "move.l  #0x55555555, %%d5\n\t"
        "move.l  #0x66666666, %%d6\n\t"
        "move.l  #0x77777777, %%d7\n\t"
        "movea.l g_src, %%a0\n\t"
        "movea.l g_dst, %%a1\n\t"
        "move.l  g_len, %%d0\n\t"
        "jsr     _pf_bm_entry\n\t"
        "move.l  %%d0, g_out_d0\n\t"
        "moveq   #0, %%d0\n\t"
        "cmpa.l  g_src, %%a0\n\t"
        "beq.s   1f\n\t"
        "ori.l   #1, %%d0\n\t"
        "1: cmpa.l g_dst, %%a1\n\t"
        "beq.s   2f\n\t"
        "ori.l   #2, %%d0\n\t"
        "2: cmpi.l #0x11111111, %%d1\n\t"
        "beq.s   3f\n\t"
        "ori.l   #4, %%d0\n\t"
        "3: cmpi.l #0x22222222, %%d2\n\t"
        "beq.s   4f\n\t"
        "ori.l   #8, %%d0\n\t"
        "4: cmpi.l #0x33333333, %%d3\n\t"
        "beq.s   5f\n\t"
        "ori.l   #16, %%d0\n\t"
        "5: cmpi.l #0x77777777, %%d7\n\t"
        "beq.s   6f\n\t"
        "ori.l   #32, %%d0\n\t"
        "6: move.l %%d0, g_bad\n\t"
        "movem.l (%%sp)+, %%d2-%%d7/%%a2-%%a5\n\t"
        :
        :
        : "d0", "d1", "a0", "a1", "cc", "memory"
    );
    *reg_err = g_bad;
    return (int32_t)g_out_d0;
}

static uint8_t buf_a[131072 + 64];
static uint8_t buf_b[131072 + 64];
static uint8_t ref_a[131072 + 64];
static uint8_t ref_b[131072 + 64];

static void ref_memmove(uint8_t *dst, const uint8_t *src, size_t n)
{
    if (dst < src) {
        for (size_t i = 0; i < n; i++)
            dst[i] = src[i];
    } else if (dst > src) {
        for (size_t i = n; i > 0; i--)
            dst[i - 1] = src[i - 1];
    }
}

static void fill_pattern(uint8_t *p, size_t n, uint32_t seed)
{
    uint32_t x = seed;
    for (size_t i = 0; i < n; i++) {
        x = x * 1103515245u + 12345u;
        p[i] = (uint8_t)(x >> 16);
    }
}

int main(void)
{
    uint32_t reg_err = 0u;
    int32_t rc;

    /* 1. Zero and negative lengths must do nothing and return 0 */
    fill_pattern(buf_a, 256, 1u);
    fill_pattern(buf_b, 256, 2u);
    memcpy(ref_b, buf_b, 256);
    for (int32_t n = -16; n <= 0; n += 4) {
        rc = call_bm_check_regs(buf_a, buf_b, n, &reg_err);
        if (rc != 0 || reg_err != 0 || memcmp(buf_b, ref_b, 256) != 0) {
            fprintf(stderr, "FAIL: non-positive len=%d rc=%d reg_err=%u\n", n, rc, reg_err);
            return 1;
        }
    }

    /* 2. Disjoint copies across all src/dst alignments (0..3) and sizes */
    const size_t sizes[] = {
        1, 2, 3, 4, 5, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 65,
        127, 128, 511, 512, 578, 4608, 32768, 65536, 70001
    };
    for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        size_t n = sizes[si];
        for (int sa = 0; sa < 4; sa++) {
            for (int da = 0; da < 4; da++) {
                fill_pattern(buf_a, n + 32u, (uint32_t)(100 + si * 17 + sa * 4 + da));
                fill_pattern(buf_b, n + 32u, (uint32_t)(900 + si * 13 + sa * 4 + da));
                memcpy(ref_b, buf_b, n + 32u);
                ref_memmove(ref_b + 16 + da, buf_a + 16 + sa, n);

                rc = call_bm_check_regs(buf_a + 16 + sa, buf_b + 16 + da, (int32_t)n, &reg_err);
                if (rc != 0 || reg_err != 0 || memcmp(buf_b, ref_b, n + 32u) != 0) {
                    fprintf(stderr, "FAIL: disjoint n=%zu sa=%d da=%d rc=%d reg_err=%u\n",
                            n, sa, da, rc, reg_err);
                    return 1;
                }
            }
        }
    }

    /* 3. Overlapping moves (src == dst, forward overlap, backward overlap deltas 1..128) */
    const int32_t deltas[] = { -64, -33, -32, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 15, 16, 31, 32, 33, 64, 127 };
    const size_t ov_sizes[] = { 1, 2, 3, 4, 7, 15, 31, 32, 33, 64, 100, 512, 4608 };
    for (size_t si = 0; si < sizeof(ov_sizes) / sizeof(ov_sizes[0]); si++) {
        size_t n = ov_sizes[si];
        for (size_t di = 0; di < sizeof(deltas) / sizeof(deltas[0]); di++) {
            int32_t d = deltas[di];
            size_t total = n + 512u;
            fill_pattern(buf_a, total, (uint32_t)(5000 + si * 31 + di));
            memcpy(ref_a, buf_a, total);

            uint8_t *src = buf_a + 128;
            uint8_t *dst = buf_a + 128 + d;
            ref_memmove(ref_a + 128 + d, ref_a + 128, n);

            rc = call_bm_check_regs(src, dst, (int32_t)n, &reg_err);
            if (rc != 0 || reg_err != 0 || memcmp(buf_a, ref_a, total) != 0) {
                fprintf(stderr, "FAIL: overlap n=%zu delta=%d rc=%d reg_err=%u\n",
                        n, d, rc, reg_err);
                return 1;
            }
        }
    }

    printf("PASS: test_panofast_m68k (_BlockMove: all alignments, sizes up to 70KB, fwd/bwd overlaps, regs OK)\n");
    return 0;
}
