/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 68020 QEMU test suite verifying PanoMath assembly fast-paths against C SANE engine */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../fw/cdev_panomath/panomath_state.h"

extern uint32_t _pmth_header[4];
extern void _pm_fp68k_entry(void);
extern void _pm_elems68k_entry(void);
extern panomath_resident_t *pm_state_ptr;

void fpu_host_math_mul64(uint64_t a, uint64_t b, uint64_t *hi_out, uint64_t *lo_out)
{
    uint64_t a0 = (uint32_t)a, a1 = a >> 32;
    uint64_t b0 = (uint32_t)b, b1 = b >> 32;
    uint64_t p00 = a0 * b0;
    uint64_t p01 = a0 * b1;
    uint64_t p10 = a1 * b0;
    uint64_t p11 = a1 * b1;
    uint64_t mid = (p00 >> 32) + (uint32_t)p01 + (uint32_t)p10;
    *lo_out = (p00 & 0xFFFFFFFFULL) | (mid << 32);
    *hi_out = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}

void fpu_host_math_div64(uint64_t a, uint64_t b, uint64_t *q_out,
                         uint8_t *guard_out, uint8_t *sticky_out, uint8_t *shift_out)
{
    *shift_out = (a < b) ? 1u : 0u;
    uint64_t r_hi = *shift_out ? (a >> 63) : 0ULL;
    uint64_t r_lo = *shift_out ? (a << 1) : a;
    uint64_t q = 0ULL;
    for (int i = 63; i >= 0; i--) {
        if (r_hi != 0ULL || r_lo >= b) {
            uint64_t borrow = (r_lo < b) ? 1ULL : 0ULL;
            r_lo -= b;
            r_hi -= borrow;
            q |= (1ULL << i);
        }
        r_hi = (r_hi << 1) | (r_lo >> 63);
        r_lo <<= 1;
    }
    uint8_t guard = (r_hi != 0ULL || r_lo >= b) ? 1u : 0u;
    if (guard) {
        uint64_t borrow = (r_lo < b) ? 1ULL : 0ULL;
        r_lo -= b;
        r_hi -= borrow;
    }
    *q_out = q;
    *guard_out = guard;
    *sticky_out = (r_hi != 0ULL || r_lo != 0ULL) ? 1u : 0u;
}

void fpu_host_math_sqrt64(uint64_t x_hi, uint64_t *q_out,
                          uint8_t *guard_out, uint8_t *sticky_out)
{
    uint64_t r_hi = 0ULL, r_lo = 0ULL;
    uint64_t rem_hi = 0ULL, rem_lo = 0ULL;
    uint64_t in_hi = x_hi;
    uint64_t q = 0ULL;
    for (int i = 0; i < 65; i++) {
        rem_hi = (rem_hi << 2) | (rem_lo >> 62);
        rem_lo = (rem_lo << 2) | (in_hi >> 62);
        in_hi <<= 2;
        uint64_t t_hi = (r_hi << 2) | (r_lo >> 62);
        uint64_t t_lo = (r_lo << 2) | 1ULL;
        r_hi = (r_hi << 1) | (r_lo >> 63);
        r_lo <<= 1;
        int ge = (rem_hi > t_hi) || (rem_hi == t_hi && rem_lo >= t_lo);
        if (i < 64) {
            q <<= 1;
            if (ge) {
                uint64_t bw = (rem_lo < t_lo) ? 1ULL : 0ULL;
                rem_lo -= t_lo;
                rem_hi -= (t_hi + bw);
                r_lo |= 1ULL;
                q |= 1ULL;
            }
        } else {
            *guard_out = ge ? 1u : 0u;
            if (ge) {
                uint64_t bw = (rem_lo < t_lo) ? 1ULL : 0ULL;
                rem_lo -= t_lo;
                rem_hi -= (t_hi + bw);
            }
            *q_out = q;
            *sticky_out = (rem_hi != 0ULL || rem_lo != 0ULL) ? 1u : 0u;
        }
    }
}

static uint32_t g_qemu_hw_mul_calls = 0u;
static uint32_t g_qemu_hw_div_calls = 0u;
static uint32_t g_qemu_hw_sqrt_calls = 0u;
static uint32_t g_pm_host_ptr_calls = 0u;
static uint32_t g_sync_to_rom_calls = 0u;
static uint32_t g_sync_from_rom_calls = 0u;

void pm_qemu_hw_mul64(uint32_t *regs)
{
    uint64_t a = ((uint64_t)regs[0] << 32) | regs[1];
    uint64_t b = ((uint64_t)regs[2] << 32) | regs[3];
    uint64_t hi = 0ULL, lo = 0ULL;
    fpu_host_math_mul64(a, b, &hi, &lo);
    regs[0] = (uint32_t)(hi >> 32);
    regs[1] = (uint32_t)hi;
    regs[2] = (uint32_t)(lo >> 32);
    regs[3] = ((regs[2] & 0x3FFFFFFFu) == 0u) ? (uint32_t)lo : 0u;
    g_qemu_hw_mul_calls++;
}

void pm_qemu_hw_div64(uint32_t *regs)
{
    uint64_t a = ((uint64_t)regs[0] << 32) | regs[1];
    uint64_t b = ((uint64_t)regs[2] << 32) | regs[3];
    uint64_t q = 0ULL;
    uint8_t guard = 0u, sticky = 0u, shift = 0u;
    fpu_host_math_div64(a, b, &q, &guard, &sticky, &shift);
    regs[0] = (uint32_t)(q >> 32);
    regs[1] = (uint32_t)q;
    regs[4] = ((uint32_t)guard << 1) | ((uint32_t)sticky << 2) | ((uint32_t)shift << 3);
    g_qemu_hw_div_calls++;
}

void pm_qemu_hw_sqrt64(uint32_t *regs)
{
    uint64_t x_hi = ((uint64_t)regs[0] << 32) | regs[1];
    uint64_t q = 0ULL;
    uint8_t guard = 0u, sticky = 0u;
    fpu_host_math_sqrt64(x_hi, &q, &guard, &sticky);
    regs[0] = (uint32_t)(q >> 32);
    regs[1] = (uint32_t)q;
    regs[2] = ((uint32_t)guard << 1) | ((uint32_t)sticky << 2);
    g_qemu_hw_sqrt_calls++;
}

static uint8_t g_lowmem_dummy[0x1000];

void *pm_host_ptr(uint32_t addr)
{
    g_pm_host_ptr_calls++;
    if (addr < sizeof(g_lowmem_dummy))
        return &g_lowmem_dummy[addr];
    return (void *)(uintptr_t)addr;
}

void pm_sync_env_to_rom(panomath_resident_t *st)
{
    (void)st;
    g_sync_to_rom_calls++;
}

uint16_t pm_sync_env_from_rom(panomath_resident_t *st)
{
    g_sync_from_rom_calls++;
    return st->sane_env;
}

volatile uint32_t g_orig_stub_calls = 0u;
volatile uint16_t g_orig_last_op = 0u;
volatile uint32_t g_orig_expected_pop = 10u;
volatile uint32_t g_orig_tmp_d0 = 0u;
volatile uint32_t g_orig_tmp_a0 = 0u;
volatile uint32_t g_tramp_saved_sp = 0u;
volatile uint32_t g_tramp_tmp_a0 = 0u;
volatile uint16_t g_tramp_ccr = 0u;
volatile uint32_t g_tramp_regs_after[15];

extern void qemu_orig_fp_stub(void);
extern uint32_t call_fp68k_tramp(uint32_t op, void *arg0, void *arg1, uint32_t nargs);

__asm__(
"    .text\n"
"    .global qemu_orig_fp_stub\n"
"qemu_orig_fp_stub:\n"
"    addq.l  #1, g_orig_stub_calls\n"
"    move.w  4(%sp), g_orig_last_op\n"
"    move.l  %d0, g_orig_tmp_d0\n"
"    move.l  %a0, g_orig_tmp_a0\n"
"    move.l  g_orig_expected_pop, %d0\n"
"    movea.l (%sp), %a0\n"
"    move.l  %a0, (%sp, %d0.l)\n"
"    adda.l  %d0, %sp\n"
"    move.l  g_orig_tmp_d0, %d0\n"
"    movea.l g_orig_tmp_a0, %a0\n"
"    rts\n"
"\n"
"    .global call_fp68k_tramp\n"
"call_fp68k_tramp:\n"
"    movem.l %d2-%d7/%a2-%a6, -(%sp)\n"     /* 44 B */
"    move.w  50(%sp), %d1\n"                /* opword */
"    movea.l 52(%sp), %a1\n"                /* arg0 */
"    movea.l 56(%sp), %a2\n"                /* arg1 */
"    move.l  60(%sp), %d2\n"                /* nargs */
"    move.l  %sp, g_tramp_saved_sp\n"
"    cmpi.l  #2, %d2\n"
"    blo.s   1f\n"
"    move.l  %a2, -(%sp)\n"
"1:\n"
"    cmpi.l  #1, %d2\n"
"    blo.s   2f\n"
"    move.l  %a1, -(%sp)\n"
"2:\n"
"    move.w  %d1, -(%sp)\n"
"    move.l  #0x11110000, %d0\n"
"    move.l  #0x11110001, %d1\n"
"    move.l  #0x11110002, %d2\n"
"    move.l  #0x11110003, %d3\n"
"    move.l  #0x11110004, %d4\n"
"    move.l  #0x11110005, %d5\n"
"    move.l  #0x11110006, %d6\n"
"    move.l  #0x11110007, %d7\n"
"    movea.l #0x11110008, %a0\n"
"    movea.l #0x11110009, %a1\n"
"    movea.l #0x1111000A, %a2\n"
"    movea.l #0x1111000B, %a3\n"
"    movea.l #0x1111000C, %a4\n"
"    movea.l #0x1111000D, %a5\n"
"    movea.l #0x1111000E, %a6\n"
"    jsr     _pm_fp68k_entry\n"
"    move.w  %ccr, g_tramp_ccr\n"
"    move.l  %a0, g_tramp_tmp_a0\n"
"    movea.l #g_tramp_regs_after, %a0\n"
"    movem.l %d0-%d7, (%a0)\n"
"    move.l  g_tramp_tmp_a0, 32(%a0)\n"
"    move.l  %a1, 36(%a0)\n"
"    move.l  %a2, 40(%a0)\n"
"    move.l  %a3, 44(%a0)\n"
"    move.l  %a4, 48(%a0)\n"
"    move.l  %a5, 52(%a0)\n"
"    move.l  %a6, 56(%a0)\n"
"    moveq   #0, %d0\n"
"    cmpa.l  g_tramp_saved_sp, %sp\n"
"    beq.s   3f\n"
"    bset    #15, %d0\n"
"    movea.l g_tramp_saved_sp, %sp\n"
"3:\n"
"    movem.l (%sp)+, %d2-%d7/%a2-%a6\n"
"    rts\n"
);

/* Format codes */
#define FFEXT  0u
#define FFDBL  1u
#define FFSGL  2u
#define FFINT  4u
#define FFLNG  5u
#define FFCOMP 6u

/* Opcodes */
#define OP_FOADD    0x0000u
#define OP_FOSETENV 0x0001u
#define OP_FOSUB    0x0002u
#define OP_FOGETENV 0x0003u
#define OP_FOMUL    0x0004u
#define OP_FODIV    0x0006u
#define OP_FOCMP    0x0008u
#define OP_FOCPX    0x000Au
#define OP_FOREM    0x000Cu
#define OP_FONEG    0x000Du
#define OP_FOZ2X    0x000Eu
#define OP_FOABS    0x000Fu
#define OP_FOX2Z    0x0010u
#define OP_FOSQRT   0x0012u
#define OP_FOCLASS  0x001Cu

typedef struct { uint8_t b[10]; } ext80_t;

static ext80_t mk_ext(uint16_t w0, uint32_t hi, uint32_t lo)
{
    ext80_t r;
    r.b[0] = (uint8_t)(w0 >> 8); r.b[1] = (uint8_t)w0;
    r.b[2] = (uint8_t)(hi >> 24); r.b[3] = (uint8_t)(hi >> 16);
    r.b[4] = (uint8_t)(hi >> 8);  r.b[5] = (uint8_t)hi;
    r.b[6] = (uint8_t)(lo >> 24); r.b[7] = (uint8_t)(lo >> 16);
    r.b[8] = (uint8_t)(lo >> 8);  r.b[9] = (uint8_t)lo;
    return r;
}

static uint32_t g_rng = 0xCAFEBABEu;
static uint32_t next_rand(void)
{
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

static panomath_resident_t g_st_asm;
static panomath_resident_t g_st_ref;

static void init_state(panomath_resident_t *st, uint16_t sane_env, uint8_t hw_en)
{
    memset(st, 0, sizeof(*st));
    st->magic = PMTH_MAGIC;
    st->version = PMTH_VERSION;
    st->orig_fp68k = (uint32_t)(uintptr_t)&qemu_orig_fp_stub;
    st->enabled = 1u;
    st->sane_env = sane_env;
    st->hw_present = 1u;
    st->hw_enabled = hw_en;
}

static void check_sentinels_ex(uint32_t err, uint8_t allow_d0w, uint16_t exp_d0w)
{
    if (err != 0u) {
        printf("SP MISMATCH err=0x%08lX\n", (unsigned long)err);
        assert(0);
    }
    for (uint32_t i = 0u; i < 15u; i++) {
        uint32_t exp = (i == 0u && allow_d0w) ? (0x11110000u | (uint32_t)exp_d0w)
                                              : (0x11110000u + i);
        if (g_tramp_regs_after[i] != exp) {
            printf("REG[%lu] MISMATCH got=0x%08lX exp=0x%08lX orig_calls=%lu last_op=0x%04X host_calls=%lu\n",
                   (unsigned long)i, (unsigned long)g_tramp_regs_after[i],
                   (unsigned long)exp,
                   (unsigned long)g_orig_stub_calls, g_orig_last_op,
                   (unsigned long)g_pm_host_ptr_calls);
            for (uint32_t j = 0u; j < 15u; j++)
                printf("  r[%lu]=0x%08lX\n", (unsigned long)j, (unsigned long)g_tramp_regs_after[j]);
            assert(0);
        }
    }
}

static void check_sentinels(uint32_t err)
{
    check_sentinels_ex(err, 0u, 0u);
}

static void run_ref_c(panomath_resident_t *st, uint16_t op, void *arg0, void *arg1,
                      uint16_t *ccr_out, uint16_t *d0w_out)
{
    pm_trap_frame_t tf;
    memset(&tf, 0, sizeof(tf));
    tf.opword = op;
    tf.args[0] = (uint32_t)(uintptr_t)arg0;
    tf.args[1] = (uint32_t)(uintptr_t)arg1;
    pm_handle_fp68k(st, &tf);
    assert(tf.do_fallback == 0u);
    if (ccr_out)
        *ccr_out = tf.new_ccr;
    if (d0w_out)
        *d0w_out = tf.new_d0w;
}

static void check_2arg_oracle(uint16_t op, const void *dst_init, uint32_t dst_len,
                              const void *src_val, uint32_t src_len,
                              uint8_t expect_fast, uint16_t env_init)
{
    fflush(stdout);
    uint8_t dst_asm[16], dst_ref[16], src_buf[16];
    memset(dst_asm, 0xAA, sizeof(dst_asm));
    memset(dst_ref, 0xAA, sizeof(dst_ref));
    memset(src_buf, 0x55, sizeof(src_buf));
    memcpy(dst_asm, dst_init, dst_len);
    memcpy(dst_ref, dst_init, dst_len);
    memcpy(src_buf, src_val, src_len);

    init_state(&g_st_asm, env_init, 1u);
    init_state(&g_st_ref, env_init, 1u);
    pm_state_ptr = &g_st_asm;

    uint32_t host_before = g_pm_host_ptr_calls;
    uint32_t stub_before = g_orig_stub_calls;
    g_orig_expected_pop = 10u;

    uint32_t err = call_fp68k_tramp(op, dst_asm, src_buf, 2u);
    uint32_t host_after_asm = g_pm_host_ptr_calls;
    uint16_t ref_ccr = 0u, ref_d0w = 0u;
    run_ref_c(&g_st_ref, op, dst_ref, src_buf, &ref_ccr, &ref_d0w);

    uint8_t is_rem = ((op & 0x1Fu) == OP_FOREM) ? 1u : 0u;
    check_sentinels_ex(err, is_rem, ref_d0w);
    assert(g_orig_stub_calls == stub_before);
    assert(g_st_asm.fp68k_cnt == 1u);

    if (expect_fast && host_after_asm != host_before) {
        const uint8_t *da = (const uint8_t *)dst_init;
        const uint8_t *sa = (const uint8_t *)src_val;
        printf("UNEXPECTED FALLBACK op=0x%04X env=0x%04X dst=%02X%02X:%02X%02X%02X%02X src=%02X%02X:%02X%02X%02X%02X\n",
               op, env_init, da[0], da[1], da[2], da[3], da[4], da[5],
               sa[0], sa[1], sa[2], sa[3], sa[4], sa[5]);
        assert(0);
    }
    if (expect_fast) {
        assert(g_st_asm.fallback_cnt == 0u);
    }

    if (memcmp(dst_asm, dst_ref, dst_len) != 0 ||
        g_st_asm.sane_env != g_st_ref.sane_env) {
        const uint8_t *da = (const uint8_t *)dst_init;
        const uint8_t *sa = (const uint8_t *)src_val;
        printf("MISMATCH op=0x%04X env=0x%04X->asm=0x%04X ref=0x%04X dst=%02X%02X:%02X%02X%02X%02X%02X%02X%02X%02X src=%02X%02X:%02X%02X%02X%02X%02X%02X%02X%02X\n",
               op, env_init, g_st_asm.sane_env, g_st_ref.sane_env,
               da[0],da[1],da[2],da[3],da[4],da[5],da[6],da[7],da[8],da[9],
               sa[0],sa[1],sa[2],sa[3],sa[4],sa[5],sa[6],sa[7],sa[8],sa[9]);
        printf("  asm_out=%02X%02X:%02X%02X%02X%02X%02X%02X%02X%02X ref_out=%02X%02X:%02X%02X%02X%02X%02X%02X%02X%02X\n",
               dst_asm[0],dst_asm[1],dst_asm[2],dst_asm[3],dst_asm[4],dst_asm[5],dst_asm[6],dst_asm[7],dst_asm[8],dst_asm[9],
               dst_ref[0],dst_ref[1],dst_ref[2],dst_ref[3],dst_ref[4],dst_ref[5],dst_ref[6],dst_ref[7],dst_ref[8],dst_ref[9]);
        assert(0);
    }
    if ((op & 0x1Eu) == OP_FOCMP || (op & 0x1Eu) == OP_FOCPX) {
        if ((g_tramp_ccr & 0x1Fu) != (ref_ccr & 0x1Fu)) {
            printf("CCR MISMATCH op=0x%04X asm=0x%04X ref=0x%04X\n",
                   op, g_tramp_ccr, ref_ccr);
            assert(0);
        }
    }
}

static void check_1arg_oracle(uint16_t op, const void *dst_init, uint32_t dst_len,
                              uint8_t expect_fast, uint16_t env_init)
{
    uint8_t dst_asm[16], dst_ref[16];
    memset(dst_asm, 0xAA, sizeof(dst_asm));
    memset(dst_ref, 0xAA, sizeof(dst_ref));
    memcpy(dst_asm, dst_init, dst_len);
    memcpy(dst_ref, dst_init, dst_len);

    init_state(&g_st_asm, env_init, 1u);
    init_state(&g_st_ref, env_init, 1u);
    pm_state_ptr = &g_st_asm;

    uint32_t host_before = g_pm_host_ptr_calls;
    uint32_t stub_before = g_orig_stub_calls;
    g_orig_expected_pop = 6u;

    uint32_t err = call_fp68k_tramp(op, dst_asm, 0, 1u);
    check_sentinels(err);
    assert(g_orig_stub_calls == stub_before);
    assert(g_st_asm.fp68k_cnt == 1u);
    if (expect_fast)
        assert(g_pm_host_ptr_calls == host_before);

    run_ref_c(&g_st_ref, op, dst_ref, 0, 0, 0);
    assert(memcmp(dst_asm, dst_ref, dst_len) == 0);
    assert(g_st_asm.sane_env == g_st_ref.sane_env);
}

static ext80_t rand_finite_ext(int force_near_exp, int32_t base_exp, uint32_t max_diff)
{
    uint16_t sign = (uint16_t)((next_rand() & 1u) << 15);
    uint16_t exp;
    if (force_near_exp) {
        int32_t e = base_exp + (int32_t)(next_rand() % (2u * max_diff + 1u)) - (int32_t)max_diff;
        if (e < 1) e = 1;
        if (e > 0x7FFE) e = 0x7FFE;
        exp = (uint16_t)e;
    } else {
        uint32_t r = next_rand() % 10u;
        if (r == 0u) return mk_ext(sign, 0u, 0u);
        exp = (uint16_t)(0x3FF0u + (next_rand() % 32u));
    }
    uint32_t hi = next_rand() | 0x80000000u;
    uint32_t lo = next_rand();
    /* Also sprinkle all-1s / trailing-zeros / tie patterns */
    if ((next_rand() & 7u) == 0u) {
        hi = 0x80000000u | (next_rand() & 0xFFu);
        lo = (next_rand() & 3u) << 30;
    }
    return mk_ext(sign | exp, hi, lo);
}

static uint64_t rand_finite_dbl(void)
{
    uint32_t r = next_rand();
    if ((r & 15u) == 0u)
        return (uint64_t)(r & 1u) << 63;
    uint64_t s = (uint64_t)(r & 1u) << 63;
    uint64_t e = (uint64_t)(1010u + (next_rand() % 30u)) << 52;
    uint64_t f = (((uint64_t)next_rand() << 20) ^ next_rand()) & 0x000FFFFFFFFFFFFFULL;
    return s | e | f;
}

static uint32_t rand_finite_sgl(void)
{
    uint32_t r = next_rand();
    if ((r & 15u) == 0u)
        return (r & 1u) << 31;
    uint32_t s = (r & 1u) << 31;
    uint32_t e = (115u + (next_rand() % 28u)) << 23;
    uint32_t f = next_rand() & 0x007FFFFFu;
    return s | e | f;
}

static void test_header_and_fallbacks(void)
{
    assert(_pmth_header[0] == PMTH_MAGIC);
    assert((uintptr_t)&_pmth_header + _pmth_header[1] == (uintptr_t)&_pm_elems68k_entry);
    assert((uintptr_t)&_pmth_header + _pmth_header[3] == (uintptr_t)&_pm_fp68k_entry);
    assert(_pmth_header[3] == 16u);

    ext80_t a = mk_ext(0x3FFFu, 0x80000000u, 0u);
    ext80_t b = mk_ext(0x4000u, 0x80000000u, 0u);
    ext80_t inf = mk_ext(0x7FFFu, 0x80000000u, 0u);
    ext80_t nanv = mk_ext(0x7FFFu, 0x40000001u, 0u);
    ext80_t subn = mk_ext(0x0000u, 0x00000001u, 0u);
    ext80_t unnorm = mk_ext(0x3FFFu, 0x40000000u, 0u);

    /* enabled=0 passthrough */
    init_state(&g_st_asm, 0u, 1u);
    g_st_asm.enabled = 0u;
    pm_state_ptr = &g_st_asm;
    g_orig_stub_calls = 0u;
    g_orig_expected_pop = 10u;
    check_sentinels(call_fp68k_tramp(OP_FOADD, &a, &b, 2u));
    assert(g_orig_stub_calls == 1u);

    /* non-default sane_env triggers C path (slow) for FOADD/FOMUL/FODIV/FOX2Z/FOSQRT */
    check_2arg_oracle(OP_FOADD, &a, 10u, &b, 10u, 0u, 0x2000u); /* RND=RP */
    check_2arg_oracle(OP_FOADD, &a, 10u, &b, 10u, 0u, 0x0020u); /* PREC=DBL */
    check_2arg_oracle(OP_FOADD, &a, 10u, &b, 10u, 0u, 0x0010u); /* HALT=INEX */

    /* Special values (Inf, NaN, subnormal, unnormal) -> C slow path cleanly */
    check_2arg_oracle(OP_FOADD, &a, 10u, &inf, 10u, 0u, 0u);
    check_2arg_oracle(OP_FOADD, &a, 10u, &nanv, 10u, 0u, 0u);
    check_2arg_oracle(OP_FOADD, &a, 10u, &subn, 10u, 0u, 0u);
    check_2arg_oracle(OP_FOADD, &unnorm, 10u, &b, 10u, 0u, 0u);

    /* FFCOMP, FOREM, FOCLASS, non-default hw_busy / hw_enabled=0 */
    uint64_t comp_val = 123456789ULL;
    check_2arg_oracle(OP_FOADD | (FFCOMP << 11), &a, 10u, &comp_val, 8u, 0u, 0u);
    check_2arg_oracle(OP_FOREM, &b, 10u, &a, 10u, 0u, 0u);
    int16_t cls_dst = 0;
    check_2arg_oracle(OP_FOCLASS, &cls_dst, 2u, &a, 10u, 0u, 0u);

    /* hw_busy and hw_enabled=0 fallback on FOMUL/FODIV/FOSQRT */
    uint32_t h_before = g_pm_host_ptr_calls;
    init_state(&g_st_asm, 0u, 1u);
    g_st_asm.hw_busy = 0x80u;
    pm_state_ptr = &g_st_asm;
    g_orig_expected_pop = 10u;
    check_sentinels(call_fp68k_tramp(OP_FOMUL, &a, &b, 2u));
    assert(g_pm_host_ptr_calls > h_before);

    h_before = g_pm_host_ptr_calls;
    init_state(&g_st_asm, 0u, 0u);
    pm_state_ptr = &g_st_asm;
    g_orig_expected_pop = 6u;
    a = mk_ext(0x4000u, 0x80000000u, 0u);
    check_sentinels(call_fp68k_tramp(OP_FOSQRT, &a, 0, 1u));
    assert(g_pm_host_ptr_calls > h_before);

    /* Negative sqrt -> C path sets INVAL + NaN */
    ext80_t neg_one = mk_ext(0xBFFFu, 0x80000000u, 0u);
    check_1arg_oracle(OP_FOSQRT, &neg_one, 10u, 0u, 0u);

    /* Div by zero -> C path sets DZ + Inf */
    ext80_t pz = mk_ext(0x0000u, 0u, 0u);
    a = mk_ext(0x3FFFu, 0x80000000u, 0u);
    check_2arg_oracle(OP_FODIV, &a, 10u, &pz, 10u, 0u, 0u);

    /* FOX2Z to FFINT / FFLNG -> C path */
    int32_t i32 = 0;
    check_2arg_oracle(OP_FOX2Z | (FFLNG << 11), &i32, 4u, &b, 10u, 0u, 0u);
}

static void test_directed_corners(void)
{
    ext80_t pz = mk_ext(0x0000u, 0u, 0u);
    ext80_t nz = mk_ext(0x8000u, 0u, 0u);
    ext80_t one = mk_ext(0x3FFFu, 0x80000000u, 0u);
    ext80_t mone = mk_ext(0xBFFFu, 0x80000000u, 0u);

    /* Zeros & exact cancellation */
    check_2arg_oracle(OP_FOADD, &pz, 10u, &nz, 10u, 1u, 0u);
    check_2arg_oracle(OP_FOADD, &nz, 10u, &pz, 10u, 1u, 0u);
    check_2arg_oracle(OP_FOADD, &nz, 10u, &nz, 10u, 1u, 0u);
    check_2arg_oracle(OP_FOADD, &one, 10u, &mone, 10u, 1u, 0u);
    check_2arg_oracle(OP_FOSUB, &one, 10u, &one, 10u, 1u, 0u);
    check_2arg_oracle(OP_FOSUB, &nz, 10u, &nz, 10u, 1u, 0u);
    check_2arg_oracle(OP_FOMUL, &one, 10u, &nz, 10u, 1u, 0u);
    check_2arg_oracle(OP_FOMUL, &nz, 10u, &mone, 10u, 1u, 0u);
    check_2arg_oracle(OP_FODIV, &nz, 10u, &mone, 10u, 1u, 0u);
    check_1arg_oracle(OP_FOSQRT, &pz, 10u, 1u, 0u);
    check_1arg_oracle(OP_FOSQRT, &nz, 10u, 1u, 0u);

    /* FOADD/FOSUB diff sweeps: 0,1,2,3,31,32,33,62,63,64,65,66,100 */
    static const uint16_t diffs[] = {0, 1, 2, 3, 31, 32, 33, 62, 63, 64, 65, 66, 100};
    for (unsigned i = 0; i < sizeof(diffs) / sizeof(diffs[0]); i++) {
        uint16_t e = (uint16_t)(0x4040u - diffs[i]);
        ext80_t a1 = mk_ext(0x4040u, 0x80000000u, 0u);
        ext80_t a2 = mk_ext(0x4040u, 0xFFFFFFFFu, 0xFFFFFFFFu);
        ext80_t b1 = mk_ext(e, 0x80000000u, 1u);
        ext80_t b2 = mk_ext(e, 0xFFFFFFFFu, 0xFFFFFFFFu);
        ext80_t b3 = mk_ext(0x8000u | e, 0xFFFFFFFFu, 0xFFFFFFFFu);
        ext80_t b4 = mk_ext(0x8000u | e, 0x80000000u, 0x00000001u);

        check_2arg_oracle(OP_FOADD, &a1, 10u, &b1, 10u, 1u, 0u);
        check_2arg_oracle(OP_FOADD, &a2, 10u, &b2, 10u, 1u, 0u);
        check_2arg_oracle(OP_FOADD, &a1, 10u, &b3, 10u, 1u, 0u);
        check_2arg_oracle(OP_FOADD, &a1, 10u, &b4, 10u, 1u, 0u);
        check_2arg_oracle(OP_FOSUB, &b2, 10u, &a2, 10u, 1u, 0u);
    }

    /* Cancellation yielding res == 0 with non-zero borrow comp (1.0 - (1.0 - 2^-64)) */
    ext80_t near1 = mk_ext(0xBFFEu, 0xFFFFFFFFu, 0xFFFFFFFFu);
    check_2arg_oracle(OP_FOADD, &one, 10u, &near1, 10u, 1u, 0u);

    /* Deep cancellation (lz = 1..63) */
    ext80_t c1 = mk_ext(0x4000u, 0x80000000u, 0x00000002u);
    ext80_t c2 = mk_ext(0xC000u, 0x80000000u, 0x00000000u);
    check_2arg_oracle(OP_FOADD, &c1, 10u, &c2, 10u, 1u, 0u);

    /* Overflow boundary fallback (no stale INEX) */
    ext80_t huge = mk_ext(0x7FFEu, 0xFFFFFFFFu, 0xFFFFFFFFu);
    ext80_t huge2 = mk_ext(0x7FFEu, 0x80000000u, 0u);
    check_2arg_oracle(OP_FOADD, &huge, 10u, &huge2, 10u, 0u, 0u);
    check_2arg_oracle(OP_FOMUL, &huge, 10u, &huge2, 10u, 0u, 0u);

    /* FOX2Z FFDBL/FFSGL boundary rounding & overflow fallback */
    ext80_t dbl_max_m = mk_ext(0x43FEu, 0xFFFFFFFFu, 0xFFFFF800u);
    ext80_t dbl_ovf_r = mk_ext(0x43FEu, 0xFFFFFFFFu, 0xFFFFFC00u);
    uint64_t dbl_out = 0ULL;
    check_2arg_oracle(OP_FOX2Z | (FFDBL << 11), &dbl_out, 8u, &dbl_max_m, 10u, 1u, 0u);
    check_2arg_oracle(OP_FOX2Z | (FFDBL << 11), &dbl_out, 8u, &dbl_ovf_r, 10u, 0u, 0u);

    ext80_t sgl_ovf_r = mk_ext(0x407Eu, 0xFFFFFF80u, 0u);
    uint32_t sgl_out = 0u;
    check_2arg_oracle(OP_FOX2Z | (FFSGL << 11), &sgl_out, 4u, &sgl_ovf_r, 10u, 0u, 0u);

    /* FFINT/FFLNG min/max/0 */
    static const int16_t ints[] = {0, 1, -1, 32767, -32768};
    for (unsigned i = 0; i < sizeof(ints) / sizeof(ints[0]); i++) {
        ext80_t dst = pz;
        check_2arg_oracle(OP_FOZ2X | (FFINT << 11), &dst, 10u, &ints[i], 2u, 1u, 0u);
        check_2arg_oracle(OP_FOCMP | (FFINT << 11), &one, 10u, &ints[i], 2u, 1u, 0u);
    }
    static const int32_t lngs[] = {0, 1, -1, 2147483647, (-2147483647 - 1)};
    for (unsigned i = 0; i < sizeof(lngs) / sizeof(lngs[0]); i++) {
        ext80_t dst = pz;
        check_2arg_oracle(OP_FOZ2X | (FFLNG << 11), &dst, 10u, &lngs[i], 4u, 1u, 0u);
    }

    /* FOCMP / FOCPX across +0/-0, same/diff signs */
    check_2arg_oracle(OP_FOCMP, &pz, 10u, &nz, 10u, 1u, 0u);
    check_2arg_oracle(OP_FOCPX, &mone, 10u, &one, 10u, 1u, 0u);
    check_2arg_oracle(OP_FOCMP, &one, 10u, &mone, 10u, 1u, 0u);

    /* FOGETENV, FOSETENV, FONEG, FOABS fast paths */
    uint16_t got_env = 0u, set_env = 0x1000u;
    check_1arg_oracle(OP_FOSETENV, &set_env, 2u, 1u, 0u);
    check_1arg_oracle(OP_FOGETENV, &got_env, 2u, 1u, 0x1234u);
    check_1arg_oracle(OP_FONEG, &one, 10u, 1u, 0u);
    check_1arg_oracle(OP_FOABS, &mone, 10u, 1u, 0u);
}

static void test_random_vectors(void)
{
    uint32_t mul_before = g_qemu_hw_mul_calls;
    uint32_t div_before = g_qemu_hw_div_calls;
    uint32_t sqrt_before = g_qemu_hw_sqrt_calls;

    static const uint16_t ops2[] = {OP_FOADD, OP_FOSUB, OP_FOMUL, OP_FODIV, OP_FOCMP, OP_FOCPX};
    for (int i = 0; i < 2500; i++) {
        ext80_t a = rand_finite_ext(1, 0x4000, 68u);
        ext80_t b = rand_finite_ext(1, 0x4000, 68u);
        uint16_t op = ops2[i % 6];
        if (op == OP_FODIV && ((b.b[0] & 0x7Fu) == 0u && b.b[1] == 0u))
            b = mk_ext(0x3FFFu, 0x80000000u, 1u);
        check_2arg_oracle(op, &a, 10u, &b, 10u, 1u, 0u);

        if ((i & 1) == 0) {
            uint64_t dv = rand_finite_dbl();
            uint16_t dop = (uint16_t)(ops2[i % 6] | (FFDBL << 11));
            if (ops2[i % 6] == OP_FODIV && (dv & 0x7FFFFFFFFFFFFFFFULL) == 0ULL)
                dv = 0x3FF0000000000000ULL;
            check_2arg_oracle(dop, &a, 10u, &dv, 8u, 1u, 0u);

            ext80_t z_dst = mk_ext(0u, 0u, 0u);
            check_2arg_oracle(OP_FOZ2X | (FFDBL << 11), &z_dst, 10u, &dv, 8u, 1u, 0u);
            uint64_t d_out = 0ULL;
            ext80_t xa = mk_ext(a.b[0] & 0x80u ? (uint16_t)(0x8000u | (0x3FF0u + (i % 16)))
                                               : (uint16_t)(0x3FF0u + (i % 16)),
                                ((uint32_t)a.b[2] << 24) | ((uint32_t)a.b[3] << 16) | ((uint32_t)a.b[4] << 8) | a.b[5],
                                ((uint32_t)a.b[6] << 24) | ((uint32_t)a.b[7] << 16) | ((uint32_t)a.b[8] << 8) | a.b[9]);
            check_2arg_oracle(OP_FOX2Z | (FFDBL << 11), &d_out, 8u, &xa, 10u, 1u, 0u);
        } else {
            uint32_t sv = rand_finite_sgl();
            uint16_t sop = (uint16_t)(ops2[i % 6] | (FFSGL << 11));
            if (ops2[i % 6] == OP_FODIV && (sv & 0x7FFFFFFFu) == 0u)
                sv = 0x3F800000u;
            check_2arg_oracle(sop, &a, 10u, &sv, 4u, 1u, 0u);

            ext80_t z_dst = mk_ext(0u, 0u, 0u);
            check_2arg_oracle(OP_FOZ2X | (FFSGL << 11), &z_dst, 10u, &sv, 4u, 1u, 0u);
            uint32_t s_out = 0u;
            ext80_t xa = mk_ext(a.b[0] & 0x80u ? (uint16_t)(0x8000u | (0x3FF0u + (i % 16)))
                                               : (uint16_t)(0x3FF0u + (i % 16)),
                                ((uint32_t)a.b[2] << 24) | ((uint32_t)a.b[3] << 16) | ((uint32_t)a.b[4] << 8) | a.b[5],
                                ((uint32_t)a.b[6] << 24) | ((uint32_t)a.b[7] << 16) | ((uint32_t)a.b[8] << 8) | a.b[9]);
            check_2arg_oracle(OP_FOX2Z | (FFSGL << 11), &s_out, 4u, &xa, 10u, 1u, 0u);
        }

        /* FOSQRT on positive normal/zero */
        ext80_t sq = a;
        sq.b[0] &= 0x7Fu;
        check_1arg_oracle(OP_FOSQRT, &sq, 10u, 1u, 0u);
    }

    assert(g_qemu_hw_mul_calls > mul_before);
    assert(g_qemu_hw_div_calls > div_before);
    assert(g_qemu_hw_sqrt_calls > sqrt_before);
}

int main(void)
{
    test_header_and_fallbacks();
    test_directed_corners();
    test_random_vectors();
    printf("PASS: test_panomath_m68k (68020 asm fast-paths vs C oracle, mul=%lu div=%lu sqrt=%lu)\n",
           (unsigned long)g_qemu_hw_mul_calls,
           (unsigned long)g_qemu_hw_div_calls,
           (unsigned long)g_qemu_hw_sqrt_calls);
    return 0;
}
