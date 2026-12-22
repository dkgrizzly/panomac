/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Software 68881/68882 F-Line Coprocessor Emulator (Vector 11) for .PanoUSB9 */

#include <stddef.h>
#include "fpu_emu.h"

_Static_assert(sizeof(fpu_regs_frame_t) == 76u, "fpu_regs_frame_t size mismatch");
_Static_assert(offsetof(fpu_regs_frame_t, a) == 32u, "frame.a offset mismatch");
_Static_assert(offsetof(fpu_regs_frame_t, pc) == 64u, "frame.pc offset mismatch");
_Static_assert(offsetof(fpu_regs_frame_t, orig_ssp) == 68u, "frame.orig_ssp offset mismatch");
_Static_assert(offsetof(fpu_regs_frame_t, sr) == 72u, "frame.sr offset mismatch");
_Static_assert(offsetof(fpu_regs_frame_t, fmt_vec) == 74u, "frame.fmt_vec offset mismatch");
_Static_assert(offsetof(usb9_fpu_ctx_t, frame) == 0u, "ctx.frame offset mismatch");
_Static_assert(offsetof(usb9_fpu_ctx_t, orig_vec11) == 76u, "ctx.orig_vec11 offset mismatch");
_Static_assert(offsetof(usb9_fpu_ctx_t, emu_stack) == 80u, "ctx.emu_stack offset mismatch");

#define FPCR_PREC_SHIFT  6u
#define FPCR_RND_SHIFT   4u

#define FPSR_N           (1u << 27)
#define FPSR_Z           (1u << 26)
#define FPSR_I           (1u << 25)
#define FPSR_NAN         (1u << 24)
#define FPSR_CC_MASK     (0x0Fu << 24)
#define FPSR_QUOT_SHIFT  16u
#define FPSR_QUOT_MASK   (0xFFu << 16)

#define FPSR_EXC_BSUN    (1u << 15)
#define FPSR_EXC_SNAN    (1u << 14)
#define FPSR_EXC_OPERR   (1u << 13)
#define FPSR_EXC_OVFL    (1u << 12)
#define FPSR_EXC_UNFL    (1u << 11)
#define FPSR_EXC_DZ      (1u << 10)
#define FPSR_EXC_INEX2   (1u << 9)
#define FPSR_EXC_INEX1   (1u << 8)
#define FPSR_EXC_MASK    (0xFFu << 8)

#define FPSR_AEXC_IOP    (1u << 7)
#define FPSR_AEXC_OVFL   (1u << 6)
#define FPSR_AEXC_UNFL   (1u << 5)
#define FPSR_AEXC_DZ     (1u << 4)
#define FPSR_AEXC_INEX   (1u << 3)

#ifdef HOST_UNIT_TEST
extern uint8_t  fpu_host_read8(uint32_t addr);
extern uint16_t fpu_host_read16(uint32_t addr);
extern uint32_t fpu_host_read32(uint32_t addr);
extern void     fpu_host_write8(uint32_t addr, uint8_t v);
extern void     fpu_host_write16(uint32_t addr, uint16_t v);
extern void     fpu_host_write32(uint32_t addr, uint32_t v);

static inline uint8_t  mem_r8(uint32_t addr)              { return fpu_host_read8(addr); }
static inline uint16_t mem_r16(uint32_t addr)             { return fpu_host_read16(addr); }
static inline uint32_t mem_r32(uint32_t addr)             { return fpu_host_read32(addr); }
static inline void     mem_w8(uint32_t addr, uint8_t v)   { fpu_host_write8(addr, v); }
static inline void     mem_w16(uint32_t addr, uint16_t v) { fpu_host_write16(addr, v); }
static inline void     mem_w32(uint32_t addr, uint32_t v) { fpu_host_write32(addr, v); }
#else
static inline uint8_t  mem_r8(uint32_t addr)              { return *(volatile uint8_t *)(uintptr_t)addr; }
static inline uint16_t mem_r16(uint32_t addr)             { return *(volatile uint16_t *)(uintptr_t)addr; }
static inline uint32_t mem_r32(uint32_t addr)             { return *(volatile uint32_t *)(uintptr_t)addr; }
static inline void     mem_w8(uint32_t addr, uint8_t v)   { *(volatile uint8_t *)(uintptr_t)addr = v; }
static inline void     mem_w16(uint32_t addr, uint16_t v) { *(volatile uint16_t *)(uintptr_t)addr = v; }
static inline void     mem_w32(uint32_t addr, uint32_t v) { *(volatile uint32_t *)(uintptr_t)addr = v; }

static inline uint32_t read_vbr(void)
{
    uint32_t vbr;
    __asm__ volatile ("movec %%vbr, %0" : "=d"(vbr));
    return vbr;
}
#endif

static fpu_ext_t ext_zero(uint8_t sign)
{
    fpu_ext_t r = { 0ULL, 0, sign, FPU_CLS_ZERO };
    return r;
}

static fpu_ext_t ext_inf(uint8_t sign)
{
    fpu_ext_t r = { 0ULL, 0, sign, FPU_CLS_INF };
    return r;
}

static fpu_ext_t ext_nan(uint8_t sign, uint64_t payload)
{
    fpu_ext_t r = { payload ? (payload | 0x4000000000000000ULL) : 0x7FFFFFFFFFFFFFFFULL, 0, sign, FPU_CLS_NAN };
    return r;
}

static uint32_t clz64(uint64_t x)
{
    uint32_t n = 0u;
    if (x == 0ULL)
        return 64u;
    if ((x >> 32) == 0ULL) { n += 32u; x <<= 32; }
    if ((x >> 48) == 0ULL) { n += 16u; x <<= 16; }
    if ((x >> 56) == 0ULL) { n += 8u;  x <<= 8; }
    if ((x >> 60) == 0ULL) { n += 4u;  x <<= 4; }
    if ((x >> 62) == 0ULL) { n += 2u;  x <<= 2; }
    if ((x >> 63) == 0ULL) { n += 1u; }
    return n;
}

static fpu_ext_t ext_make_raw(uint8_t sign, int32_t exp, uint64_t mant)
{
    if (mant == 0ULL)
        return ext_zero(sign);
    uint32_t lz = clz64(mant);
    mant <<= lz;
    exp -= (int32_t)lz;
    if (exp >= 16384)
        return ext_inf(sign);
    if (exp < -16383 - 63)
        return ext_zero(sign);
    fpu_ext_t r = { mant, exp, sign, FPU_CLS_NORM };
    return r;
}

static fpu_ext_t ext_from_i32(int32_t v)
{
    if (v == 0)
        return ext_zero(0u);
    uint8_t sign = (v < 0) ? 1u : 0u;
    uint32_t mag = (v < 0) ? (uint32_t)(-(uint64_t)(int64_t)v) : (uint32_t)v;
    fpu_ext_t r = { (uint64_t)mag << 32, 31, sign, FPU_CLS_NORM };
    uint32_t lz = clz64(r.mant);
    r.mant <<= lz;
    r.exp -= (int32_t)lz;
    return r;
}

static void fpsr_set_exc(usb9_fpu_ctx_t *ctx, uint32_t exc)
{
    ctx->fpsr |= exc;
    if (exc & (FPSR_EXC_BSUN | FPSR_EXC_SNAN | FPSR_EXC_OPERR))
        ctx->fpsr |= FPSR_AEXC_IOP;
    if (exc & FPSR_EXC_OVFL)
        ctx->fpsr |= FPSR_AEXC_OVFL;
    if (exc & FPSR_EXC_UNFL)
        ctx->fpsr |= FPSR_AEXC_UNFL;
    if (exc & FPSR_EXC_DZ)
        ctx->fpsr |= FPSR_AEXC_DZ;
    if (exc & (FPSR_EXC_INEX1 | FPSR_EXC_INEX2 | FPSR_EXC_OVFL))
        ctx->fpsr |= FPSR_AEXC_INEX;
}

static void update_fpcc(usb9_fpu_ctx_t *ctx, fpu_ext_t v)
{
    uint32_t cc = v.sign ? FPSR_N : 0u;
    if (v.cls == FPU_CLS_ZERO)
        cc |= FPSR_Z;
    else if (v.cls == FPU_CLS_INF)
        cc |= FPSR_I;
    else if (v.cls == FPU_CLS_NAN)
        cc |= FPSR_NAN;
    ctx->fpsr = (ctx->fpsr & ~FPSR_CC_MASK) | cc;
}

static int round_inc(uint8_t rnd, uint8_t sign, uint8_t lsb, uint8_t guard, uint8_t sticky)
{
    if (!guard && !sticky)
        return 0;
    switch (rnd & 3u) {
    case 0u: /* RN: ties to even */
        return (guard && (sticky || lsb)) ? 1 : 0;
    case 1u: /* RZ */
        return 0;
    case 2u: /* RM (-inf) */
        return sign ? 1 : 0;
    default: /* RP (+inf) */
        return sign ? 0 : 1;
    }
}

/* Round and normalize an extended value with extra guard/sticky bits below bit 0 */
static fpu_ext_t ext_round(usb9_fpu_ctx_t *ctx, uint8_t sign, int32_t exp, uint64_t mant,
                           uint8_t guard, uint8_t sticky, int8_t prec_ovr)
{
    if (mant == 0ULL)
        return ext_zero(sign);

    uint32_t lz = clz64(mant);
    if (lz > 0u) {
        mant <<= lz;
        if (lz == 1u && guard) {
            mant |= 1ULL;
            guard = 0u;
        }
        exp -= (int32_t)lz;
    }

    uint8_t prec = (prec_ovr >= 0) ? (uint8_t)prec_ovr
                                   : (uint8_t)((ctx->fpcr >> FPCR_PREC_SHIFT) & 3u);
    uint8_t rnd  = (uint8_t)((ctx->fpcr >> FPCR_RND_SHIFT) & 3u);
    uint32_t drop_bits = (prec == 1u) ? 40u : (prec == 2u) ? 11u : 0u;
    int32_t  min_exp   = (prec == 1u) ? -126 : (prec == 2u) ? -1022 : -16382;
    int32_t  max_exp   = (prec == 1u) ? 127  : (prec == 2u) ? 1023  : 16383;

    if (exp < min_exp) {
        int32_t shift = min_exp - exp;
        if (shift > 65) {
            sticky |= (mant != 0ULL || guard != 0u) ? 1u : 0u;
            guard = 0u;
            mant = 0ULL;
            exp = min_exp;
        } else {
            uint64_t lost = (shift == 64) ? mant : (mant << (64 - shift));
            uint8_t new_g = (shift == 64) ? (uint8_t)(mant >> 63)
                                          : (uint8_t)((mant >> (shift - 1)) & 1ULL);
            uint8_t new_s = guard | sticky | (((lost << 1) != 0ULL) ? 1u : 0u);
            mant = (shift == 64) ? 0ULL : (mant >> shift);
            guard = new_g;
            sticky = new_s;
            exp = min_exp;
        }
        if (guard || sticky)
            fpsr_set_exc(ctx, FPSR_EXC_UNFL | FPSR_EXC_INEX2);
    }

    if (drop_bits > 0u) {
        uint64_t mask = (1ULL << drop_bits) - 1ULL;
        uint64_t low = mant & mask;
        uint8_t g2 = (uint8_t)((low >> (drop_bits - 1u)) & 1ULL);
        uint8_t s2 = guard | sticky | (((low & (mask >> 1)) != 0ULL) ? 1u : 0u);
        mant &= ~mask;
        uint8_t lsb = (uint8_t)((mant >> drop_bits) & 1ULL);
        if (g2 || s2)
            fpsr_set_exc(ctx, FPSR_EXC_INEX2);
        if (round_inc(rnd, sign, lsb, g2, s2)) {
            uint64_t inc = 1ULL << drop_bits;
            if (mant > ~inc) {
                mant = 0x8000000000000000ULL;
                exp++;
            } else {
                mant += inc;
            }
        }
    } else {
        if (guard || sticky)
            fpsr_set_exc(ctx, FPSR_EXC_INEX2);
        if (round_inc(rnd, sign, (uint8_t)(mant & 1ULL), guard, sticky)) {
            if (mant == 0xFFFFFFFFFFFFFFFFULL) {
                mant = 0x8000000000000000ULL;
                exp++;
            } else {
                mant++;
            }
        }
    }

    if (mant == 0ULL)
        return ext_zero(sign);

    if (exp > max_exp) {
        fpsr_set_exc(ctx, FPSR_EXC_OVFL | FPSR_EXC_INEX2);
        if (rnd == 1u || (rnd == 2u && !sign) || (rnd == 3u && sign)) {
            uint64_t max_m = (drop_bits > 0u) ? (~((1ULL << drop_bits) - 1ULL))
                                              : 0xFFFFFFFFFFFFFFFFULL;
            fpu_ext_t r = { max_m, max_exp, sign, FPU_CLS_NORM };
            return r;
        }
        return ext_inf(sign);
    }

    /* Re-normalize if subnormal result stayed subnormal in extended range */
    if ((mant >> 63) == 0ULL) {
        uint32_t slz = clz64(mant);
        mant <<= slz;
        exp -= (int32_t)slz;
    }

    fpu_ext_t r = { mant, exp, sign, FPU_CLS_NORM };
    return r;
}

static fpu_ext_t decode_s(uint32_t v)
{
    uint8_t sign = (uint8_t)(v >> 31);
    uint32_t exp = (v >> 23) & 0xFFu;
    uint32_t frac = v & 0x7FFFFFu;
    if (exp == 0xFFu)
        return frac ? ext_nan(sign, (uint64_t)frac << 40) : ext_inf(sign);
    if (exp == 0u) {
        if (frac == 0u)
            return ext_zero(sign);
        return ext_make_raw(sign, -126, (uint64_t)frac << 40);
    }
    fpu_ext_t r = { 0x8000000000000000ULL | ((uint64_t)frac << 40), (int32_t)exp - 127, sign, FPU_CLS_NORM };
    return r;
}

static uint32_t encode_s(usb9_fpu_ctx_t *ctx, fpu_ext_t v)
{
    if (v.cls == FPU_CLS_NAN)
        return ((uint32_t)v.sign << 31) | 0x7FC00000u | (uint32_t)((v.mant >> 40) & 0x3FFFFFu);
    if (v.cls == FPU_CLS_INF)
        return ((uint32_t)v.sign << 31) | 0x7F800000u;
    if (v.cls == FPU_CLS_ZERO)
        return ((uint32_t)v.sign << 31);

    v = ext_round(ctx, v.sign, v.exp, v.mant, 0u, 0u, 1);
    if (v.cls == FPU_CLS_INF)
        return ((uint32_t)v.sign << 31) | 0x7F800000u;
    if (v.cls == FPU_CLS_ZERO)
        return ((uint32_t)v.sign << 31);

    if (v.exp < -126) {
        int32_t sh = -126 - v.exp;
        if (sh >= 24)
            return ((uint32_t)v.sign << 31);
        uint32_t frac = (uint32_t)(v.mant >> (40 + sh)) & 0x7FFFFFu;
        return ((uint32_t)v.sign << 31) | frac;
    }
    if (v.exp > 127)
        return ((uint32_t)v.sign << 31) | 0x7F800000u;

    uint32_t exp = (uint32_t)(v.exp + 127);
    uint32_t frac = (uint32_t)((v.mant >> 40) & 0x7FFFFFu);
    return ((uint32_t)v.sign << 31) | (exp << 23) | frac;
}

static fpu_ext_t decode_d(uint32_t hi, uint32_t lo)
{
    uint64_t u = ((uint64_t)hi << 32) | lo;
    uint8_t sign = (uint8_t)(u >> 63);
    uint32_t exp = (uint32_t)((u >> 52) & 0x7FFu);
    uint64_t frac = u & 0x000FFFFFFFFFFFFFULL;
    if (exp == 0x7FFu)
        return frac ? ext_nan(sign, frac << 11) : ext_inf(sign);
    if (exp == 0u) {
        if (frac == 0ULL)
            return ext_zero(sign);
        return ext_make_raw(sign, -1022, frac << 11);
    }
    fpu_ext_t r = { 0x8000000000000000ULL | (frac << 11), (int32_t)exp - 1023, sign, FPU_CLS_NORM };
    return r;
}

static void encode_d(usb9_fpu_ctx_t *ctx, fpu_ext_t v, uint32_t *hi_out, uint32_t *lo_out)
{
    uint64_t u;
    if (v.cls == FPU_CLS_NAN) {
        u = ((uint64_t)v.sign << 63) | 0x7FF8000000000000ULL | ((v.mant >> 11) & 0x0007FFFFFFFFFFFFULL);
    } else if (v.cls == FPU_CLS_INF) {
        u = ((uint64_t)v.sign << 63) | 0x7FF0000000000000ULL;
    } else if (v.cls == FPU_CLS_ZERO) {
        u = ((uint64_t)v.sign << 63);
    } else {
        v = ext_round(ctx, v.sign, v.exp, v.mant, 0u, 0u, 2);
        if (v.cls == FPU_CLS_INF) {
            u = ((uint64_t)v.sign << 63) | 0x7FF0000000000000ULL;
        } else if (v.cls == FPU_CLS_ZERO) {
            u = ((uint64_t)v.sign << 63);
        } else if (v.exp < -1022) {
            int32_t sh = -1022 - v.exp;
            uint64_t frac = (sh >= 53) ? 0ULL : ((v.mant >> (11 + sh)) & 0x000FFFFFFFFFFFFFULL);
            u = ((uint64_t)v.sign << 63) | frac;
        } else if (v.exp > 1023) {
            u = ((uint64_t)v.sign << 63) | 0x7FF0000000000000ULL;
        } else {
            uint64_t exp = (uint64_t)(v.exp + 1023);
            uint64_t frac = (v.mant >> 11) & 0x000FFFFFFFFFFFFFULL;
            u = ((uint64_t)v.sign << 63) | (exp << 52) | frac;
        }
    }
    *hi_out = (uint32_t)(u >> 32);
    *lo_out = (uint32_t)u;
}

static fpu_ext_t decode_x(uint16_t w0, uint32_t hi, uint32_t lo)
{
    uint8_t sign = (uint8_t)(w0 >> 15);
    uint32_t exp = w0 & 0x7FFFu;
    uint64_t mant = ((uint64_t)hi << 32) | lo;
    if (exp == 0x7FFFu) {
        if ((mant & 0x7FFFFFFFFFFFFFFFULL) == 0ULL)
            return ext_inf(sign);
        return ext_nan(sign, mant);
    }
    if (mant == 0ULL)
        return ext_zero(sign);
    int32_t e = (exp == 0u) ? -16382 : ((int32_t)exp - 16383);
    return ext_make_raw(sign, e, mant);
}

static void encode_x(fpu_ext_t v, uint16_t *w0_out, uint32_t *hi_out, uint32_t *lo_out)
{
    if (v.cls == FPU_CLS_NAN) {
        *w0_out = (uint16_t)(((uint16_t)v.sign << 15) | 0x7FFFu);
        *hi_out = (uint32_t)(v.mant >> 32) | 0x40000000u;
        *lo_out = (uint32_t)v.mant;
        return;
    }
    if (v.cls == FPU_CLS_INF) {
        *w0_out = (uint16_t)(((uint16_t)v.sign << 15) | 0x7FFFu);
        *hi_out = 0x80000000u;
        *lo_out = 0u;
        return;
    }
    if (v.cls == FPU_CLS_ZERO) {
        *w0_out = (uint16_t)((uint16_t)v.sign << 15);
        *hi_out = 0u;
        *lo_out = 0u;
        return;
    }
    if (v.exp < -16382) {
        int32_t sh = -16382 - v.exp;
        uint64_t m = (sh >= 64) ? 0ULL : (v.mant >> sh);
        *w0_out = (uint16_t)((uint16_t)v.sign << 15);
        *hi_out = (uint32_t)(m >> 32);
        *lo_out = (uint32_t)m;
        return;
    }
    if (v.exp > 16383) {
        *w0_out = (uint16_t)(((uint16_t)v.sign << 15) | 0x7FFFu);
        *hi_out = 0x80000000u;
        *lo_out = 0u;
        return;
    }
    *w0_out = (uint16_t)(((uint16_t)v.sign << 15) | (uint16_t)(v.exp + 16383));
    *hi_out = (uint32_t)(v.mant >> 32);
    *lo_out = (uint32_t)v.mant;
}

static fpu_ext_t fp_neg(fpu_ext_t v)
{
    if (v.cls != FPU_CLS_NAN)
        v.sign ^= 1u;
    return v;
}

static fpu_ext_t fp_abs(fpu_ext_t v)
{
    if (v.cls != FPU_CLS_NAN)
        v.sign = 0u;
    return v;
}

static fpu_ext_t fp_add(usb9_fpu_ctx_t *ctx, fpu_ext_t a, fpu_ext_t b, int8_t prec_ovr)
{
    if (a.cls == FPU_CLS_NAN) return a;
    if (b.cls == FPU_CLS_NAN) return b;
    if (a.cls == FPU_CLS_INF) {
        if (b.cls == FPU_CLS_INF && a.sign != b.sign) {
            fpsr_set_exc(ctx, FPSR_EXC_OPERR);
            return ext_nan(0u, 0ULL);
        }
        return a;
    }
    if (b.cls == FPU_CLS_INF)
        return b;
    if (a.cls == FPU_CLS_ZERO) {
        if (b.cls == FPU_CLS_ZERO) {
            uint8_t rnd = (uint8_t)((ctx->fpcr >> FPCR_RND_SHIFT) & 3u);
            uint8_t s = (a.sign == b.sign) ? a.sign : ((rnd == 2u) ? 1u : 0u);
            return ext_zero(s);
        }
        return b;
    }
    if (b.cls == FPU_CLS_ZERO)
        return a;

    /* Ensure |a| >= |b| */
    if (a.exp < b.exp || (a.exp == b.exp && a.mant < b.mant)) {
        fpu_ext_t t = a; a = b; b = t;
    }

    int32_t diff = a.exp - b.exp;
    uint64_t bm = b.mant;
    uint8_t guard = 0u, sticky = 0u;
    if (diff > 65) {
        sticky = 1u;
        bm = 0ULL;
    } else if (diff > 0) {
        uint64_t lost = (diff == 64) ? bm : (bm << (64 - diff));
        guard = (diff == 64) ? (uint8_t)(bm >> 63) : (uint8_t)((bm >> (diff - 1)) & 1ULL);
        sticky = ((lost << 1) != 0ULL) ? 1u : 0u;
        bm = (diff == 64) ? 0ULL : (bm >> diff);
    }

    if (a.sign == b.sign) {
        uint64_t sum = a.mant + bm;
        int32_t exp = a.exp;
        if (sum < a.mant) {
            sticky |= guard;
            guard = (uint8_t)(sum & 1ULL);
            sum = (sum >> 1) | 0x8000000000000000ULL;
            exp++;
        }
        return ext_round(ctx, a.sign, exp, sum, guard, sticky, prec_ovr);
    } else {
        /* a - b with extra 2 bits precision via guard/sticky borrow */
        uint64_t res;
        uint8_t borrow = (guard || sticky) ? 1u : 0u;
        uint64_t sub = bm + (uint64_t)borrow;
        uint8_t new_g = 0u, new_s = 0u;
        if (borrow) {
            uint8_t gval = (uint8_t)((guard ? 2u : 0u) + (sticky ? 1u : 0u));
            uint8_t comp = (uint8_t)(4u - gval);
            new_g = (uint8_t)((comp >> 1) & 1u);
            new_s = (uint8_t)(comp & 1u);
        }
        res = a.mant - sub;
        if (res == 0ULL && !new_g && !new_s) {
            uint8_t rnd = (uint8_t)((ctx->fpcr >> FPCR_RND_SHIFT) & 3u);
            return ext_zero((rnd == 2u) ? 1u : 0u);
        }
        int32_t exp = a.exp;
        if ((res >> 63) == 0ULL) {
            uint64_t extra = ((uint64_t)new_g << 1) | (uint64_t)new_s;
            if (res == 0ULL) {
                if (extra == 0ULL)
                    return ext_zero(0u);
                res = extra << 62;
                new_g = 0u;
                new_s = 0u;
                extra = 0ULL;
                exp -= 64;
            }
            uint32_t lz = clz64(res);
            res <<= lz;
            if (lz == 1u) {
                res |= (uint64_t)new_g;
                new_g = new_s;
                new_s = 0u;
            } else if (lz >= 2u) {
                res |= extra << (lz - 2u);
                new_g = 0u;
                new_s = 0u;
            }
            exp -= (int32_t)lz;
        }
        return ext_round(ctx, a.sign, exp, res, new_g, new_s, prec_ovr);
    }
}

static fpu_ext_t fp_sub(usb9_fpu_ctx_t *ctx, fpu_ext_t a, fpu_ext_t b, int8_t prec_ovr)
{
    if (b.cls == FPU_CLS_NAN) return b;
    return fp_add(ctx, a, fp_neg(b), prec_ovr);
}

static void mul64x64_128(uint64_t a, uint64_t b, uint64_t *hi_out, uint64_t *lo_out)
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

static fpu_ext_t fp_mul(usb9_fpu_ctx_t *ctx, fpu_ext_t a, fpu_ext_t b, int8_t prec_ovr)
{
    if (a.cls == FPU_CLS_NAN) return a;
    if (b.cls == FPU_CLS_NAN) return b;
    uint8_t sign = a.sign ^ b.sign;
    if ((a.cls == FPU_CLS_INF && b.cls == FPU_CLS_ZERO) ||
        (a.cls == FPU_CLS_ZERO && b.cls == FPU_CLS_INF)) {
        fpsr_set_exc(ctx, FPSR_EXC_OPERR);
        return ext_nan(0u, 0ULL);
    }
    if (a.cls == FPU_CLS_INF || b.cls == FPU_CLS_INF)
        return ext_inf(sign);
    if (a.cls == FPU_CLS_ZERO || b.cls == FPU_CLS_ZERO)
        return ext_zero(sign);

    uint64_t hi = 0ULL, lo = 0ULL;
    mul64x64_128(a.mant, b.mant, &hi, &lo);
    int32_t exp = a.exp + b.exp + 1;
    if ((hi >> 63) == 0ULL) {
        hi = (hi << 1) | (lo >> 63);
        lo <<= 1;
        exp--;
    }
    uint8_t guard  = (uint8_t)(lo >> 63);
    uint8_t sticky = ((lo << 1) != 0ULL) ? 1u : 0u;
    return ext_round(ctx, sign, exp, hi, guard, sticky, prec_ovr);
}

static fpu_ext_t fp_div(usb9_fpu_ctx_t *ctx, fpu_ext_t a, fpu_ext_t b, int8_t prec_ovr)
{
    if (a.cls == FPU_CLS_NAN) return a;
    if (b.cls == FPU_CLS_NAN) return b;
    uint8_t sign = a.sign ^ b.sign;
    if ((a.cls == FPU_CLS_ZERO && b.cls == FPU_CLS_ZERO) ||
        (a.cls == FPU_CLS_INF && b.cls == FPU_CLS_INF)) {
        fpsr_set_exc(ctx, FPSR_EXC_OPERR);
        return ext_nan(0u, 0ULL);
    }
    if (b.cls == FPU_CLS_ZERO) {
        fpsr_set_exc(ctx, FPSR_EXC_DZ);
        return ext_inf(sign);
    }
    if (a.cls == FPU_CLS_ZERO || b.cls == FPU_CLS_INF)
        return ext_zero(sign);
    if (a.cls == FPU_CLS_INF)
        return ext_inf(sign);

    int32_t exp = a.exp - b.exp;
    uint64_t rem = a.mant;
    uint64_t div = b.mant;
    if (rem < div) {
        rem <<= 1; /* MSB of div is 1; use rem_hi trick via 65-bit shift below */
        exp--;
    }

    /* Simple restoring division producing 65 bits (64-bit mantissa + guard) */
    uint64_t r_lo = rem;
    uint64_t r_hi = 0ULL;
    if (a.mant < b.mant) {
        r_hi = a.mant >> 63;
        r_lo = a.mant << 1;
    } else {
        r_hi = 0ULL;
        r_lo = a.mant;
    }

    uint64_t q = 0ULL;
    for (int i = 63; i >= 0; i--) {
        if (r_hi != 0ULL || r_lo >= div) {
            uint64_t borrow = (r_lo < div) ? 1ULL : 0ULL;
            r_lo -= div;
            r_hi -= borrow;
            q |= (1ULL << i);
        }
        r_hi = (r_hi << 1) | (r_lo >> 63);
        r_lo <<= 1;
    }
    uint8_t guard = (r_hi != 0ULL || r_lo >= div) ? 1u : 0u;
    if (guard) {
        uint64_t borrow = (r_lo < div) ? 1ULL : 0ULL;
        r_lo -= div;
        r_hi -= borrow;
    }
    uint8_t sticky = (r_hi != 0ULL || r_lo != 0ULL) ? 1u : 0u;
    return ext_round(ctx, sign, exp, q, guard, sticky, prec_ovr);
}

static fpu_ext_t fp_sqrt(usb9_fpu_ctx_t *ctx, fpu_ext_t a)
{
    if (a.cls == FPU_CLS_NAN) return a;
    if (a.cls == FPU_CLS_ZERO) return a;
    if (a.sign) {
        fpsr_set_exc(ctx, FPSR_EXC_OPERR);
        return ext_nan(0u, 0ULL);
    }
    if (a.cls == FPU_CLS_INF)
        return a;

    int32_t exp = a.exp;
    uint64_t x_hi = a.mant;
    if (exp & 1) {
        exp--;
    } else {
        /* Keep even exponent: scale x right by 1 so bit 63..0 maps nicely to 128-bit [1,4) */
        x_hi >>= 1;
    }
    exp >>= 1;

    /* 128-bit integer square root of (x_hi << 64) for 64+1 bits of result */
    uint64_t r_hi = 0ULL, r_lo = 0ULL;
    uint64_t rem_hi = 0ULL, rem_lo = 0ULL;
    uint64_t in_hi = x_hi, in_lo = 0ULL;
    uint64_t q = 0ULL;
    for (int i = 0; i < 65; i++) {
        rem_hi = (rem_hi << 2) | (rem_lo >> 62);
        rem_lo = (rem_lo << 2) | (in_hi >> 62);
        in_hi  = (in_hi << 2)  | (in_lo >> 62);
        in_lo <<= 2;

        /* trial = (r << 2) + 1 */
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
            uint8_t guard = ge ? 1u : 0u;
            if (ge) {
                uint64_t bw = (rem_lo < t_lo) ? 1ULL : 0ULL;
                rem_lo -= t_lo;
                rem_hi -= (t_hi + bw);
            }
            uint8_t sticky = (rem_hi != 0ULL || rem_lo != 0ULL) ? 1u : 0u;
            return ext_round(ctx, 0u, exp, q, guard, sticky, -1);
        }
        (void)r_hi;
    }
    return ext_zero(0u);
}

static fpu_ext_t fp_round_int(usb9_fpu_ctx_t *ctx, fpu_ext_t a, uint8_t force_rz)
{
    if (a.cls != FPU_CLS_NORM)
        return a;
    if (a.exp >= 63)
        return a;

    uint8_t rnd = force_rz ? 1u : (uint8_t)((ctx->fpcr >> FPCR_RND_SHIFT) & 3u);
    if (a.exp < 0) {
        uint8_t g = (a.exp == -1) ? 1u : 0u;
        uint8_t s = (a.exp < -1) ? 1u : (((a.mant & 0x7FFFFFFFFFFFFFFFULL) != 0ULL) ? 1u : 0u);
        fpsr_set_exc(ctx, FPSR_EXC_INEX2);
        if (round_inc(rnd, a.sign, 0u, g, s)) {
            fpu_ext_t one = { 0x8000000000000000ULL, 0, a.sign, FPU_CLS_NORM };
            return one;
        }
        return ext_zero(a.sign);
    }

    uint32_t frac_bits = (uint32_t)(63 - a.exp);
    uint64_t mask = (1ULL << frac_bits) - 1ULL;
    uint64_t frac = a.mant & mask;
    if (frac == 0ULL)
        return a;

    fpsr_set_exc(ctx, FPSR_EXC_INEX2);
    uint64_t m = a.mant & ~mask;
    uint8_t lsb = (uint8_t)((m >> frac_bits) & 1ULL);
    uint8_t g = (uint8_t)((frac >> (frac_bits - 1u)) & 1ULL);
    uint8_t s = ((frac & (mask >> 1)) != 0ULL) ? 1u : 0u;
    int32_t exp = a.exp;
    if (round_inc(rnd, a.sign, lsb, g, s)) {
        uint64_t inc = 1ULL << frac_bits;
        if (m > ~inc) {
            m = 0x8000000000000000ULL;
            exp++;
        } else {
            m += inc;
        }
    }
    fpu_ext_t r = { m, exp, a.sign, FPU_CLS_NORM };
    return r;
}

static int32_t ext_to_i32(usb9_fpu_ctx_t *ctx, fpu_ext_t a, int32_t min_v, int32_t max_v, uint8_t force_rz)
{
    if (a.cls == FPU_CLS_NAN || a.cls == FPU_CLS_INF) {
        fpsr_set_exc(ctx, FPSR_EXC_OPERR);
        return a.sign ? min_v : max_v;
    }
    if (a.cls == FPU_CLS_ZERO)
        return 0;

    fpu_ext_t ir = fp_round_int(ctx, a, force_rz);
    if (ir.cls == FPU_CLS_ZERO)
        return 0;
    if (ir.exp > 31) {
        fpsr_set_exc(ctx, FPSR_EXC_OPERR);
        return ir.sign ? min_v : max_v;
    }
    uint64_t mag = ir.mant >> (63 - ir.exp);
    int64_t val = ir.sign ? -(int64_t)mag : (int64_t)mag;
    if (val < (int64_t)min_v || val > (int64_t)max_v) {
        fpsr_set_exc(ctx, FPSR_EXC_OPERR);
        return ir.sign ? min_v : max_v;
    }
    return (int32_t)val;
}

static int cmp_mag(fpu_ext_t a, fpu_ext_t b)
{
    if (a.exp != b.exp)
        return (a.exp > b.exp) ? 1 : -1;
    if (a.mant != b.mant)
        return (a.mant > b.mant) ? 1 : -1;
    return 0;
}

static fpu_ext_t fp_cmp_set_cc(usb9_fpu_ctx_t *ctx, fpu_ext_t dst, fpu_ext_t src)
{
    /* Returns NAN/diff sign info in CC without clobbering dst */
    if (dst.cls == FPU_CLS_NAN || src.cls == FPU_CLS_NAN) {
        uint8_t s = (dst.cls == FPU_CLS_NAN) ? dst.sign : src.sign;
        update_fpcc(ctx, ext_nan(s, 1ULL));
        return dst;
    }
    if (dst.cls == FPU_CLS_ZERO && src.cls == FPU_CLS_ZERO) {
        update_fpcc(ctx, ext_zero(dst.sign));
        return dst;
    }
    if (dst.cls == FPU_CLS_INF && src.cls == FPU_CLS_INF && dst.sign == src.sign) {
        update_fpcc(ctx, ext_zero(dst.sign));
        return dst;
    }
    fpu_ext_t diff = fp_sub(ctx, dst, src, 0);
    update_fpcc(ctx, diff);
    return dst;
}

static fpu_ext_t fp_rem_mod(usb9_fpu_ctx_t *ctx, fpu_ext_t a, fpu_ext_t b, uint8_t is_ieee)
{
    if (a.cls == FPU_CLS_NAN) return a;
    if (b.cls == FPU_CLS_NAN) return b;
    if (a.cls == FPU_CLS_INF || b.cls == FPU_CLS_ZERO) {
        fpsr_set_exc(ctx, FPSR_EXC_OPERR);
        return ext_nan(0u, 0ULL);
    }
    if (a.cls == FPU_CLS_ZERO || b.cls == FPU_CLS_INF) {
        ctx->fpsr = (ctx->fpsr & ~FPSR_QUOT_MASK) | ((uint32_t)(a.sign ^ b.sign) << 23);
        return a;
    }

    uint32_t saved_fpcr = ctx->fpcr;
    ctx->fpcr = 0u; /* IEEE RN extended for exact quotient/subtraction */
    fpu_ext_t qf = fp_div(ctx, a, b, 0);
    fpu_ext_t qi = fp_round_int(ctx, qf, is_ieee ? 0u : 1u);
    fpu_ext_t prod = fp_mul(ctx, qi, b, 0);
    fpu_ext_t r = fp_sub(ctx, a, prod, 0);
    ctx->fpcr = saved_fpcr;

    if (r.cls == FPU_CLS_ZERO)
        r.sign = a.sign;

    uint32_t qmag = 0u;
    if (qi.cls == FPU_CLS_NORM && qi.exp >= 0) {
        if (qi.exp >= 64)
            qmag = 0u;
        else
            qmag = (uint32_t)((qi.mant >> (63 - qi.exp)) & 0x7Fu);
    }
    uint8_t qsign = a.sign ^ b.sign;
    ctx->fpsr = (ctx->fpsr & ~FPSR_QUOT_MASK) | (((uint32_t)qsign << 7 | qmag) << FPSR_QUOT_SHIFT);
    return r;
}

static fpu_ext_t fp_scale(usb9_fpu_ctx_t *ctx, fpu_ext_t dst, fpu_ext_t src)
{
    if (dst.cls == FPU_CLS_NAN) return dst;
    if (src.cls == FPU_CLS_NAN) return src;
    if (src.cls == FPU_CLS_INF) {
        fpsr_set_exc(ctx, FPSR_EXC_OPERR);
        return ext_nan(0u, 0ULL);
    }
    if (dst.cls == FPU_CLS_ZERO || dst.cls == FPU_CLS_INF || src.cls == FPU_CLS_ZERO)
        return dst;

    int32_t k = ext_to_i32(ctx, src, -32768, 32767, 1u);
    if (dst.exp + k > 16383) {
        fpsr_set_exc(ctx, FPSR_EXC_OVFL | FPSR_EXC_INEX2);
        return ext_inf(dst.sign);
    }
    if (dst.exp + k < -16382 - 63) {
        fpsr_set_exc(ctx, FPSR_EXC_UNFL | FPSR_EXC_INEX2);
        return ext_zero(dst.sign);
    }
    return ext_round(ctx, dst.sign, dst.exp + k, dst.mant, 0u, 0u, -1);
}

static fpu_ext_t rom_const(uint8_t idx)
{
    static const struct { uint16_t w0; uint32_t hi, lo; } tbl[] = {
        { 0x4000u, 0xC90FDAA2u, 0x2168C235u }, /* 00: pi */
        { 0x3FFDu, 0x9A209A84u, 0xFBCFF799u }, /* 0B: log10(2) */
        { 0x4000u, 0xADF85458u, 0xA2BB4A9Au }, /* 0C: e */
        { 0x3FFFu, 0xB8AA3B29u, 0x5C17F0BCu }, /* 0D: log2(e) */
        { 0x3FFDu, 0xDE5BD8A9u, 0x37287195u }, /* 0E: log10(e) */
        { 0x0000u, 0x00000000u, 0x00000000u }, /* 0F: 0.0 */
        { 0x3FFEu, 0xB17217F7u, 0xD1CF79ACu }, /* 30: ln(2) */
        { 0x4000u, 0x935D8DDDu, 0xAAA8AC17u }, /* 31: ln(10) */
        { 0x3FFFu, 0x80000000u, 0x00000000u }, /* 32: 1.0 */
        { 0x4002u, 0xA0000000u, 0x00000000u }, /* 33: 10^1 */
        { 0x4005u, 0xC8000000u, 0x00000000u }, /* 34: 10^2 */
        { 0x400Cu, 0x9C400000u, 0x00000000u }, /* 35: 10^4 */
        { 0x4019u, 0xBEBC2000u, 0x00000000u }, /* 36: 10^8 */
        { 0x4034u, 0x8E1BC9BFu, 0x04000000u }, /* 37: 10^16 */
        { 0x4069u, 0x9DC5ADA8u, 0x2B70B59Eu }, /* 38: 10^32 */
        { 0x40D3u, 0xC2781F49u, 0xFFCFA6D5u }, /* 39: 10^64 */
        { 0x41A8u, 0x93BA47C9u, 0x80E98CE0u }, /* 3A: 10^128 */
        { 0x4351u, 0xAA7EEBFBu, 0x9DF9DE8Eu }, /* 3B: 10^256 */
        { 0x46A3u, 0xE319A0AEu, 0xA60E91C7u }, /* 3C: 10^512 */
        { 0x4D48u, 0xC9767586u, 0x81750C17u }, /* 3D: 10^1024 */
        { 0x5A92u, 0x9E8B3B5Du, 0xC53D5DE5u }, /* 3E: 10^2048 */
        { 0x7525u, 0xC4605202u, 0x8A20979Bu }, /* 3F: 10^4096 */
    };
    if (idx == 0x00u)
        return decode_x(tbl[0].w0, tbl[0].hi, tbl[0].lo);
    if (idx >= 0x0Bu && idx <= 0x0Fu)
        return decode_x(tbl[idx - 0x0Au].w0, tbl[idx - 0x0Au].hi, tbl[idx - 0x0Au].lo);
    if (idx >= 0x30u && idx <= 0x3Fu)
        return decode_x(tbl[idx - 0x30u + 6u].w0, tbl[idx - 0x30u + 6u].hi, tbl[idx - 0x30u + 6u].lo);
    return ext_zero(0u);
}

/* Helpers using internal extended arithmetic (RN) for packed BCD and transcendentals */
static fpu_ext_t fp_pow10_int(usb9_fpu_ctx_t *ctx, int32_t e)
{
    fpu_ext_t res = rom_const(0x32u); /* 1.0 */
    uint8_t neg = 0u;
    uint32_t ue;
    if (e < 0) {
        neg = 1u;
        ue = (uint32_t)(-e);
    } else {
        ue = (uint32_t)e;
    }
    if (ue > 4950u)
        return neg ? ext_zero(0u) : ext_inf(0u);

    for (uint8_t bit = 0u; bit < 13u && ue != 0u; bit++) {
        if (ue & 1u)
            res = fp_mul(ctx, res, rom_const((uint8_t)(0x33u + bit)), 0);
        ue >>= 1;
    }
    if (neg)
        res = fp_div(ctx, rom_const(0x32u), res, 0);
    return res;
}

static fpu_ext_t decode_p(usb9_fpu_ctx_t *ctx, uint32_t w0, uint32_t w1, uint32_t w2)
{
    uint8_t sm = (uint8_t)((w0 >> 31) & 1u);
    uint8_t se = (uint8_t)((w0 >> 30) & 1u);
    if (((w0 >> 28) & 3u) == 3u) {
        if ((w0 & 0x000Fu) != 0u || w1 != 0u || w2 != 0u)
            return ext_nan(sm, ((uint64_t)w1 << 32) | w2);
        return ext_inf(sm);
    }
    int32_t dexp = (int32_t)(((w0 >> 24) & 0xFu) * 100u +
                             ((w0 >> 20) & 0xFu) * 10u +
                             ((w0 >> 16) & 0xFu));
    if (se) dexp = -dexp;

    uint64_t mant10 = (uint64_t)(w0 & 0xFu);
    for (int i = 7; i >= 0; i--)
        mant10 = mant10 * 10ULL + ((w1 >> (i * 4)) & 0xFu);
    for (int i = 7; i >= 0; i--)
        mant10 = mant10 * 10ULL + ((w2 >> (i * 4)) & 0xFu);
    if (mant10 == 0ULL)
        return ext_zero(sm);

    uint32_t saved_fpcr = ctx->fpcr;
    ctx->fpcr = 0u;
    fpu_ext_t val = ext_make_raw(sm, 63, mant10);
    fpu_ext_t scale = fp_pow10_int(ctx, dexp - 16);
    val = fp_mul(ctx, val, scale, -1);
    ctx->fpcr = saved_fpcr;
    return val;
}

static void encode_p(usb9_fpu_ctx_t *ctx, fpu_ext_t v, int8_t k_factor,
                     uint32_t *w0, uint32_t *w1, uint32_t *w2)
{
    uint32_t sm = ((uint32_t)v.sign) << 31;
    if (v.cls == FPU_CLS_ZERO) {
        *w0 = sm; *w1 = 0u; *w2 = 0u;
        return;
    }
    if (v.cls == FPU_CLS_INF) {
        *w0 = sm | 0x3FFF0000u; *w1 = 0u; *w2 = 0u;
        return;
    }
    if (v.cls == FPU_CLS_NAN) {
        *w0 = sm | 0x3FFF0000u | 0x000Fu;
        *w1 = (uint32_t)(v.mant >> 32) | 0x40000000u;
        *w2 = (uint32_t)v.mant;
        return;
    }

    uint32_t saved_fpcr = ctx->fpcr;
    ctx->fpcr = 0u;
    fpu_ext_t av = fp_abs(v);
    /* Estimate base-10 exponent from binary exponent */
    int32_t dexp = (av.exp * 30103) / 100000;
    fpu_ext_t p10 = fp_pow10_int(ctx, dexp);
    if (p10.cls == FPU_CLS_NORM && cmp_mag(av, p10) < 0) {
        dexp--;
    } else {
        fpu_ext_t p10_1 = fp_pow10_int(ctx, dexp + 1);
        if (p10_1.cls == FPU_CLS_NORM && cmp_mag(av, p10_1) >= 0)
            dexp++;
    }

    int32_t digits = (k_factor > 0) ? ((k_factor <= 17) ? k_factor : 17)
                                    : (dexp + 1 - k_factor);
    if (digits < 1) digits = 1;
    if (digits > 17) digits = 17;

    fpu_ext_t scaled = fp_mul(ctx, av, fp_pow10_int(ctx, (digits - 1) - dexp), 0);
    fpu_ext_t rscaled = fp_round_int(ctx, scaled, 0u);
    uint64_t val = (rscaled.cls == FPU_CLS_NORM && rscaled.exp >= 0 && rscaled.exp < 64)
                 ? (rscaled.mant >> (63 - rscaled.exp))
                 : 0ULL;
    for (int i = digits; i < 17; i++)
        val *= 10ULL;

    /* Adjust if rounding bumped 999..9 -> 1000..0 */
    if (val >= 100000000000000000ULL) {
        val /= 10ULL;
        dexp++;
    }
    ctx->fpcr = saved_fpcr;

    uint8_t d[17];
    for (int i = 16; i >= 0; i--) {
        d[i] = (uint8_t)(val % 10ULL);
        val /= 10ULL;
    }

    uint32_t se = 0u;
    int32_t ae = dexp;
    if (ae < 0) { se = 1u << 30; ae = -ae; }
    uint32_t e2 = (uint32_t)((ae / 100) % 10);
    uint32_t e1 = (uint32_t)((ae / 10) % 10);
    uint32_t e0 = (uint32_t)(ae % 10);

    *w0 = sm | se | (e2 << 24) | (e1 << 20) | (e0 << 16) | d[0];
    uint32_t a1 = 0u, a2 = 0u;
    for (int i = 0; i < 8; i++) {
        a1 = (a1 << 4) | d[1 + i];
        a2 = (a2 << 4) | d[9 + i];
    }
    *w1 = a1;
    *w2 = a2;
}

/* Transcendental functions computed in internal RN extended precision */
static fpu_ext_t fp_ln(usb9_fpu_ctx_t *ctx, fpu_ext_t x)
{
    if (x.cls == FPU_CLS_NAN) return x;
    if (x.cls == FPU_CLS_ZERO) { fpsr_set_exc(ctx, FPSR_EXC_DZ); return ext_inf(1u); }
    if (x.sign) { fpsr_set_exc(ctx, FPSR_EXC_OPERR); return ext_nan(0u, 0ULL); }
    if (x.cls == FPU_CLS_INF) return x;

    uint32_t saved_fpcr = ctx->fpcr;
    ctx->fpcr = 0u;
    int32_t k = x.exp;
    x.exp = 0;
    /* Keep m in [sqrt(0.5), sqrt(2)] (~[0.707, 1.414]) */
    fpu_ext_t sqrt2 = { 0xB504F333F9DE6484ULL, 0, 0u, FPU_CLS_NORM };
    if (cmp_mag(x, sqrt2) > 0) {
        x.exp = -1;
        k++;
    }
    fpu_ext_t one = rom_const(0x32u);
    fpu_ext_t u = fp_div(ctx, fp_sub(ctx, x, one, 0), fp_add(ctx, x, one, 0), 0);
    fpu_ext_t u2 = fp_mul(ctx, u, u, 0);
    fpu_ext_t term = u;
    fpu_ext_t sum = u;
    for (int32_t n = 3; n <= 23; n += 2) {
        term = fp_mul(ctx, term, u2, 0);
        sum = fp_add(ctx, sum, fp_div(ctx, term, ext_from_i32(n), 0), 0);
    }
    sum.exp += 1; /* * 2 */
    if (k != 0)
        sum = fp_add(ctx, sum, fp_mul(ctx, ext_from_i32(k), rom_const(0x30u), 0), 0);
    ctx->fpcr = saved_fpcr;
    return ext_round(ctx, sum.sign, sum.exp, sum.mant, 0u, 0u, -1);
}

static fpu_ext_t fp_exp_core(usb9_fpu_ctx_t *ctx, fpu_ext_t x, uint8_t sub_one)
{
    if (x.cls == FPU_CLS_NAN) return x;
    if (x.cls == FPU_CLS_ZERO) return sub_one ? ext_zero(x.sign) : rom_const(0x32u);
    if (x.cls == FPU_CLS_INF) {
        if (x.sign) return sub_one ? fp_neg(rom_const(0x32u)) : ext_zero(0u);
        return x;
    }

    uint32_t saved_fpcr = ctx->fpcr;
    ctx->fpcr = 0u;
    if (sub_one && x.exp < -4) {
        fpu_ext_t term = x, sum = x;
        for (int32_t n = 2; n <= 20; n++) {
            term = fp_div(ctx, fp_mul(ctx, term, x, 0), ext_from_i32(n), 0);
            sum = fp_add(ctx, sum, term, 0);
            if (term.cls == FPU_CLS_ZERO || term.exp < -70)
                break;
        }
        ctx->fpcr = saved_fpcr;
        return ext_round(ctx, sum.sign, sum.exp, sum.mant, 0u, 0u, -1);
    }

    if (x.exp > 15) {
        ctx->fpcr = saved_fpcr;
        if (x.sign) {
            fpsr_set_exc(ctx, FPSR_EXC_UNFL | FPSR_EXC_INEX2);
            return sub_one ? fp_neg(rom_const(0x32u)) : ext_zero(0u);
        }
        fpsr_set_exc(ctx, FPSR_EXC_OVFL | FPSR_EXC_INEX2);
        return ext_inf(0u);
    }

    fpu_ext_t ln2 = rom_const(0x30u);
    fpu_ext_t kd = fp_round_int(ctx, fp_div(ctx, x, ln2, 0), 0u);
    int32_t k = (kd.cls == FPU_CLS_NORM && kd.exp >= 0 && kd.exp < 30)
              ? ((kd.sign ? -1 : 1) * (int32_t)(kd.mant >> (63 - kd.exp)))
              : 0;
    fpu_ext_t r = fp_sub(ctx, x, fp_mul(ctx, kd, ln2, 0), 0);
    fpu_ext_t one = rom_const(0x32u);
    fpu_ext_t term = one, sum = one;
    for (int32_t n = 1; n <= 20; n++) {
        term = fp_div(ctx, fp_mul(ctx, term, r, 0), ext_from_i32(n), 0);
        sum = fp_add(ctx, sum, term, 0);
        if (term.cls == FPU_CLS_ZERO || term.exp < -68)
            break;
    }
    if (sum.cls == FPU_CLS_NORM)
        sum = fp_scale(ctx, sum, ext_from_i32(k));
    if (sub_one)
        sum = fp_sub(ctx, sum, one, 0);
    ctx->fpcr = saved_fpcr;
    return ext_round(ctx, sum.sign, sum.exp, sum.mant, 0u, 0u, -1);
}

static void fp_sincos_core(usb9_fpu_ctx_t *ctx, fpu_ext_t x, fpu_ext_t *sin_out, fpu_ext_t *cos_out)
{
    if (x.cls == FPU_CLS_NAN) { *sin_out = x; *cos_out = x; return; }
    if (x.cls == FPU_CLS_INF) {
        fpsr_set_exc(ctx, FPSR_EXC_OPERR);
        *sin_out = ext_nan(0u, 0ULL); *cos_out = *sin_out;
        return;
    }
    if (x.cls == FPU_CLS_ZERO) {
        *sin_out = x; *cos_out = rom_const(0x32u);
        return;
    }

    uint32_t saved_fpcr = ctx->fpcr;
    ctx->fpcr = 0u;
    fpu_ext_t half_pi = rom_const(0x00u);
    half_pi.exp -= 1;

    fpu_ext_t qf = fp_round_int(ctx, fp_div(ctx, x, half_pi, 0), 0u);
    int64_t q = 0;
    if (qf.cls == FPU_CLS_NORM && qf.exp >= 0 && qf.exp < 62)
        q = (qf.sign ? -1 : 1) * (int64_t)(qf.mant >> (63 - qf.exp));
    int quad = (int)(q & 3);

    fpu_ext_t r = fp_sub(ctx, x, fp_mul(ctx, qf, half_pi, 0), 0);
    fpu_ext_t r2 = fp_mul(ctx, r, r, 0);

    /* Taylor sin(r) and cos(r) for |r| <= pi/4 */
    fpu_ext_t s_term = r, s_sum = r;
    fpu_ext_t c_term = rom_const(0x32u), c_sum = c_term;
    for (int32_t k = 1; k <= 12; k++) {
        c_term = fp_neg(fp_div(ctx, fp_mul(ctx, c_term, r2, 0), ext_from_i32((2 * k - 1) * (2 * k)), 0));
        c_sum = fp_add(ctx, c_sum, c_term, 0);
        s_term = fp_neg(fp_div(ctx, fp_mul(ctx, s_term, r2, 0), ext_from_i32((2 * k) * (2 * k + 1)), 0));
        s_sum = fp_add(ctx, s_sum, s_term, 0);
        if (s_term.exp < -70 && c_term.exp < -70)
            break;
    }

    fpu_ext_t rs, rc;
    switch (quad) {
    case 0: rs = s_sum; rc = c_sum; break;
    case 1: rs = c_sum; rc = fp_neg(s_sum); break;
    case 2: rs = fp_neg(s_sum); rc = fp_neg(c_sum); break;
    default: rs = fp_neg(c_sum); rc = s_sum; break;
    }
    ctx->fpcr = saved_fpcr;
    *sin_out = ext_round(ctx, rs.sign, rs.exp, rs.mant, 0u, 0u, -1);
    *cos_out = ext_round(ctx, rc.sign, rc.exp, rc.mant, 0u, 0u, -1);
}

static fpu_ext_t fp_atan(usb9_fpu_ctx_t *ctx, fpu_ext_t x)
{
    if (x.cls == FPU_CLS_NAN || x.cls == FPU_CLS_ZERO) return x;
    fpu_ext_t half_pi = rom_const(0x00u);
    half_pi.exp -= 1;
    if (x.cls == FPU_CLS_INF)
        return x.sign ? fp_neg(half_pi) : half_pi;

    uint32_t saved_fpcr = ctx->fpcr;
    ctx->fpcr = 0u;
    uint8_t neg = x.sign;
    x = fp_abs(x);
    fpu_ext_t one = rom_const(0x32u);
    uint8_t recip = 0u;
    if (cmp_mag(x, one) > 0) {
        x = fp_div(ctx, one, x, 0);
        recip = 1u;
    }

    /* Reduce to |y| <= tan(pi/12) (~0.268) via pi/6 identity */
    uint8_t shift6 = 0u;
    fpu_ext_t tan_pi12 = { 0x8930A2F4F66B4E5FULL, -2, 0u, FPU_CLS_NORM }; /* ~0.26794919 */
    if (cmp_mag(x, tan_pi12) > 0) {
        fpu_ext_t sqrt3 = { 0xDDB3D742C265539EULL, 0, 0u, FPU_CLS_NORM };
        x = fp_div(ctx, fp_sub(ctx, fp_mul(ctx, x, sqrt3, 0), one, 0),
                   fp_add(ctx, x, sqrt3, 0), 0);
        shift6 = 1u;
    }

    fpu_ext_t x2 = fp_mul(ctx, x, x, 0);
    fpu_ext_t term = x, sum = x;
    for (int32_t n = 3; n <= 29; n += 2) {
        term = fp_neg(fp_mul(ctx, term, x2, 0));
        sum = fp_add(ctx, sum, fp_div(ctx, term, ext_from_i32(n), 0), 0);
        if (term.exp < -70)
            break;
    }

    if (shift6) {
        fpu_ext_t pi6 = fp_div(ctx, rom_const(0x00u), ext_from_i32(6), 0);
        sum = fp_add(ctx, sum, pi6, 0);
    }
    if (recip)
        sum = fp_sub(ctx, half_pi, sum, 0);
    if (neg)
        sum = fp_neg(sum);
    ctx->fpcr = saved_fpcr;
    return ext_round(ctx, sum.sign, sum.exp, sum.mant, 0u, 0u, -1);
}

static fpu_ext_t eval_arith(usb9_fpu_ctx_t *ctx, uint8_t op, fpu_ext_t dst, fpu_ext_t src, uint8_t *write_dst)
{
    int8_t prec = -1;
    uint8_t base_op = (uint8_t)(op & 0x3Fu);
    if ((op & 0x40u) != 0u)
        prec = ((op & 0x04u) != 0u) ? 2 : 1; /* 68040 FS/FD opcodes */

    *write_dst = 1u;
    switch (base_op) {
    case 0x00u: /* FMOVE */
        return ext_round(ctx, src.sign, src.exp, src.mant, 0u, 0u, prec);
    case 0x01u: /* FINT */
        return fp_round_int(ctx, src, 0u);
    case 0x02u: { /* FSINH */
        if (src.cls == FPU_CLS_NAN || src.cls == FPU_CLS_ZERO || src.cls == FPU_CLS_INF)
            return src;
        fpu_ext_t e1 = fp_exp_core(ctx, src, 0u);
        fpu_ext_t e2 = fp_exp_core(ctx, fp_neg(src), 0u);
        fpu_ext_t d = fp_sub(ctx, e1, e2, 0);
        if (d.cls == FPU_CLS_NORM) d.exp--;
        return ext_round(ctx, d.sign, d.exp, d.mant, 0u, 0u, prec);
    }
    case 0x03u: /* FINTRZ */
        return fp_round_int(ctx, src, 1u);
    case 0x04u: /* FSQRT */
        return fp_sqrt(ctx, src);
    case 0x06u: /* FLOGNP1 */
        return fp_ln(ctx, fp_add(ctx, src, rom_const(0x32u), 0));
    case 0x08u: /* FETOXM1 */
        return fp_exp_core(ctx, src, 1u);
    case 0x09u: { /* FTANH */
        if (src.cls == FPU_CLS_NAN || src.cls == FPU_CLS_ZERO) return src;
        if (src.cls == FPU_CLS_INF) return src.sign ? fp_neg(rom_const(0x32u)) : rom_const(0x32u);
        fpu_ext_t e1 = fp_exp_core(ctx, src, 0u);
        fpu_ext_t e2 = fp_exp_core(ctx, fp_neg(src), 0u);
        return fp_div(ctx, fp_sub(ctx, e1, e2, 0), fp_add(ctx, e1, e2, 0), prec);
    }
    case 0x0Au: /* FATAN */
        return fp_atan(ctx, src);
    case 0x0Cu: { /* FASIN: atan(x / sqrt(1 - x^2)) */
        if (src.cls == FPU_CLS_NAN || src.cls == FPU_CLS_ZERO) return src;
        fpu_ext_t one = rom_const(0x32u);
        fpu_ext_t d = fp_sub(ctx, one, fp_mul(ctx, src, src, 0), 0);
        if (d.sign || d.cls == FPU_CLS_INF) {
            fpsr_set_exc(ctx, FPSR_EXC_OPERR);
            return ext_nan(0u, 0ULL);
        }
        if (d.cls == FPU_CLS_ZERO) {
            fpu_ext_t hp = rom_const(0x00u);
            hp.exp--;
            return src.sign ? fp_neg(hp) : hp;
        }
        return fp_atan(ctx, fp_div(ctx, src, fp_sqrt(ctx, d), prec));
    }
    case 0x0Du: { /* FATANH: 0.5 * ln((1+x)/(1-x)) */
        if (src.cls == FPU_CLS_NAN || src.cls == FPU_CLS_ZERO) return src;
        fpu_ext_t one = rom_const(0x32u);
        fpu_ext_t l = fp_ln(ctx, fp_div(ctx, fp_add(ctx, one, src, 0), fp_sub(ctx, one, src, 0), 0));
        if (l.cls == FPU_CLS_NORM) l.exp--;
        return l;
    }
    case 0x0Eu: { /* FSIN */
        fpu_ext_t s, c;
        fp_sincos_core(ctx, src, &s, &c);
        return s;
    }
    case 0x0Fu: { /* FTAN */
        fpu_ext_t s, c;
        fp_sincos_core(ctx, src, &s, &c);
        return fp_div(ctx, s, c, prec);
    }
    case 0x10u: /* FETOX */
        return fp_exp_core(ctx, src, 0u);
    case 0x11u: /* FTWOTOX: exp(x * ln2) */
        return fp_exp_core(ctx, fp_mul(ctx, src, rom_const(0x30u), 0), 0u);
    case 0x12u: /* FTENTOX: exp(x * ln10) */
        return fp_exp_core(ctx, fp_mul(ctx, src, rom_const(0x31u), 0), 0u);
    case 0x14u: /* FLOGN */
        return fp_ln(ctx, src);
    case 0x15u: /* FLOG10 */
        return fp_mul(ctx, fp_ln(ctx, src), rom_const(0x0Eu), prec);
    case 0x16u: /* FLOG2 */
        return fp_mul(ctx, fp_ln(ctx, src), rom_const(0x0Du), prec);
    case 0x18u: /* FABS */
        return ext_round(ctx, 0u, src.exp, src.mant, 0u, 0u, prec);
    case 0x19u: { /* FCOSH */
        if (src.cls == FPU_CLS_NAN) return src;
        if (src.cls == FPU_CLS_INF) return ext_inf(0u);
        fpu_ext_t e1 = fp_exp_core(ctx, src, 0u);
        fpu_ext_t e2 = fp_exp_core(ctx, fp_neg(src), 0u);
        fpu_ext_t s = fp_add(ctx, e1, e2, 0);
        if (s.cls == FPU_CLS_NORM) s.exp--;
        return ext_round(ctx, s.sign, s.exp, s.mant, 0u, 0u, prec);
    }
    case 0x1Au: /* FNEG */
        return fp_neg(src);
    case 0x1Cu: { /* FACOS: pi/2 - asin(x) */
        fpu_ext_t one = rom_const(0x32u);
        fpu_ext_t d = fp_sub(ctx, one, fp_mul(ctx, src, src, 0), 0);
        if (d.sign || d.cls == FPU_CLS_INF) {
            fpsr_set_exc(ctx, FPSR_EXC_OPERR);
            return ext_nan(0u, 0ULL);
        }
        fpu_ext_t hp = rom_const(0x00u);
        hp.exp--;
        fpu_ext_t as = (d.cls == FPU_CLS_ZERO) ? (src.sign ? fp_neg(hp) : hp)
                                               : fp_atan(ctx, fp_div(ctx, src, fp_sqrt(ctx, d), 0));
        return fp_sub(ctx, hp, as, prec);
    }
    case 0x1Du: { /* FCOS */
        fpu_ext_t s, c;
        fp_sincos_core(ctx, src, &s, &c);
        return c;
    }
    case 0x1Eu: /* FGETEXP */
        if (src.cls == FPU_CLS_NAN) return src;
        if (src.cls == FPU_CLS_INF) { fpsr_set_exc(ctx, FPSR_EXC_OPERR); return ext_nan(0u, 0ULL); }
        if (src.cls == FPU_CLS_ZERO) return ext_zero(src.sign);
        return ext_from_i32(src.exp);
    case 0x1Fu: /* FGETMAN */
        if (src.cls == FPU_CLS_NAN) return src;
        if (src.cls == FPU_CLS_INF) { fpsr_set_exc(ctx, FPSR_EXC_OPERR); return ext_nan(0u, 0ULL); }
        if (src.cls == FPU_CLS_ZERO) return ext_zero(src.sign);
        src.exp = 0;
        return src;
    case 0x20u: /* FDIV */
        return fp_div(ctx, dst, src, prec);
    case 0x21u: /* FMOD */
        return fp_rem_mod(ctx, dst, src, 0u);
    case 0x22u: /* FADD */
        return fp_add(ctx, dst, src, prec);
    case 0x23u: /* FMUL */
        return fp_mul(ctx, dst, src, prec);
    case 0x24u: /* FSGLDIV */
        return fp_div(ctx, dst, src, 1);
    case 0x25u: /* FREM */
        return fp_rem_mod(ctx, dst, src, 1u);
    case 0x26u: /* FSCALE */
        return fp_scale(ctx, dst, src);
    case 0x27u: /* FSGLMUL */
        return fp_mul(ctx, dst, src, 1);
    case 0x28u: /* FSUB */
        return fp_sub(ctx, dst, src, prec);
    case 0x38u: /* FCMP */
        *write_dst = 0u;
        return fp_cmp_set_cc(ctx, dst, src);
    case 0x3Au: /* FTST */
        *write_dst = 0u;
        update_fpcc(ctx, src);
        return dst;
    default:
        *write_dst = 0u;
        return dst;
    }
}

/* Effective address decoding */
typedef struct {
    uint8_t  is_reg;
    uint8_t  is_areg;
    uint8_t  reg;
    uint8_t  post_inc;
    uint8_t  pre_dec;
    uint32_t addr;
} ea_loc_t;

static int ea_decode(usb9_fpu_ctx_t *ctx, uint16_t ea_bits, uint32_t xfer_bytes,
                     uint32_t *cur_pc, ea_loc_t *loc)
{
    uint8_t mode = (uint8_t)((ea_bits >> 3) & 7u);
    uint8_t reg  = (uint8_t)(ea_bits & 7u);
    loc->is_reg   = 0u;
    loc->is_areg  = 0u;
    loc->reg      = reg;
    loc->post_inc = 0u;
    loc->pre_dec  = 0u;
    loc->addr     = 0u;

    uint32_t step = (xfer_bytes == 1u && reg == 7u) ? 2u : xfer_bytes;

    switch (mode) {
    case 0u: /* Dn */
        loc->is_reg = 1u;
        return 0;
    case 1u: /* An */
        loc->is_reg = 1u;
        loc->is_areg = 1u;
        return 0;
    case 2u: /* (An) */
        loc->addr = ctx->frame.a[reg];
        return 0;
    case 3u: /* (An)+ */
        loc->addr = ctx->frame.a[reg];
        loc->post_inc = 1u;
        ctx->frame.a[reg] += step;
        return 0;
    case 4u: /* -(An) */
        ctx->frame.a[reg] -= step;
        loc->addr = ctx->frame.a[reg];
        loc->pre_dec = 1u;
        return 0;
    case 5u: { /* (d16, An) */
        int32_t d16 = (int32_t)(int16_t)mem_r16(*cur_pc);
        *cur_pc += 2u;
        loc->addr = ctx->frame.a[reg] + (uint32_t)d16;
        return 0;
    }
    case 6u: /* (bd, An, Xn) brief or 68020 full */
    case 7u: {
        if (mode == 7u) {
            if (reg == 0u) {
                int32_t a16 = (int32_t)(int16_t)mem_r16(*cur_pc);
                *cur_pc += 2u;
                loc->addr = (uint32_t)a16;
                return 0;
            }
            if (reg == 1u) {
                loc->addr = mem_r32(*cur_pc);
                *cur_pc += 4u;
                return 0;
            }
            if (reg == 2u) {
                uint32_t base_pc = *cur_pc;
                int32_t d16 = (int32_t)(int16_t)mem_r16(*cur_pc);
                *cur_pc += 2u;
                loc->addr = base_pc + (uint32_t)d16;
                return 0;
            }
            if (reg == 4u) {
                loc->addr = *cur_pc;
                *cur_pc += (xfer_bytes == 1u) ? 2u : ((xfer_bytes + 1u) & ~1u);
                return 0;
            }
            if (reg != 3u)
                return -1;
        }
        uint32_t base = (mode == 7u) ? *cur_pc : ctx->frame.a[reg];
        uint16_t ext = mem_r16(*cur_pc);
        *cur_pc += 2u;
        uint8_t xis_a = (uint8_t)((ext >> 15) & 1u);
        uint8_t xreg  = (uint8_t)((ext >> 12) & 7u);
        uint8_t xlong = (uint8_t)((ext >> 11) & 1u);
        uint8_t xscale = (uint8_t)((ext >> 9) & 3u);
        uint32_t xval = xis_a ? ctx->frame.a[xreg] : ctx->frame.d[xreg];
        if (!xlong)
            xval = (uint32_t)(int32_t)(int16_t)(xval & 0xFFFFu);
        xval <<= xscale;

        if ((ext & 0x0100u) == 0u) {
            int32_t d8 = (int32_t)(int8_t)(ext & 0xFFu);
            loc->addr = base + (uint32_t)d8 + xval;
            return 0;
        }

        uint8_t bs    = (uint8_t)((ext >> 7) & 1u);
        uint8_t is    = (uint8_t)((ext >> 6) & 1u);
        uint8_t bd_sz = (uint8_t)((ext >> 4) & 3u);
        uint8_t iis   = (uint8_t)(ext & 7u);
        if (bs) base = 0u;
        if (is) xval = 0u;

        int32_t bd = 0;
        if (bd_sz == 2u) {
            bd = (int32_t)(int16_t)mem_r16(*cur_pc);
            *cur_pc += 2u;
        } else if (bd_sz == 3u) {
            bd = (int32_t)mem_r32(*cur_pc);
            *cur_pc += 4u;
        }

        if (iis == 0u) {
            loc->addr = base + (uint32_t)bd + xval;
            return 0;
        }
        uint32_t iaddr = ((iis & 4u) == 0u) ? (base + (uint32_t)bd + xval)
                                            : (base + (uint32_t)bd);
        uint32_t ptr = mem_r32(iaddr);
        if ((iis & 4u) != 0u)
            ptr += xval;
        uint8_t od_sz = (uint8_t)(iis & 3u);
        int32_t od = 0;
        if (od_sz == 2u) {
            od = (int32_t)(int16_t)mem_r16(*cur_pc);
            *cur_pc += 2u;
        } else if (od_sz == 3u) {
            od = (int32_t)mem_r32(*cur_pc);
            *cur_pc += 4u;
        }
        loc->addr = ptr + (uint32_t)od;
        return 0;
    }
    default:
        return -1;
    }
}

static uint32_t fmt_size(uint8_t fmt)
{
    switch (fmt & 7u) {
    case 0u: return 4u;  /* L */
    case 1u: return 4u;  /* S */
    case 2u: return 12u; /* X */
    case 3u: return 12u; /* P */
    case 4u: return 2u;  /* W */
    case 5u: return 8u;  /* D */
    case 6u: return 1u;  /* B */
    case 7u: return 12u; /* P dynamic */
    default: return 4u;
    }
}

static fpu_ext_t read_operand(usb9_fpu_ctx_t *ctx, const ea_loc_t *loc, uint8_t fmt, uint8_t is_imm)
{
    if (loc->is_reg) {
        uint32_t v = loc->is_areg ? ctx->frame.a[loc->reg] : ctx->frame.d[loc->reg];
        switch (fmt) {
        case 0u: return ext_from_i32((int32_t)v);
        case 1u: return decode_s(v);
        case 4u: return ext_from_i32((int32_t)(int16_t)(v & 0xFFFFu));
        case 6u: return ext_from_i32((int32_t)(int8_t)(v & 0xFFu));
        default: return ext_zero(0u);
        }
    }
    uint32_t a = loc->addr;
    switch (fmt) {
    case 0u: return ext_from_i32((int32_t)mem_r32(a));
    case 1u: return decode_s(mem_r32(a));
    case 2u: {
        uint16_t w0 = mem_r16(a);
        uint32_t hi = mem_r32(a + 4u);
        uint32_t lo = mem_r32(a + 8u);
        return decode_x(w0, hi, lo);
    }
    case 3u:
    case 7u:
        return decode_p(ctx, mem_r32(a), mem_r32(a + 4u), mem_r32(a + 8u));
    case 4u: return ext_from_i32((int32_t)(int16_t)mem_r16(a));
    case 5u: return decode_d(mem_r32(a), mem_r32(a + 4u));
    case 6u: {
        uint8_t b = is_imm ? (uint8_t)(mem_r16(a) & 0xFFu) : mem_r8(a);
        return ext_from_i32((int32_t)(int8_t)b);
    }
    default: return ext_zero(0u);
    }
}

static void write_operand(usb9_fpu_ctx_t *ctx, const ea_loc_t *loc, uint8_t fmt,
                          int8_t k_factor, fpu_ext_t val)
{
    if (loc->is_reg) {
        uint32_t *r = loc->is_areg ? &ctx->frame.a[loc->reg] : &ctx->frame.d[loc->reg];
        switch (fmt) {
        case 0u: *r = (uint32_t)ext_to_i32(ctx, val, (-2147483647 - 1), 2147483647, 0u); break;
        case 1u: *r = encode_s(ctx, val); break;
        case 4u: *r = (*r & 0xFFFF0000u) | (uint16_t)ext_to_i32(ctx, val, -32768, 32767, 0u); break;
        case 6u: *r = (*r & 0xFFFFFF00u) | (uint8_t)ext_to_i32(ctx, val, -128, 127, 0u); break;
        default: break;
        }
        return;
    }
    uint32_t a = loc->addr;
    switch (fmt) {
    case 0u: mem_w32(a, (uint32_t)ext_to_i32(ctx, val, (-2147483647 - 1), 2147483647, 0u)); break;
    case 1u: mem_w32(a, encode_s(ctx, val)); break;
    case 2u: {
        uint16_t w0 = 0u;
        uint32_t hi = 0u, lo = 0u;
        encode_x(val, &w0, &hi, &lo);
        mem_w16(a, w0);
        mem_w16(a + 2u, 0u);
        mem_w32(a + 4u, hi);
        mem_w32(a + 8u, lo);
        break;
    }
    case 3u:
    case 7u: {
        uint32_t w0 = 0u, w1 = 0u, w2 = 0u;
        encode_p(ctx, val, k_factor, &w0, &w1, &w2);
        mem_w32(a, w0);
        mem_w32(a + 4u, w1);
        mem_w32(a + 8u, w2);
        break;
    }
    case 4u: mem_w16(a, (uint16_t)ext_to_i32(ctx, val, -32768, 32767, 0u)); break;
    case 5u: {
        uint32_t hi = 0u, lo = 0u;
        encode_d(ctx, val, &hi, &lo);
        mem_w32(a, hi);
        mem_w32(a + 4u, lo);
        break;
    }
    case 6u: mem_w8(a, (uint8_t)ext_to_i32(ctx, val, -128, 127, 0u)); break;
    default: break;
    }
}

static uint8_t eval_cond(usb9_fpu_ctx_t *ctx, uint8_t cond)
{
    uint32_t f = ctx->fpsr;
    uint8_t n   = (uint8_t)((f & FPSR_N) != 0u);
    uint8_t z   = (uint8_t)((f & FPSR_Z) != 0u);
    uint8_t nan = (uint8_t)((f & FPSR_NAN) != 0u);
    if ((cond & 0x10u) != 0u && nan)
        fpsr_set_exc(ctx, FPSR_EXC_BSUN);

    switch (cond & 0x0Fu) {
    case 0x00u: return 0u;
    case 0x01u: return z;
    case 0x02u: return (uint8_t)(!(nan || z || n));
    case 0x03u: return (uint8_t)(z || !(nan || n));
    case 0x04u: return (uint8_t)(n && !(nan || z));
    case 0x05u: return (uint8_t)(z || (n && !nan));
    case 0x06u: return (uint8_t)(!(nan || z));
    case 0x07u: return (uint8_t)(!nan);
    case 0x08u: return nan;
    case 0x09u: return (uint8_t)(nan || z);
    case 0x0Au: return (uint8_t)(nan || !(n || z));
    case 0x0Bu: return (uint8_t)(nan || z || !n);
    case 0x0Cu: return (uint8_t)(nan || (n && !z));
    case 0x0Du: return (uint8_t)(nan || z || n);
    case 0x0Eu: return (uint8_t)(!z);
    default:    return 1u;
    }
}

static void fpu_reset_state(usb9_fpu_ctx_t *ctx)
{
    for (uint8_t i = 0u; i < 8u; i++)
        ctx->fp[i] = ext_zero(0u);
    ctx->fpcr = 0u;
    ctx->fpsr = 0u;
    ctx->fpiar = 0u;
    ctx->idle = 0u;
}

void usb9_fpu_init_ctx(usb9_fpu_ctx_t *ctx)
{
    fpu_reset_state(ctx);
    ctx->installed = 0u;
    ctx->orig_vec11 = 0u;
}

#ifndef HOST_UNIT_TEST
void usb9_fpu_install(usb9_fpu_ctx_t *ctx, void *tramp_fn)
{
    if (!ctx || !tramp_fn)
        return;
    usb9_fpu_init_ctx(ctx);
    uint32_t ctx_a = (uint32_t)(uintptr_t)ctx;
    uint32_t fn_a  = (uint32_t)(uintptr_t)tramp_fn;
    ctx->stub[0] = 0x2F3Cu; /* move.l #ctx, -(%sp) */
    ctx->stub[1] = (uint16_t)(ctx_a >> 16);
    ctx->stub[2] = (uint16_t)(ctx_a & 0xFFFFu);
    ctx->stub[3] = 0x4EF9u; /* jmp tramp_fn */
    ctx->stub[4] = (uint16_t)(fn_a >> 16);
    ctx->stub[5] = (uint16_t)(fn_a & 0xFFFFu);
    ctx->installed = 1u;
    usb9_fpu_ensure_vector(ctx);
}

void usb9_fpu_ensure_vector(usb9_fpu_ctx_t *ctx)
{
    if (!ctx || !ctx->installed)
        return;
    volatile uint32_t *vec11 = (volatile uint32_t *)(uintptr_t)(read_vbr() + 0x2Cu);
    uint32_t stub_a = (uint32_t)(uintptr_t)&ctx->stub[0];
    if (*vec11 != stub_a) {
        ctx->orig_vec11 = *vec11;
        *vec11 = stub_a;
    }
}

void usb9_fpu_uninstall(usb9_fpu_ctx_t *ctx)
{
    if (!ctx || !ctx->installed)
        return;
    volatile uint32_t *vec11 = (volatile uint32_t *)(uintptr_t)(read_vbr() + 0x2Cu);
    uint32_t stub_a = (uint32_t)(uintptr_t)&ctx->stub[0];
    if (*vec11 == stub_a && ctx->orig_vec11 != 0u)
        *vec11 = ctx->orig_vec11;
    ctx->installed = 0u;
}
#else
void usb9_fpu_install(usb9_fpu_ctx_t *ctx, void *tramp_fn) { (void)tramp_fn; usb9_fpu_init_ctx(ctx); }
void usb9_fpu_ensure_vector(usb9_fpu_ctx_t *ctx) { (void)ctx; }
void usb9_fpu_uninstall(usb9_fpu_ctx_t *ctx) { (void)ctx; }
#endif

int32_t usb9_fpu_emulate(usb9_fpu_ctx_t *ctx)
{
    uint32_t pc = ctx->frame.pc;
    uint16_t op1 = mem_r16(pc);
    if ((op1 & 0xFE00u) != 0xF200u)
        return -1;

    uint8_t type = (uint8_t)((op1 >> 6) & 7u);
    uint32_t cur_pc = pc + 2u;

    if (type == 0u) {
        uint16_t cmd = mem_r16(cur_pc);
        cur_pc += 2u;
        uint8_t grp = (uint8_t)((cmd >> 13) & 7u);

        if (grp == 0u || grp == 2u) {
            uint8_t dst_reg = (uint8_t)((cmd >> 7) & 7u);
            uint8_t op = (uint8_t)(cmd & 0x7Fu);
            fpu_ext_t src;
            ctx->fpiar = pc;
            ctx->idle = 1u;

            if (grp == 0u) {
                src = ctx->fp[(cmd >> 10) & 7u];
            } else {
                uint8_t sfmt = (uint8_t)((cmd >> 10) & 7u);
                if (sfmt == 7u && (op1 & 0x3Fu) == 0u) {
                    /* FMOVECR #ccc, FPn */
                    src = rom_const((uint8_t)(cmd & 0x7Fu));
                    op = 0u;
                } else {
                    ea_loc_t loc;
                    uint8_t is_imm = ((op1 & 0x3Fu) == 0x3Cu) ? 1u : 0u;
                    if (ea_decode(ctx, op1, fmt_size(sfmt), &cur_pc, &loc) != 0)
                        return -1;
                    src = read_operand(ctx, &loc, sfmt, is_imm);
                }
            }

            if ((op & 0x3Fu) >= 0x30u && (op & 0x3Fu) <= 0x37u) {
                /* FSINCOS */
                fpu_ext_t s, c;
                ctx->fpsr &= ~FPSR_EXC_MASK;
                fp_sincos_core(ctx, src, &s, &c);
                ctx->fp[cmd & 7u] = c;
                ctx->fp[dst_reg] = s;
                update_fpcc(ctx, s);
            } else {
                uint8_t wr = 1u;
                ctx->fpsr &= ~FPSR_EXC_MASK;
                fpu_ext_t res = eval_arith(ctx, op, ctx->fp[dst_reg], src, &wr);
                if (wr) {
                    ctx->fp[dst_reg] = res;
                    update_fpcc(ctx, res);
                }
            }
            ctx->frame.pc = cur_pc;
            return 0;
        }

        if (grp == 3u) { /* FMOVE FPm, <ea> */
            uint8_t dfmt = (uint8_t)((cmd >> 10) & 7u);
            uint8_t sreg = (uint8_t)((cmd >> 7) & 7u);
            int8_t k_factor = 0;
            if (dfmt == 3u) {
                uint8_t k7 = (uint8_t)(cmd & 0x7Fu);
                k_factor = (k7 & 0x40u) ? (int8_t)(k7 | 0x80u) : (int8_t)k7;
            } else if (dfmt == 7u) {
                uint8_t k7 = (uint8_t)(ctx->frame.d[(cmd >> 4) & 7u] & 0x7Fu);
                k_factor = (k7 & 0x40u) ? (int8_t)(k7 | 0x80u) : (int8_t)k7;
            }
            ea_loc_t loc;
            if (ea_decode(ctx, op1, fmt_size(dfmt), &cur_pc, &loc) != 0)
                return -1;
            ctx->fpiar = pc;
            ctx->idle = 1u;
            ctx->fpsr &= ~FPSR_EXC_MASK;
            write_operand(ctx, &loc, dfmt, k_factor, ctx->fp[sreg]);
            ctx->frame.pc = cur_pc;
            return 0;
        }

        if (grp == 4u || grp == 5u) { /* FMOVE / FMOVEM FPCR/FPSR/FPIAR */
            uint8_t dir = (grp == 5u) ? 1u : 0u; /* 1 = reg -> ea */
            uint8_t mask = (uint8_t)((cmd >> 10) & 7u);
            uint32_t cnt = ((mask & 4u) ? 1u : 0u) + ((mask & 2u) ? 1u : 0u) + ((mask & 1u) ? 1u : 0u);
            ctx->idle = 1u;
            if (cnt == 0u) {
                ctx->frame.pc = cur_pc;
                return 0;
            }
            ea_loc_t loc;
            if (ea_decode(ctx, op1, cnt * 4u, &cur_pc, &loc) != 0)
                return -1;
            if (loc.is_reg) {
                uint32_t *rp = loc.is_areg ? &ctx->frame.a[loc.reg] : &ctx->frame.d[loc.reg];
                if (dir) {
                    if (mask & 4u) *rp = ctx->fpcr;
                    else if (mask & 2u) *rp = ctx->fpsr;
                    else *rp = ctx->fpiar;
                } else {
                    if (mask & 4u) ctx->fpcr = *rp & 0x0000FFF0u;
                    else if (mask & 2u) ctx->fpsr = *rp & 0x0FFFFFF8u;
                    else ctx->fpiar = *rp;
                }
            } else {
                uint32_t a = loc.addr;
                if (dir) {
                    if (mask & 4u) { mem_w32(a, ctx->fpcr); a += 4u; }
                    if (mask & 2u) { mem_w32(a, ctx->fpsr); a += 4u; }
                    if (mask & 1u) { mem_w32(a, ctx->fpiar); }
                } else {
                    if (mask & 4u) { ctx->fpcr = mem_r32(a) & 0x0000FFF0u; a += 4u; }
                    if (mask & 2u) { ctx->fpsr = mem_r32(a) & 0x0FFFFFF8u; a += 4u; }
                    if (mask & 1u) { ctx->fpiar = mem_r32(a); }
                }
            }
            ctx->frame.pc = cur_pc;
            return 0;
        }

        if (grp == 6u || grp == 7u) { /* FMOVEM.X */
            uint8_t dir = (grp == 7u) ? 1u : 0u; /* 1 = regs -> ea */
            uint8_t mode_bits = (uint8_t)((cmd >> 11) & 3u);
            uint8_t mask = (mode_bits & 1u)
                         ? (uint8_t)(ctx->frame.d[(cmd >> 4) & 7u] & 0xFFu)
                         : (uint8_t)(cmd & 0xFFu);
            uint32_t cnt = 0u;
            for (uint8_t i = 0u; i < 8u; i++) {
                if (mask & (1u << i))
                    cnt++;
            }
            ctx->idle = 1u;
            if (cnt == 0u) {
                ctx->frame.pc = cur_pc;
                return 0;
            }
            ea_loc_t loc;
            if (ea_decode(ctx, op1, cnt * 12u, &cur_pc, &loc) != 0)
                return -1;
            if (loc.is_reg)
                return -1;

            uint32_t a = loc.addr;
            if (dir && ((mode_bits & 2u) == 0u)) {
                /* Pre-decrement mode: bit 0 = FP0 (highest reg saved first? No: bit 0 = FP0, so FP7..FP0 is high..low) */
                /* Wait: on -(An), ascending a writes from top-down; lowest address is FP0 (bit 0) -> ascending writes FP0..FP7 in reverse bit order?
                 * PRM Table 4-10: pre-dec reg list has bit 0 = FP0, bit 7 = FP7; lowest memory address gets lowest FP# in list!
                 * Since ea_decode subtracted cnt*12, a starts at lowest address: write lowest FP# at lowest address ascending!
                 */
                for (uint8_t r = 0u; r < 8u; r++) {
                    if (mask & (1u << r)) {
                        uint16_t w0 = 0u; uint32_t hi = 0u, lo = 0u;
                        encode_x(ctx->fp[r], &w0, &hi, &lo);
                        mem_w16(a, w0); mem_w16(a + 2u, 0u);
                        mem_w32(a + 4u, hi); mem_w32(a + 8u, lo);
                        a += 12u;
                    }
                }
            } else {
                /* Control/post-increment mode: bit 7 = FP0 .. bit 0 = FP7 */
                for (uint8_t b = 0u; b < 8u; b++) {
                    if (mask & (0x80u >> b)) {
                        if (dir) {
                            uint16_t w0 = 0u; uint32_t hi = 0u, lo = 0u;
                            encode_x(ctx->fp[b], &w0, &hi, &lo);
                            mem_w16(a, w0); mem_w16(a + 2u, 0u);
                            mem_w32(a + 4u, hi); mem_w32(a + 8u, lo);
                        } else {
                            uint16_t w0 = mem_r16(a);
                            uint32_t hi = mem_r32(a + 4u);
                            uint32_t lo = mem_r32(a + 8u);
                            ctx->fp[b] = decode_x(w0, hi, lo);
                        }
                        a += 12u;
                    }
                }
            }
            ctx->frame.pc = cur_pc;
            return 0;
        }
        return -1;
    }

    if (type == 1u) { /* FDBcc / FTRAPcc / FScc */
        uint16_t pred = mem_r16(cur_pc);
        cur_pc += 2u;
        uint8_t cond = (uint8_t)(pred & 0x3Fu);
        uint8_t mode = (uint8_t)((op1 >> 3) & 7u);
        uint8_t reg  = (uint8_t)(op1 & 7u);
        ctx->idle = 1u;

        if (mode == 1u) { /* FDBcc */
            int32_t disp = (int32_t)(int16_t)mem_r16(cur_pc);
            uint32_t disp_pc = cur_pc;
            cur_pc += 2u;
            if (!eval_cond(ctx, cond)) {
                int16_t cnt = (int16_t)((ctx->frame.d[reg] & 0xFFFFu) - 1u);
                ctx->frame.d[reg] = (ctx->frame.d[reg] & 0xFFFF0000u) | (uint16_t)cnt;
                if (cnt != -1)
                    cur_pc = disp_pc + (uint32_t)disp;
            }
            ctx->frame.pc = cur_pc;
            return 0;
        }
        if (mode == 7u && (reg == 2u || reg == 3u || reg == 4u)) { /* FTRAPcc */
            if (reg == 2u) cur_pc += 2u;
            else if (reg == 3u) cur_pc += 4u;
            ctx->frame.pc = cur_pc;
            return 0;
        }
        ea_loc_t loc;
        if (ea_decode(ctx, op1, 1u, &cur_pc, &loc) != 0)
            return -1;
        uint8_t bval = eval_cond(ctx, cond) ? 0xFFu : 0x00u;
        if (loc.is_reg) {
            uint32_t *rp = loc.is_areg ? &ctx->frame.a[loc.reg] : &ctx->frame.d[loc.reg];
            *rp = (*rp & 0xFFFFFF00u) | bval;
        } else {
            mem_w8(loc.addr, bval);
        }
        ctx->frame.pc = cur_pc;
        return 0;
    }

    if (type == 2u || type == 3u) { /* FBcc.W (2) / FBcc.L (3) */
        uint8_t cond = (uint8_t)(op1 & 0x3Fu);
        if (op1 == 0xF280u) {
            uint16_t disp = mem_r16(cur_pc);
            if (disp == 0u) {
                /* FNOP synchronizes/idles coprocessor state without failing */
                ctx->idle = 1u;
                ctx->frame.pc = cur_pc + 2u;
                return 0;
            }
        }
        int32_t disp;
        uint32_t base_pc = cur_pc;
        if (type == 2u) {
            disp = (int32_t)(int16_t)mem_r16(cur_pc);
            cur_pc += 2u;
        } else {
            disp = (int32_t)mem_r32(cur_pc);
            cur_pc += 4u;
        }
        ctx->idle = 1u;
        ctx->frame.pc = eval_cond(ctx, cond) ? (base_pc + (uint32_t)disp) : cur_pc;
        return 0;
    }

    if (type == 4u) { /* FSAVE <ea> */
        uint32_t fsz = ctx->idle ? 60u : 4u;
        ea_loc_t loc;
        if (ea_decode(ctx, op1, fsz, &cur_pc, &loc) != 0 || loc.is_reg)
            return -1;
        uint32_t a = loc.addr;
        if (!ctx->idle) {
            mem_w32(a, 0x00000000u);
        } else {
            mem_w32(a, 0x1F380000u); /* 68882 56-byte idle frame */
            for (uint32_t i = 4u; i < 60u; i += 4u)
                mem_w32(a + i, 0u);
        }
        ctx->frame.pc = cur_pc;
        return 0;
    }

    if (type == 5u) { /* FRESTORE <ea> */
        uint8_t mode = (uint8_t)((op1 >> 3) & 7u);
        uint8_t reg  = (uint8_t)(op1 & 7u);
        uint32_t addr;
        if (mode == 3u) { /* (An)+: read header first to know exact frame length */
            addr = ctx->frame.a[reg];
            uint32_t hdr = mem_r32(addr);
            uint32_t fsz = ((hdr >> 24) == 0u) ? 4u : (4u + ((hdr >> 16) & 0xFFu));
            ctx->frame.a[reg] += fsz;
            if ((hdr >> 24) == 0u)
                fpu_reset_state(ctx);
            else
                ctx->idle = 1u;
            ctx->frame.pc = cur_pc;
            return 0;
        }
        ea_loc_t loc;
        if (ea_decode(ctx, op1, 4u, &cur_pc, &loc) != 0 || loc.is_reg)
            return -1;
        uint32_t hdr = mem_r32(loc.addr);
        if ((hdr >> 24) == 0u)
            fpu_reset_state(ctx);
        else
            ctx->idle = 1u;
        ctx->frame.pc = cur_pc;
        return 0;
    }

    return -1;
}
