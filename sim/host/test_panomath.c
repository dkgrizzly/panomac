/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host unit test suite for PanoMath SANE Engine (PACK 4 _FP68K & PACK 5 _Elems68K) */

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../fw/cdev_panomath/panomath_state.h"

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

#define MEM_SIZE (64u * 1024u)
static uint8_t g_mem[MEM_SIZE];
static uint32_t g_sync_to_rom_calls = 0u;
static uint32_t g_sync_from_rom_calls = 0u;

void *pm_host_ptr(uint32_t addr)
{
    assert(addr < MEM_SIZE);
    return &g_mem[addr];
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

static uint16_t rd16(uint32_t addr)
{
    return (uint16_t)(((uint16_t)g_mem[addr] << 8) | g_mem[addr + 1u]);
}

static uint32_t rd32(uint32_t addr)
{
    return ((uint32_t)g_mem[addr] << 24) | ((uint32_t)g_mem[addr + 1u] << 16) |
           ((uint32_t)g_mem[addr + 2u] << 8) | g_mem[addr + 3u];
}

static uint64_t rd64(uint32_t addr)
{
    return ((uint64_t)rd32(addr) << 32) | rd32(addr + 4u);
}

static void wr16(uint32_t addr, uint16_t v)
{
    g_mem[addr]      = (uint8_t)(v >> 8);
    g_mem[addr + 1u] = (uint8_t)v;
}

static void wr32(uint32_t addr, uint32_t v)
{
    g_mem[addr]      = (uint8_t)(v >> 24);
    g_mem[addr + 1u] = (uint8_t)(v >> 16);
    g_mem[addr + 2u] = (uint8_t)(v >> 8);
    g_mem[addr + 3u] = (uint8_t)v;
}

static void wr64(uint32_t addr, uint64_t v)
{
    wr32(addr, (uint32_t)(v >> 32));
    wr32(addr + 4u, (uint32_t)v);
}

static void wr_dbl(uint32_t addr, double d)
{
    uint64_t u;
    memcpy(&u, &d, 8);
    wr64(addr, u);
}

static double rd_dbl(uint32_t addr)
{
    uint64_t u = rd64(addr);
    double d;
    memcpy(&d, &u, 8);
    return d;
}

static void wr_sgl(uint32_t addr, float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    wr32(addr, u);
}

static float rd_sgl(uint32_t addr)
{
    uint32_t u = rd32(addr);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

/* Convert host long double (x86 80-bit) <-> big-endian SANE 10-byte extended */
static void wr_ext_d(uint32_t addr, double d)
{
    uint8_t le[16];
    long double ld = (long double)d;
    memcpy(le, &ld, sizeof(ld));
    /* x86 long double: bytes 0..7 = LE 64-bit mant, bytes 8..9 = LE sign+exp */
    g_mem[addr + 0u] = le[9];
    g_mem[addr + 1u] = le[8];
    for (int i = 0; i < 8; i++)
        g_mem[addr + 2u + (uint32_t)i] = le[7 - i];
}

static long double rd_ext_ld(uint32_t addr)
{
    uint8_t le[16];
    memset(le, 0, sizeof(le));
    le[9] = g_mem[addr + 0u];
    le[8] = g_mem[addr + 1u];
    for (int i = 0; i < 8; i++)
        le[7 - i] = g_mem[addr + 2u + (uint32_t)i];
    long double ld;
    memcpy(&ld, le, sizeof(ld));
    return ld;
}

static double rd_ext_d(uint32_t addr)
{
    return (double)rd_ext_ld(addr);
}

static pm_trap_frame_t call_fp68k(panomath_resident_t *st, uint16_t op,
                                 uint32_t a0, uint32_t a1, uint32_t a2)
{
    pm_trap_frame_t tf;
    memset(&tf, 0, sizeof(tf));
    tf.opword = op;
    tf.args[0] = a0;
    tf.args[1] = a1;
    tf.args[2] = a2;
    pm_handle_fp68k(st, &tf);
    return tf;
}

static pm_trap_frame_t call_elems68k(panomath_resident_t *st, uint16_t op,
                                     uint32_t a0, uint32_t a1, uint32_t a2)
{
    pm_trap_frame_t tf;
    memset(&tf, 0, sizeof(tf));
    tf.opword = op;
    tf.args[0] = a0;
    tf.args[1] = a1;
    tf.args[2] = a2;
    pm_handle_elems68k(st, &tf);
    return tf;
}

static void init_state(panomath_resident_t *st, uint8_t hw_en)
{
    memset(st, 0, sizeof(*st));
    memset(g_mem, 0, sizeof(g_mem));
    g_sync_to_rom_calls = 0u;
    g_sync_from_rom_calls = 0u;
    st->magic      = PMTH_MAGIC;
    st->version    = PMTH_VERSION;
    st->enabled    = 1u;
    st->hw_enabled = hw_en;
}

static void run_suite(uint8_t hw_en)
{
    panomath_resident_t st;
    init_state(&st, hw_en);

    enum {
        A_DST  = 0x1000u,
        A_SRC  = 0x1020u,
        A_SRC2 = 0x1040u,
        A_DF   = 0x1060u,
        A_DEC  = 0x1080u,
        A_TMP  = 0x10C0u
    };

    /* 1. Core PACK 4 arithmetic across formats */
    wr_ext_d(A_DST, 3.5);
    wr_dbl(A_SRC, 4.0);
    pm_trap_frame_t tf = call_fp68k(&st, 0x0804u /* FOMUL dbl */, A_DST, A_SRC, 0u);
    assert(tf.do_fallback == 0u && tf.pop_bytes == 10u);
    assert(rd_ext_d(A_DST) == 14.0);

    wr_sgl(A_SRC, 2.25f);
    tf = call_fp68k(&st, 0x1000u /* FOADD sgl */, A_DST, A_SRC, 0u);
    assert(rd_ext_d(A_DST) == 16.25);

    wr16(A_SRC, (uint16_t)(-6));
    tf = call_fp68k(&st, 0x2002u /* FOSUB int16 */, A_DST, A_SRC, 0u);
    assert(rd_ext_d(A_DST) == 22.25);

    wr32(A_SRC, 4u);
    tf = call_fp68k(&st, 0x2806u /* FODIV int32 */, A_DST, A_SRC, 0u);
    assert(rd_ext_d(A_DST) == 5.5625);

    wr64(A_SRC, 2ULL);
    tf = call_fp68k(&st, 0x3004u /* FOMUL comp */, A_DST, A_SRC, 0u);
    assert(rd_ext_d(A_DST) == 11.125);

    /* 2. FOCMP / FOCPX CCR flags and NaN semantics */
    wr_ext_d(A_DST, 3.0);
    wr_dbl(A_SRC, 5.0);
    tf = call_fp68k(&st, 0x0808u /* FOCMP dbl */, A_DST, A_SRC, 0u);
    assert((tf.flags & PM_FLAG_SET_CCR) && tf.new_ccr == 0x0019u);

    wr_dbl(A_SRC, 3.0);
    tf = call_fp68k(&st, 0x0808u, A_DST, A_SRC, 0u);
    assert((tf.flags & PM_FLAG_SET_CCR) && tf.new_ccr == 0x0004u);

    wr_dbl(A_SRC, -1.0);
    tf = call_fp68k(&st, 0x0808u, A_DST, A_SRC, 0u);
    assert((tf.flags & PM_FLAG_SET_CCR) && tf.new_ccr == 0x0000u);

    /* QNaN in FOCMP (no INVAL) vs FOCPX (sets INVAL 0x0100) */
    wr_dbl(A_SRC, NAN);
    st.sane_env = 0u;
    tf = call_fp68k(&st, 0x0808u /* FOCMP */, A_DST, A_SRC, 0u);
    assert(tf.new_ccr == 0x0002u && (st.sane_env & 0x0100u) == 0u);
    tf = call_fp68k(&st, 0x080Au /* FOCPX */, A_DST, A_SRC, 0u);
    assert(tf.new_ccr == 0x0002u && (st.sane_env & 0x0100u) != 0u);
    st.sane_env = 0u;

    /* 3. FOREM + d0.w quotient */
    wr_ext_d(A_DST, 7.0);
    wr_dbl(A_SRC, 2.5);
    tf = call_fp68k(&st, 0x080Cu /* FOREM dbl */, A_DST, A_SRC, 0u);
    assert((tf.flags & PM_FLAG_WRITE_D0W) && (int16_t)tf.new_d0w == 3);
    assert(rd_ext_d(A_DST) == -0.5);

    wr_ext_d(A_DST, -7.0);
    tf = call_fp68k(&st, 0x080Cu /* FOREM dbl */, A_DST, A_SRC, 0u);
    assert((int16_t)tf.new_d0w == -3 && rd_ext_d(A_DST) == 0.5);

    /* 4. FOZ2X / FOX2Z including FFCOMP NaN */
    wr64(A_SRC, 0x8000000000000000ULL);
    call_fp68k(&st, 0x300Eu /* FOZ2X comp */, A_DST, A_SRC, 0u);
    assert(isnan(rd_ext_d(A_DST)));
    wr_ext_d(A_SRC, INFINITY);
    st.sane_env = 0u;
    call_fp68k(&st, 0x3010u /* FOX2Z comp */, A_TMP, A_SRC, 0u);
    assert(rd64(A_TMP) == 0x8000000000000000ULL && (st.sane_env & 0x0100u) != 0u);

    /* 5. FOSQRT, FORTI, FOTTI, FOSCALB, FOLOGB, FOCLASS */
    wr_ext_d(A_DST, 25.0);
    tf = call_fp68k(&st, 0x0012u /* FOSQRT */, A_DST, 0u, 0u);
    assert(tf.pop_bytes == 6u && rd_ext_d(A_DST) == 5.0);

    wr_ext_d(A_DST, -2.7);
    call_fp68k(&st, 0x0014u /* FORTI RN */, A_DST, 0u, 0u);
    assert(rd_ext_d(A_DST) == -3.0);

    wr_ext_d(A_DST, -2.7);
    call_fp68k(&st, 0x0016u /* FOTTI RZ */, A_DST, 0u, 0u);
    assert(rd_ext_d(A_DST) == -2.0);

    wr16(A_SRC, 4u);
    wr_ext_d(A_DST, 3.0);
    call_fp68k(&st, 0x0018u /* FOSCALB */, A_DST, A_SRC, 0u);
    assert(rd_ext_d(A_DST) == 48.0);

    call_fp68k(&st, 0x001Au /* FOLOGB */, A_DST, 0u, 0u);
    assert(rd_ext_d(A_DST) == 5.0);

    wr_dbl(A_SRC, -0.0);
    call_fp68k(&st, 0x081Cu /* FOCLASS dbl */, A_TMP, A_SRC, 0u);
    assert((int16_t)rd16(A_TMP) == -4);
    wr_dbl(A_SRC, 1e-315);
    call_fp68k(&st, 0x081Cu /* FOCLASS dbl denorm */, A_TMP, A_SRC, 0u);
    assert((int16_t)rd16(A_TMP) == 6);

    /* 6. Env/HaltVector/FOPROCENTRY/FOPROCEXIT/FOSETXCP/FOTESTXCP */
    wr32(A_SRC, 0x00123456u);
    call_fp68k(&st, 0x0005u /* FOSETHV */, A_SRC, 0u, 0u);
    call_fp68k(&st, 0x0007u /* FOGETHV */, A_TMP, 0u, 0u);
    assert(rd32(A_TMP) == 0x00123456u);

    st.sane_env = 0u;
    wr16(A_TMP, 3u); /* DivZero index = 3 */
    call_fp68k(&st, 0x0015u /* FOSETXCP */, A_TMP, 0u, 0u);
    assert(st.sane_env == 0x0800u);
    wr16(A_TMP, 3u);
    call_fp68k(&st, 0x001Bu /* FOTESTXCP */, A_TMP, 0u, 0u);
    assert(rd16(A_TMP) == 0x0100u);
    wr16(A_TMP, 2u);
    call_fp68k(&st, 0x001Bu /* FOTESTXCP */, A_TMP, 0u, 0u);
    assert(rd16(A_TMP) == 0x0000u);

    call_fp68k(&st, 0x0017u /* FOPROCENTRY */, A_TMP, 0u, 0u);
    assert(rd16(A_TMP) == 0x0800u && st.sane_env == 0u);
    wr16(A_TMP, 0x6000u); /* RP (1) or RZ (3)? keep saved */
    call_fp68k(&st, 0x0019u /* FOPROCEXIT */, A_TMP, 0u, 0u);
    assert(st.sane_env == 0x6000u);

    /* 7. FONEG, FOABS, FOCPYSGN, FONEXT */
    wr_ext_d(A_DST, 1.5);
    call_fp68k(&st, 0x000Du /* FONEG */, A_DST, 0u, 0u);
    assert(rd_ext_d(A_DST) == -1.5);
    call_fp68k(&st, 0x000Fu /* FOABS */, A_DST, 0u, 0u);
    assert(rd_ext_d(A_DST) == 1.5);

    /* FOCPYSGN: copy sign from arg1 (A_SRC=-2.0) into arg2 (A_DST=+1.5) */
    wr_ext_d(A_SRC, -2.0);
    wr_ext_d(A_DST, 1.5);
    call_fp68k(&st, 0x0011u /* FOCPYSGN */, A_SRC, A_DST, 0u);
    assert(rd_ext_d(A_DST) == -1.5 && rd_ext_d(A_SRC) == -2.0);

    /* FONEXT dbl & sgl: step *arg2 (A_DST=1.0) toward *arg1 (A_SRC=2.0) */
    wr_dbl(A_SRC, 2.0);
    wr_dbl(A_DST, 1.0);
    call_fp68k(&st, 0x0813u /* FONEXT dbl */, A_SRC, A_DST, 0u);
    assert(rd_dbl(A_DST) == nextafter(1.0, 2.0));

    wr_sgl(A_SRC, 2.0f);
    wr_sgl(A_DST, 1.0f);
    call_fp68k(&st, 0x1013u /* FONEXT sgl */, A_SRC, A_DST, 0u);
    assert(rd_sgl(A_DST) == nextafterf(1.0f, 2.0f));

    /* 8. FOX2DEC / FODEC2X */
    st.sane_env = 0u;
    wr_dbl(A_SRC, -12.5);
    g_mem[A_DF] = 0u; /* FLOATDECIMAL */
    g_mem[A_DF + 1u] = 0u;
    wr16(A_DF + 2u, 4u);
    tf = call_fp68k(&st, 0x080Bu /* FOX2DEC dbl */, A_DEC, A_SRC, A_DF);
    assert(tf.pop_bytes == 14u);
    assert(g_mem[A_DEC] == 1u);
    assert((int16_t)rd16(A_DEC + 2u) == -2);
    assert(g_mem[A_DEC + 4u] == 4u && memcmp(&g_mem[A_DEC + 5u], "1250", 4) == 0);

    call_fp68k(&st, 0x0809u /* FODEC2X dbl */, A_TMP, A_DEC, 0u);
    assert(rd_dbl(A_TMP) == -12.5);

    /* FIXEDDECIMAL */
    wr_dbl(A_SRC, 3.14159);
    g_mem[A_DF] = 1u; /* FIXEDDECIMAL */
    wr16(A_DF + 2u, 2u);
    call_fp68k(&st, 0x080Bu, A_DEC, A_SRC, A_DF);
    assert((int16_t)rd16(A_DEC + 2u) == -2 && g_mem[A_DEC + 4u] == 3u &&
           memcmp(&g_mem[A_DEC + 5u], "314", 3) == 0);

    /* 9. Halt-enabled fallback leaves caller dest untouched */
    st.sane_env = 0x0008u; /* Arm DivZero halt */
    wr_ext_d(A_DST, 1.0);
    wr_dbl(A_SRC, 0.0);
    uint32_t prev_sync = g_sync_to_rom_calls;
    tf = call_fp68k(&st, 0x0806u /* FODIV dbl */, A_DST, A_SRC, 0u);
    assert(tf.do_fallback == 1u);
    assert(g_sync_to_rom_calls == prev_sync + 1u);
    assert(rd_ext_d(A_DST) == 1.0);
    assert((st.sane_env & 0x0800u) == 0u);
    st.sane_env = 0u;

    /* 10. All PACK 5 (_Elems68K) selectors */
    wr_ext_d(A_DST, 2.5);
    tf = call_elems68k(&st, 0x0000u /* FOLNX */, A_DST, 0u, 0u);
    assert(tf.pop_bytes == 6u && fabs(rd_ext_d(A_DST) - log(2.5)) < 1e-14);

    wr_ext_d(A_DST, 8.0);
    call_elems68k(&st, 0x0002u /* FOLOG2X */, A_DST, 0u, 0u);
    assert(rd_ext_d(A_DST) == 3.0);

    wr_ext_d(A_DST, 1e-6);
    call_elems68k(&st, 0x0004u /* FOLN1X */, A_DST, 0u, 0u);
    assert(fabs(rd_ext_d(A_DST) - log1p(1e-6)) < 1e-15);

    wr_ext_d(A_DST, 1.0);
    call_elems68k(&st, 0x0006u /* FOLOG21X */, A_DST, 0u, 0u);
    assert(fabs(rd_ext_d(A_DST) - 1.0) < 1e-14);

    wr_ext_d(A_DST, 1.5);
    call_elems68k(&st, 0x0008u /* FOEXPX */, A_DST, 0u, 0u);
    assert(fabs(rd_ext_d(A_DST) - exp(1.5)) < 1e-14);

    wr_ext_d(A_DST, 10.0);
    call_elems68k(&st, 0x000Au /* FOEXP2X */, A_DST, 0u, 0u);
    assert(rd_ext_d(A_DST) == 1024.0);

    wr_ext_d(A_DST, 1e-6);
    call_elems68k(&st, 0x000Cu /* FOEXP1X */, A_DST, 0u, 0u);
    assert(fabs(rd_ext_d(A_DST) - expm1(1e-6)) < 1e-15);

    wr_ext_d(A_DST, 1.0);
    call_elems68k(&st, 0x000Eu /* FOEXP21X */, A_DST, 0u, 0u);
    assert(fabs(rd_ext_d(A_DST) - 1.0) < 1e-14);

    wr_ext_d(A_DST, -3.0);
    wr16(A_SRC, 3u);
    tf = call_elems68k(&st, 0x8010u /* FOXPWRI */, A_DST, A_SRC, 0u);
    assert(tf.pop_bytes == 10u && rd_ext_d(A_DST) == -27.0);

    wr_ext_d(A_DST, 2.5);
    wr_ext_d(A_SRC, 3.7);
    tf = call_elems68k(&st, 0x8012u /* FOXPWRY */, A_DST, A_SRC, 0u);
    assert(tf.pop_bytes == 10u && fabs(rd_ext_d(A_DST) - pow(2.5, 3.7)) < 1e-13);

    wr_ext_d(A_SRC2, 0.05); /* rate */
    wr_ext_d(A_SRC, 12.0);  /* n */
    tf = call_elems68k(&st, 0xC014u /* FOCOMPOUND */, A_DST, A_SRC, A_SRC2);
    assert(tf.pop_bytes == 14u && fabs(rd_ext_d(A_DST) - pow(1.05, 12.0)) < 1e-13);

    tf = call_elems68k(&st, 0xC016u /* FOANNUITY */, A_DST, A_SRC, A_SRC2);
    assert(tf.pop_bytes == 14u &&
           fabs(rd_ext_d(A_DST) - ((1.0 - pow(1.05, -12.0)) / 0.05)) < 1e-13);

    wr_ext_d(A_DST, 0.7);
    call_elems68k(&st, 0x0018u /* FOSINX */, A_DST, 0u, 0u);
    assert(fabs(rd_ext_d(A_DST) - sin(0.7)) < 1e-14);

    wr_ext_d(A_DST, 0.7);
    call_elems68k(&st, 0x001Au /* FOCOSX */, A_DST, 0u, 0u);
    assert(fabs(rd_ext_d(A_DST) - cos(0.7)) < 1e-14);

    wr_ext_d(A_DST, 0.7);
    call_elems68k(&st, 0x001Cu /* FOTANX */, A_DST, 0u, 0u);
    assert(fabs(rd_ext_d(A_DST) - tan(0.7)) < 1e-14);

    wr_ext_d(A_DST, 0.7);
    call_elems68k(&st, 0x001Eu /* FOATANX */, A_DST, 0u, 0u);
    assert(fabs(rd_ext_d(A_DST) - atan(0.7)) < 1e-14);

    wr_ext_d(A_DST, 1.0);
    call_elems68k(&st, 0x0020u /* FORANDX */, A_DST, 0u, 0u);
    assert(rd_ext_d(A_DST) == 16807.0);
    call_elems68k(&st, 0x0020u, A_DST, 0u, 0u);
    assert(rd_ext_d(A_DST) == 282475249.0);
    call_elems68k(&st, 0x0020u, A_DST, 0u, 0u);
    assert(rd_ext_d(A_DST) == 1622650073.0);

    if (hw_en)
        assert(st.hw_mul_cnt > 0u && st.hw_div_cnt > 0u && st.hw_sqrt_cnt > 0u);
}

int main(void)
{
    run_suite(0u);
    run_suite(1u);
    puts("PASS: test_panomath (PACK 4 all 6 fmts/dec/env/halt + PACK 5 transcendentals, SW & HW)");
    return 0;
}
