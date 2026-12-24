/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host unit test suite for 68881/68882 F-Line Coprocessor Emulator (fpu_emu.c) */

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../fw/slotD_fpu/fpu_emu.h"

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

uint8_t fpu_host_read8(uint32_t addr)
{
    assert(addr < MEM_SIZE);
    return g_mem[addr];
}

uint16_t fpu_host_read16(uint32_t addr)
{
    assert(addr + 1u < MEM_SIZE);
    return ((uint16_t)g_mem[addr] << 8) | (uint16_t)g_mem[addr + 1u];
}

uint32_t fpu_host_read32(uint32_t addr)
{
    assert(addr + 3u < MEM_SIZE);
    return ((uint32_t)g_mem[addr] << 24) |
           ((uint32_t)g_mem[addr + 1u] << 16) |
           ((uint32_t)g_mem[addr + 2u] << 8) |
           (uint32_t)g_mem[addr + 3u];
}

void fpu_host_write8(uint32_t addr, uint8_t v)
{
    assert(addr < MEM_SIZE);
    g_mem[addr] = v;
}

void fpu_host_write16(uint32_t addr, uint16_t v)
{
    assert(addr + 1u < MEM_SIZE);
    g_mem[addr]      = (uint8_t)(v >> 8);
    g_mem[addr + 1u] = (uint8_t)(v & 0xFFu);
}

void fpu_host_write32(uint32_t addr, uint32_t v)
{
    assert(addr + 3u < MEM_SIZE);
    g_mem[addr]      = (uint8_t)(v >> 24);
    g_mem[addr + 1u] = (uint8_t)(v >> 16);
    g_mem[addr + 2u] = (uint8_t)(v >> 8);
    g_mem[addr + 3u] = (uint8_t)(v & 0xFFu);
}

static uint32_t run_insn(fpu_ctx_t *ctx, const uint16_t *words, size_t nwords)
{
    uint32_t pc = 0x1000u;
    for (size_t i = 0; i < nwords; i++)
        fpu_host_write16(pc + (uint32_t)(i * 2u), words[i]);
    ctx->frame.pc = pc;
    int32_t rc = fpu_emulate(ctx);
    assert(rc == 0);
    return ctx->frame.pc;
}

static double ext_to_double(fpu_ext_t e)
{
    if (e.cls == FPU_CLS_ZERO) return e.sign ? -0.0 : 0.0;
    if (e.cls == FPU_CLS_INF)  return e.sign ? -INFINITY : INFINITY;
    if (e.cls == FPU_CLS_NAN)  return NAN;
    double m = (double)(e.mant >> 11) / (double)(1ULL << 52);
    double v = ldexp(m, (int)e.exp);
    return e.sign ? -v : v;
}

static void check_close(const char *name, fpu_ext_t got, double expect, double rel_tol)
{
    double g = ext_to_double(got);
    double err = fabs(g - expect);
    double scale = fabs(expect) > 1e-12 ? fabs(expect) : 1.0;
    if (!(err <= rel_tol * scale)) {
        fprintf(stderr, "FAIL %s: got=%.17g expect=%.17g err=%.3e\n", name, g, expect, err);
        assert(0);
    }
}

static void run_suite(fpu_ctx_t *ctx, uint8_t use_hw)
{
    memset(g_mem, 0, sizeof(g_mem));
    memset(ctx, 0, sizeof(*ctx));
    fpu_init_ctx(ctx);
    ctx->hw_present = use_hw;
    ctx->hw_enabled = use_hw;
    ctx->frame.a[7] = 0x8000u;

    /* 1. FMOVE.L #100, FP0 (EA = 7/4 = 0x3C, cmd = 0x4000) */
    {
        const uint16_t insn[] = { 0xF23Cu, 0x4000u, 0x0000u, 0x0064u };
        assert(run_insn(ctx, insn, 4) == 0x1008u);
        check_close("FMOVE.L #100", ctx->fp[0], 100.0, 1e-15);
    }

    /* 2. FMOVE.W #-25, FP1 (EA = 7/4, sfmt=4(W), cmd = 0x5080) */
    {
        const uint16_t insn[] = { 0xF23Cu, 0x5080u, 0xFFE7u };
        assert(run_insn(ctx, insn, 3) == 0x1006u);
        check_close("FMOVE.W #-25", ctx->fp[1], -25.0, 1e-15);
    }

    /* 3. FSUB.X FP1, FP0 -> 125.0, FMUL.W #4 -> 500.0, FDIV.L #5 -> 100.0, FSQRT -> 10.0 */
    {
        const uint16_t fsub[]  = { 0xF200u, 0x0428u }; /* FSUB.X FP1, FP0 */
        const uint16_t fmulw[] = { 0xF23Cu, 0x5023u, 0x0004u };
        const uint16_t fdivl[] = { 0xF23Cu, 0x4020u, 0x0000u, 0x0005u };
        const uint16_t fsqrt[] = { 0xF200u, 0x0004u };
        const uint16_t to_d0[] = { 0xF200u, 0x6000u }; /* FMOVE.L FP0, D0 */
        run_insn(ctx, fsub, 2);
        run_insn(ctx, fmulw, 3);
        run_insn(ctx, fdivl, 4);
        run_insn(ctx, fsqrt, 2);
        run_insn(ctx, to_d0, 2);
        assert((int32_t)ctx->frame.d[0] == 10);
    }

    /* 4. Single / Double precision round-trip & subnormals */
    {
        /* FMOVE.S #3.5f (0x40600000) -> FP2, FMOVE.D FP2 -> (A0) */
        ctx->frame.a[0] = 0x4000u;
        const uint16_t ld_s[]  = { 0xF23Cu, 0x4400u | (2u << 7), 0x4060u, 0x0000u };
        const uint16_t st_d[]  = { 0xF210u, 0x7400u | (2u << 7) }; /* FMOVE.D FP2, (A0) */
        const uint16_t ld_d[]  = { 0xF210u, 0x5400u | (3u << 7) }; /* FMOVE.D (A0), FP3 */
        run_insn(ctx, ld_s, 4);
        run_insn(ctx, st_d, 2);
        run_insn(ctx, ld_d, 2);
        check_close("S->D->ext 3.5", ctx->fp[3], 3.5, 1e-15);
        assert(fpu_host_read32(0x4000u) == 0x400C0000u);
        assert(fpu_host_read32(0x4004u) == 0x00000000u);
    }

    /* 5. Packed BCD round-trip (-123.45 = -1.2345e+2) */
    {
        fpu_host_write32(0x4100u, 0x80020001u); /* SM=1, exp=+2, d0=1 */
        fpu_host_write32(0x4104u, 0x23450000u);
        fpu_host_write32(0x4108u, 0x00000000u);
        ctx->frame.a[1] = 0x4100u;
        const uint16_t ld_p[] = { 0xF211u, 0x4C00u | (4u << 7) }; /* FMOVE.P (A1), FP4 */
        const uint16_t st_p[] = { 0xF211u, 0x6C00u | (4u << 7) | 5u }; /* k=+5 */
        run_insn(ctx, ld_p, 2);
        check_close("FMOVE.P load -123.45", ctx->fp[4], -123.45, 1e-12);
        ctx->frame.a[1] = 0x4120u;
        run_insn(ctx, st_p, 2);
        assert(fpu_host_read32(0x4120u) == 0x80020001u);
        assert(fpu_host_read32(0x4124u) == 0x23450000u);
    }

    /* 6. FMOVEM.X pre-decrement push FP0-FP1 -> pop FP4-FP5 (exact ROM ordering) */
    {
        const uint16_t m0[] = { 0xF23Cu, 0x4000u, 0x0000u, 0x002Au }; /* FP0 = 42 */
        const uint16_t m1[] = { 0xF23Cu, 0x4080u, 0x0000u, 0x0063u }; /* FP1 = 99 */
        run_insn(ctx, m0, 4);
        run_insn(ctx, m1, 4);
        ctx->frame.a[7] = 0x9000u;
        const uint16_t push01[] = { 0xF227u, 0xE003u }; /* fmovemx %fp0-%fp1, -(%sp) */
        const uint16_t pop45[]  = { 0xF21Fu, 0xD00Cu }; /* fmovemx (%sp)+, %fp4-%fp5 */
        run_insn(ctx, push01, 2);
        assert(ctx->frame.a[7] == 0x9000u - 24u);
        run_insn(ctx, pop45, 2);
        assert(ctx->frame.a[7] == 0x9000u);
        check_close("FMOVEM.X FP4==FP0", ctx->fp[4], 42.0, 1e-15);
        check_close("FMOVEM.X FP5==FP1", ctx->fp[5], 99.0, 1e-15);
    }

    /* 7. FSAVE / FRESTORE / FNOP (Gestalt('fpu ') pattern -> 0x1F38) */
    {
        ctx->frame.a[7] = 0x8800u;
        const uint16_t fnop[]  = { 0xF280u, 0x0000u };
        const uint16_t fsave[] = { 0xF327u }; /* FSAVE -(%sp) */
        const uint16_t frest[] = { 0xF35Fu }; /* FRESTORE (%sp)+ */
        assert(run_insn(ctx, fnop, 2) == 0x1004u);
        run_insn(ctx, fsave, 1);
        assert(ctx->frame.a[7] == 0x8800u - 60u);
        assert(fpu_host_read16(0x8800u - 60u) == 0x1F38u);
        run_insn(ctx, frest, 1);
        assert(ctx->frame.a[7] == 0x8800u);
    }

    /* 8. FREM & FPSR quotient byte (matching PACK 4 test) */
    {
        const uint16_t l0[] = { 0xF23Cu, 0x4000u, 0x0000u, 0x0011u }; /* FP0 = 17 */
        const uint16_t l1[] = { 0xF23Cu, 0x4080u, 0x0000u, 0x0005u }; /* FP1 = 5 */
        const uint16_t frem[] = { 0xF200u, 0x0425u }; /* FREM FP1, FP0 -> q=3, rem=2 */
        run_insn(ctx, l0, 4);
        run_insn(ctx, l1, 4);
        run_insn(ctx, frem, 2);
        check_close("FREM(17,5)", ctx->fp[0], 2.0, 1e-15);
        assert(((ctx->fpsr >> 16) & 0xFFu) == 3u);
    }

    /* 9. Transcendentals vs libm */
    {
        const uint16_t cr_pi[] = { 0xF200u, 0x5C00u }; /* FMOVECR #0, FP0 (pi) */
        run_insn(ctx, cr_pi, 2);
        check_close("FMOVECR pi", ctx->fp[0], 3.14159265358979323846, 1e-15);

        /* x = 0.7 -> FSINCOS -> FP1=cos, FP0=sin */
        fpu_host_write32(0x4200u, 0x3FE66666u); /* ~0.7 */
        fpu_host_write32(0x4204u, 0x66666666u);
        ctx->frame.a[2] = 0x4200u;
        const uint16_t sc[] = { 0xF212u, 0x5431u }; /* FSINCOS.D (A2), FP1:FP0 */
        run_insn(ctx, sc, 2);
        check_close("FSINCOS sin(0.7)", ctx->fp[0], sin(0.7), 1e-14);
        check_close("FSINCOS cos(0.7)", ctx->fp[1], cos(0.7), 1e-14);

        const uint16_t fexp[] = { 0xF212u, 0x5410u | (2u << 7) }; /* FETOX.D (A2), FP2 */
        const uint16_t fln[]  = { 0xF200u, (2u << 10) | (3u << 7) | 0x14u }; /* FLOGN FP2, FP3 */
        const uint16_t flog2[] = { 0xF23Cu, 0x4000u | (4u << 7) | 0x16u, 0x0000u, 0x0020u }; /* FLOG2.L #32, FP4 */
        const uint16_t fatan[] = { 0xF212u, 0x540Au | (5u << 7) }; /* FATAN.D (A2), FP5 */
        run_insn(ctx, fexp, 2);
        check_close("FETOX(0.7)", ctx->fp[2], exp(0.7), 1e-14);
        run_insn(ctx, fln, 2);
        check_close("FLOGN(exp(0.7))", ctx->fp[3], 0.7, 1e-13);
        run_insn(ctx, flog2, 4);
        check_close("FLOG2(32)", ctx->fp[4], 5.0, 1e-14);
        run_insn(ctx, fatan, 2);
        check_close("FATAN(0.7)", ctx->fp[5], atan(0.7), 1e-14);
    }

    /* 10. FCMP / FBcc.W / FScc / FDBcc */
    {
        const uint16_t l0[] = { 0xF23Cu, 0x4000u, 0x0000u, 0x000Au }; /* FP0 = 10 */
        const uint16_t cmp[] = { 0xF23Cu, 0x4038u, 0x0000u, 0x0014u }; /* FCMP.L #20, FP0 -> -10 (N=1) */
        const uint16_t fblt[] = { 0xF280u | 0x14u, 0x0020u }; /* FBLT +0x20 */
        const uint16_t fsgt[] = { 0xF240u, 0x0012u }; /* FSGT D1 */
        run_insn(ctx, l0, 4);
        run_insn(ctx, cmp, 4);
        assert((ctx->fpsr & (1u << 27)) != 0u);
        assert(run_insn(ctx, fblt, 2) == 0x1022u);
        run_insn(ctx, fsgt, 2);
        assert((ctx->frame.d[1] & 0xFFu) == 0x00u);
    }

    /* 11. 68020 Full Extension Word EA: ([d16, A3], D2.W*4, d16) */
    {
        ctx->frame.a[3] = 0x5000u;
        ctx->frame.d[2] = 0xFFFF0003u; /* low word = 3 -> *4 = 12 */
        fpu_host_write32(0x5010u, 0x6000u);
        fpu_host_write32(0x6000u + 12u + 8u, 0x00000309u); /* 777 */
        /* FMOVE.L ([16, A3], D2.W*4, 8), FP6 -> EA mode=6,reg=3 (0x33), ext: D2.W*4=0x2400 | full=0x0100 | bd=16(2->0x20) | post=5(0x06=od16) = 0x2526 */
        const uint16_t full_ea[] = { 0xF233u, 0x4000u | (6u << 7), 0x2526u, 0x0010u, 0x0008u };
        run_insn(ctx, full_ea, 5);
        check_close("68020 full-ext EA", ctx->fp[6], 777.0, 1e-15);
    }
}

int main(void)
{
    fpu_ctx_t sw_ctx;
    fpu_ctx_t hw_ctx;

    run_suite(&sw_ctx, 0u);
    assert(sw_ctx.hw_mul_cnt == 0u && sw_ctx.hw_div_cnt == 0u && sw_ctx.hw_sqrt_cnt == 0u);

    run_suite(&hw_ctx, 1u);
    assert(hw_ctx.hw_mul_cnt > 0u && hw_ctx.hw_div_cnt > 0u && hw_ctx.hw_sqrt_cnt > 0u);

    assert(memcmp(sw_ctx.fp, hw_ctx.fp, sizeof(sw_ctx.fp)) == 0);
    assert(sw_ctx.fpsr == hw_ctx.fpsr);
    assert(sw_ctx.fpcr == hw_ctx.fpcr);

    printf("PASS: test_fpu_emu (SW vs HW bit-exact, mul=%u div=%u sqrt=%u)\n",
           hw_ctx.hw_mul_cnt, hw_ctx.hw_div_cnt, hw_ctx.hw_sqrt_cnt);
    return 0;
}
