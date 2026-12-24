/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared IEEE-754 Extended-Precision & Slot $D Hardware Multiplier Math Core */

#include "fp_math.h"

#ifdef HOST_UNIT_TEST
extern void fpu_host_math_mul64(uint64_t a, uint64_t b, uint64_t *hi_out, uint64_t *lo_out);
extern void fpu_host_math_div64(uint64_t a, uint64_t b, uint64_t *q_out,
                                uint8_t *guard_out, uint8_t *sticky_out, uint8_t *shift_out);
extern void fpu_host_math_sqrt64(uint64_t x_hi, uint64_t *q_out,
                                 uint8_t *guard_out, uint8_t *sticky_out);

static inline uint8_t fp_hw_try_lock(fp_env_t *env)
{
    if (!env->hw_busy)
        return 1u;
    if (*env->hw_busy)
        return 0u;
    *env->hw_busy = 1u;
    return 1u;
}

static inline void fp_hw_unlock(fp_env_t *env)
{
    if (env->hw_busy)
        *env->hw_busy = 0u;
}

static inline void fp_hw_mul64(const fp_env_t *env, uint64_t a, uint64_t b,
                               uint64_t *hi_out, uint64_t *lo_out)
{
    (void)env;
    fpu_host_math_mul64(a, b, hi_out, lo_out);
}

static inline void fp_hw_div64(const fp_env_t *env, uint64_t a, uint64_t b,
                               uint64_t *q_out, uint8_t *guard_out,
                               uint8_t *sticky_out, uint8_t *shift_out)
{
    (void)env;
    fpu_host_math_div64(a, b, q_out, guard_out, sticky_out, shift_out);
}

static inline void fp_hw_sqrt64(const fp_env_t *env, uint64_t x_hi, uint64_t *q_out,
                                uint8_t *guard_out, uint8_t *sticky_out)
{
    (void)env;
    fpu_host_math_sqrt64(x_hi, q_out, guard_out, sticky_out);
}
#else
static inline uint8_t fp_hw_try_lock(fp_env_t *env)
{
    if (!env->hw_busy)
        return 1u;
    uint8_t ok;
    __asm__ volatile (
        "tas (%1)\n\t"
        "spl %0\n\t"
        : "=d"(ok)
        : "a"(env->hw_busy)
        : "cc", "memory"
    );
    return ok != 0u;
}

static inline void fp_hw_unlock(fp_env_t *env)
{
    if (env->hw_busy) {
        __asm__ volatile ("" ::: "memory");
        *env->hw_busy = 0u;
    }
}

static inline uint32_t fp_hw_base(const fp_env_t *env)
{
    if ((*(volatile uint8_t *)0x0CB2u) != 0u)
        return env->hw_base_32;
    return env->hw_base_24;
}

static uint32_t fp_hw_wait(uint32_t base)
{
    uint32_t st;
    do {
        st = *(volatile uint32_t *)(uintptr_t)(base + FP_HW_STATUS);
    } while ((st & FP_STAT_BUSY) != 0u);
    return st;
}

static void fp_hw_mul64(const fp_env_t *env, uint64_t a, uint64_t b,
                        uint64_t *hi_out, uint64_t *lo_out)
{
    uint32_t base = fp_hw_base(env);
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_A_HI) = (uint32_t)(a >> 32);
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_A_LO) = (uint32_t)a;
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_B_HI) = (uint32_t)(b >> 32);
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_B_LO) = (uint32_t)b;
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_CMD)  = FP_CMD_MUL64;
    __asm__ volatile ("" ::: "memory");
    uint32_t r3 = *(volatile uint32_t *)(uintptr_t)(base + FP_HW_RES3);
    uint32_t r2 = *(volatile uint32_t *)(uintptr_t)(base + FP_HW_RES2);
    uint32_t r1 = *(volatile uint32_t *)(uintptr_t)(base + FP_HW_RES1);
    uint32_t r0 = ((r1 & 0x3FFFFFFFu) == 0u)
                ? *(volatile uint32_t *)(uintptr_t)(base + FP_HW_RES0)
                : 0u;
    *hi_out = ((uint64_t)r3 << 32) | (uint64_t)r2;
    *lo_out = ((uint64_t)r1 << 32) | (uint64_t)r0;
}

static void fp_hw_div64(const fp_env_t *env, uint64_t a, uint64_t b,
                        uint64_t *q_out, uint8_t *guard_out,
                        uint8_t *sticky_out, uint8_t *shift_out)
{
    uint32_t base = fp_hw_base(env);
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_A_HI) = (uint32_t)(a >> 32);
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_A_LO) = (uint32_t)a;
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_B_HI) = (uint32_t)(b >> 32);
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_B_LO) = (uint32_t)b;
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_CMD)  = FP_CMD_DIV64;
    uint32_t st = fp_hw_wait(base);
    uint32_t r3 = *(volatile uint32_t *)(uintptr_t)(base + FP_HW_RES3);
    uint32_t r2 = *(volatile uint32_t *)(uintptr_t)(base + FP_HW_RES2);
    *q_out      = ((uint64_t)r3 << 32) | (uint64_t)r2;
    *guard_out  = (uint8_t)((st & FP_STAT_GUARD) != 0u);
    *sticky_out = (uint8_t)((st & FP_STAT_STICKY) != 0u);
    *shift_out  = (uint8_t)((st & FP_STAT_DIV_SHIFT) != 0u);
}

static void fp_hw_sqrt64(const fp_env_t *env, uint64_t x_hi, uint64_t *q_out,
                         uint8_t *guard_out, uint8_t *sticky_out)
{
    uint32_t base = fp_hw_base(env);
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_A_HI) = (uint32_t)(x_hi >> 32);
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_A_LO) = (uint32_t)x_hi;
    *(volatile uint32_t *)(uintptr_t)(base + FP_HW_CMD)  = FP_CMD_SQRT64;
    uint32_t st = fp_hw_wait(base);
    uint32_t r3 = *(volatile uint32_t *)(uintptr_t)(base + FP_HW_RES3);
    uint32_t r2 = *(volatile uint32_t *)(uintptr_t)(base + FP_HW_RES2);
    *q_out      = ((uint64_t)r3 << 32) | (uint64_t)r2;
    *guard_out  = (uint8_t)((st & FP_STAT_GUARD) != 0u);
    *sticky_out = (uint8_t)((st & FP_STAT_STICKY) != 0u);
}
#endif

uint32_t fp_clz64(uint64_t x)
{
#if defined(__m68k__) && !defined(HOST_UNIT_TEST)
    uint32_t hi = (uint32_t)(x >> 32);
    uint32_t n;
    if (hi != 0u) {
        __asm__ ("bfffo %1{#0:#32}, %0" : "=d"(n) : "d"(hi));
        return n;
    }
    uint32_t lo = (uint32_t)x;
    if (lo != 0u) {
        __asm__ ("bfffo %1{#0:#32}, %0" : "=d"(n) : "d"(lo));
        return n + 32u;
    }
    return 64u;
#else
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
#endif
}

uint64_t fp_shl64(uint64_t v, uint32_t s)
{
    if (s == 0u)
        return v;
    if (s >= 64u)
        return 0ULL;
    uint32_t hi = (uint32_t)(v >> 32);
    uint32_t lo = (uint32_t)v;
    if (s >= 32u) {
        uint32_t k = s - 32u;
        return ((uint64_t)(k ? (lo << k) : lo)) << 32;
    }
    uint32_t rhi = (hi << s) | (lo >> (32u - s));
    uint32_t rlo = lo << s;
    return ((uint64_t)rhi << 32) | (uint64_t)rlo;
}

uint64_t fp_shr64(uint64_t v, uint32_t s)
{
    if (s == 0u)
        return v;
    if (s >= 64u)
        return 0ULL;
    uint32_t hi = (uint32_t)(v >> 32);
    uint32_t lo = (uint32_t)v;
    if (s >= 32u) {
        uint32_t k = s - 32u;
        return (uint64_t)(k ? (hi >> k) : hi);
    }
    uint32_t rlo = (lo >> s) | (hi << (32u - s));
    uint32_t rhi = hi >> s;
    return ((uint64_t)rhi << 32) | (uint64_t)rlo;
}

void fp_ext_make_raw(fp_ext_t *out, uint8_t sign, int32_t exp, uint64_t mant)
{
    if (mant == 0ULL) {
        fp_set_zero(out, sign);
        return;
    }
    uint32_t lz = fp_clz64(mant);
    mant = fp_shl64(mant, lz);
    exp -= (int32_t)lz;
    if (exp >= 16384) {
        fp_set_inf(out, sign);
        return;
    }
    if (exp < -16383 - 63) {
        fp_set_zero(out, sign);
        return;
    }
    out->mant = mant;
    out->exp  = exp;
    out->sign = sign;
    out->cls  = FP_CLS_NORM;
}

void fp_ext_from_i32(fp_ext_t *out, int32_t v)
{
    if (v == 0) {
        fp_set_zero(out, 0u);
        return;
    }
    uint8_t sign = (v < 0) ? 1u : 0u;
    uint32_t mag = (v < 0) ? (uint32_t)(-(uint64_t)(int64_t)v) : (uint32_t)v;
    uint64_t m = (uint64_t)mag << 32;
    uint32_t lz = fp_clz64(m);
    out->mant = fp_shl64(m, lz);
    out->exp  = 31 - (int32_t)lz;
    out->sign = sign;
    out->cls  = FP_CLS_NORM;
}

void fp_ext_from_i64(fp_ext_t *out, int64_t v)
{
    if (v == 0) {
        fp_set_zero(out, 0u);
        return;
    }
    uint8_t sign = (v < 0) ? 1u : 0u;
    uint64_t mag = (v < 0) ? (0ULL - (uint64_t)v) : (uint64_t)v;
    uint32_t lz = fp_clz64(mag);
    out->mant = fp_shl64(mag, lz);
    out->exp  = 63 - (int32_t)lz;
    out->sign = sign;
    out->cls  = FP_CLS_NORM;
}

int fp_round_inc(uint8_t rnd, uint8_t sign, uint8_t lsb, uint8_t guard, uint8_t sticky)
{
    if (!guard && !sticky)
        return 0;
    switch (rnd & 3u) {
    case FP_RND_RN:
        return (guard && (sticky || lsb)) ? 1 : 0;
    case FP_RND_RZ:
        return 0;
    case FP_RND_RM:
        return sign ? 1 : 0;
    default:
        return sign ? 0 : 1;
    }
}

int fp_cmp_mag(const fp_ext_t *a, const fp_ext_t *b)
{
    if (a->exp != b->exp)
        return (a->exp > b->exp) ? 1 : -1;
    if (a->mant != b->mant)
        return (a->mant > b->mant) ? 1 : -1;
    return 0;
}

void fp_ext_round(fp_env_t *env, fp_ext_t *out, uint8_t sign, int32_t exp,
                  uint64_t mant, uint8_t guard, uint8_t sticky, int8_t prec_ovr)
{
    if (mant == 0ULL) {
        fp_set_zero(out, sign);
        return;
    }

    uint32_t lz = fp_clz64(mant);
    if (lz > 0u) {
        mant = fp_shl64(mant, lz);
        if (lz == 1u && guard) {
            mant |= 1ULL;
            guard = 0u;
        }
        exp -= (int32_t)lz;
    }

    uint8_t prec = (prec_ovr >= 0) ? (uint8_t)prec_ovr : (uint8_t)(env->prec & 3u);
    uint8_t rnd  = (uint8_t)(env->rnd & 3u);
    uint32_t drop_bits = (prec == FP_PREC_SGL) ? 40u : (prec == FP_PREC_DBL) ? 11u : 0u;
    int32_t  min_exp   = (prec == FP_PREC_SGL) ? -126 : (prec == FP_PREC_DBL) ? -1022 : -16382;
    int32_t  max_exp   = (prec == FP_PREC_SGL) ? 127  : (prec == FP_PREC_DBL) ? 1023  : 16383;

    if (exp < min_exp) {
        int32_t shift = min_exp - exp;
        if (shift > 64) {
            sticky |= (mant != 0ULL || guard != 0u) ? 1u : 0u;
            guard = 0u;
            mant = 0ULL;
            exp = min_exp;
        } else if (shift == 64) {
            uint8_t new_g = (uint8_t)(mant >> 63);
            uint8_t new_s = guard | sticky | (((mant << 1) != 0ULL) ? 1u : 0u);
            mant = 0ULL;
            guard = new_g;
            sticky = new_s;
            exp = min_exp;
        } else {
            uint32_t sh = (uint32_t)shift;
            uint64_t lost = fp_shl64(mant, 64u - sh);
            uint8_t new_g = (uint8_t)(fp_shr64(mant, sh - 1u) & 1ULL);
            uint8_t new_s = guard | sticky | (((lost << 1) != 0ULL) ? 1u : 0u);
            mant = fp_shr64(mant, sh);
            guard = new_g;
            sticky = new_s;
            exp = min_exp;
        }
        if (guard || sticky)
            env->exc |= FP_EXC_UNFL | FP_EXC_INEX;
    }

    if (drop_bits > 0u) {
        uint64_t mask = (1ULL << drop_bits) - 1ULL;
        uint64_t low = mant & mask;
        uint8_t g2 = (uint8_t)((low >> (drop_bits - 1u)) & 1ULL);
        uint8_t s2 = guard | sticky | (((low & (mask >> 1)) != 0ULL) ? 1u : 0u);
        mant &= ~mask;
        uint8_t lsb = (uint8_t)((mant >> drop_bits) & 1ULL);
        if (g2 || s2)
            env->exc |= FP_EXC_INEX;
        if (fp_round_inc(rnd, sign, lsb, g2, s2)) {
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
            env->exc |= FP_EXC_INEX;
        if (fp_round_inc(rnd, sign, (uint8_t)(mant & 1ULL), guard, sticky)) {
            if (mant == 0xFFFFFFFFFFFFFFFFULL) {
                mant = 0x8000000000000000ULL;
                exp++;
            } else {
                mant++;
            }
        }
    }

    if (mant == 0ULL) {
        fp_set_zero(out, sign);
        return;
    }

    if (exp > max_exp) {
        env->exc |= FP_EXC_OVFL | FP_EXC_INEX;
        if (rnd == FP_RND_RZ || (rnd == FP_RND_RM && !sign) || (rnd == FP_RND_RP && sign)) {
            out->mant = (drop_bits > 0u) ? (~((1ULL << drop_bits) - 1ULL)) : 0xFFFFFFFFFFFFFFFFULL;
            out->exp  = max_exp;
            out->sign = sign;
            out->cls  = FP_CLS_NORM;
            return;
        }
        fp_set_inf(out, sign);
        return;
    }

    if ((mant >> 63) == 0ULL) {
        uint32_t slz = fp_clz64(mant);
        mant = fp_shl64(mant, slz);
        exp -= (int32_t)slz;
    }

    out->mant = mant;
    out->exp  = exp;
    out->sign = sign;
    out->cls  = FP_CLS_NORM;
}

void fp_decode_s(fp_ext_t *out, uint32_t v)
{
    uint8_t sign = (uint8_t)(v >> 31);
    uint32_t exp = (v >> 23) & 0xFFu;
    uint32_t frac = v & 0x7FFFFFu;
    if (exp == 0xFFu) {
        if (frac) fp_set_nan(out, sign, (uint64_t)frac << 40);
        else      fp_set_inf(out, sign);
        return;
    }
    if (exp == 0u) {
        if (frac == 0u) fp_set_zero(out, sign);
        else            fp_ext_make_raw(out, sign, -126, (uint64_t)frac << 40);
        return;
    }
    out->mant = 0x8000000000000000ULL | ((uint64_t)frac << 40);
    out->exp  = (int32_t)exp - 127;
    out->sign = sign;
    out->cls  = FP_CLS_NORM;
}

uint32_t fp_encode_s(fp_env_t *env, const fp_ext_t *vin)
{
    fp_ext_t v = *vin;
    if (v.cls == FP_CLS_NAN)
        return ((uint32_t)v.sign << 31) | 0x7FC00000u | (uint32_t)((v.mant >> 40) & 0x3FFFFFu);
    if (v.cls == FP_CLS_INF)
        return ((uint32_t)v.sign << 31) | 0x7F800000u;
    if (v.cls == FP_CLS_ZERO)
        return ((uint32_t)v.sign << 31);

    fp_ext_round(env, &v, v.sign, v.exp, v.mant, 0u, 0u, FP_PREC_SGL);
    if (v.cls == FP_CLS_INF)
        return ((uint32_t)v.sign << 31) | 0x7F800000u;
    if (v.cls == FP_CLS_ZERO)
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

void fp_decode_d(fp_ext_t *out, uint32_t hi, uint32_t lo)
{
    uint64_t u = ((uint64_t)hi << 32) | lo;
    uint8_t sign = (uint8_t)(u >> 63);
    uint32_t exp = (uint32_t)((u >> 52) & 0x7FFu);
    uint64_t frac = u & 0x000FFFFFFFFFFFFFULL;
    if (exp == 0x7FFu) {
        if (frac) fp_set_nan(out, sign, frac << 11);
        else      fp_set_inf(out, sign);
        return;
    }
    if (exp == 0u) {
        if (frac == 0ULL) fp_set_zero(out, sign);
        else              fp_ext_make_raw(out, sign, -1022, frac << 11);
        return;
    }
    out->mant = 0x8000000000000000ULL | (frac << 11);
    out->exp  = (int32_t)exp - 1023;
    out->sign = sign;
    out->cls  = FP_CLS_NORM;
}

void fp_encode_d(fp_env_t *env, const fp_ext_t *vin, uint32_t *hi_out, uint32_t *lo_out)
{
    fp_ext_t v = *vin;
    uint64_t u;
    if (v.cls == FP_CLS_NAN) {
        u = ((uint64_t)v.sign << 63) | 0x7FF8000000000000ULL | ((v.mant >> 11) & 0x0007FFFFFFFFFFFFULL);
    } else if (v.cls == FP_CLS_INF) {
        u = ((uint64_t)v.sign << 63) | 0x7FF0000000000000ULL;
    } else if (v.cls == FP_CLS_ZERO) {
        u = ((uint64_t)v.sign << 63);
    } else {
        fp_ext_round(env, &v, v.sign, v.exp, v.mant, 0u, 0u, FP_PREC_DBL);
        if (v.cls == FP_CLS_INF) {
            u = ((uint64_t)v.sign << 63) | 0x7FF0000000000000ULL;
        } else if (v.cls == FP_CLS_ZERO) {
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

void fp_decode_x80(fp_ext_t *out, uint16_t w0, uint32_t hi, uint32_t lo)
{
    uint8_t sign = (uint8_t)(w0 >> 15);
    uint32_t exp = w0 & 0x7FFFu;
    uint64_t mant = ((uint64_t)hi << 32) | lo;
    if (exp == 0x7FFFu) {
        if ((mant & 0x7FFFFFFFFFFFFFFFULL) == 0ULL) fp_set_inf(out, sign);
        else                                        fp_set_nan(out, sign, mant);
        return;
    }
    if (mant == 0ULL) {
        fp_set_zero(out, sign);
        return;
    }
    int32_t e = (exp == 0u) ? -16382 : ((int32_t)exp - 16383);
    fp_ext_make_raw(out, sign, e, mant);
}

void fp_encode_x80(const fp_ext_t *v, uint16_t *w0_out, uint32_t *hi_out, uint32_t *lo_out)
{
    if (v->cls == FP_CLS_NAN) {
        *w0_out = (uint16_t)(((uint16_t)v->sign << 15) | 0x7FFFu);
        *hi_out = (uint32_t)(v->mant >> 32) | 0x40000000u;
        *lo_out = (uint32_t)v->mant;
        return;
    }
    if (v->cls == FP_CLS_INF) {
        *w0_out = (uint16_t)(((uint16_t)v->sign << 15) | 0x7FFFu);
        *hi_out = 0x80000000u;
        *lo_out = 0u;
        return;
    }
    if (v->cls == FP_CLS_ZERO) {
        *w0_out = (uint16_t)((uint16_t)v->sign << 15);
        *hi_out = 0u;
        *lo_out = 0u;
        return;
    }
    if (v->exp < -16382) {
        int32_t sh = -16382 - v->exp;
        uint64_t m = (sh >= 64) ? 0ULL : fp_shr64(v->mant, (uint32_t)sh);
        *w0_out = (uint16_t)((uint16_t)v->sign << 15);
        *hi_out = (uint32_t)(m >> 32);
        *lo_out = (uint32_t)m;
        return;
    }
    if (v->exp > 16383) {
        *w0_out = (uint16_t)(((uint16_t)v->sign << 15) | 0x7FFFu);
        *hi_out = 0x80000000u;
        *lo_out = 0u;
        return;
    }
    *w0_out = (uint16_t)(((uint16_t)v->sign << 15) | (uint16_t)(v->exp + 16383));
    *hi_out = (uint32_t)(v->mant >> 32);
    *lo_out = (uint32_t)v->mant;
}

void fp_add(fp_env_t *env, fp_ext_t *out,
            const fp_ext_t *ap, const fp_ext_t *bp, int8_t prec_ovr)
{
    fp_ext_t a = *ap, b = *bp;
    if (a.cls == FP_CLS_NAN) { *out = a; return; }
    if (b.cls == FP_CLS_NAN) { *out = b; return; }
    if (a.cls == FP_CLS_INF) {
        if (b.cls == FP_CLS_INF && a.sign != b.sign) {
            env->exc |= FP_EXC_INVAL;
            fp_set_nan(out, 0u, 0ULL);
            return;
        }
        *out = a;
        return;
    }
    if (b.cls == FP_CLS_INF) { *out = b; return; }
    if (a.cls == FP_CLS_ZERO) {
        if (b.cls == FP_CLS_ZERO) {
            uint8_t s = (a.sign == b.sign) ? a.sign : ((env->rnd == FP_RND_RM) ? 1u : 0u);
            fp_set_zero(out, s);
            return;
        }
        *out = b;
        return;
    }
    if (b.cls == FP_CLS_ZERO) { *out = a; return; }

    if (a.exp < b.exp || (a.exp == b.exp && a.mant < b.mant)) {
        fp_ext_t t = a; a = b; b = t;
    }

    int32_t diff = a.exp - b.exp;
    uint64_t bm = b.mant;
    uint8_t guard = 0u, sticky = 0u;
    if (diff > 64) {
        sticky = 1u;
        bm = 0ULL;
    } else if (diff == 64) {
        guard = (uint8_t)(bm >> 63);
        sticky = ((bm << 1) != 0ULL) ? 1u : 0u;
        bm = 0ULL;
    } else if (diff > 0) {
        uint32_t d = (uint32_t)diff;
        uint64_t lost = fp_shl64(bm, 64u - d);
        guard = (uint8_t)(fp_shr64(bm, d - 1u) & 1ULL);
        sticky = ((lost << 1) != 0ULL) ? 1u : 0u;
        bm = fp_shr64(bm, d);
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
        fp_ext_round(env, out, a.sign, exp, sum, guard, sticky, prec_ovr);
    } else {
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
            fp_set_zero(out, (env->rnd == FP_RND_RM) ? 1u : 0u);
            return;
        }
        int32_t exp = a.exp;
        if ((res >> 63) == 0ULL) {
            uint64_t extra = ((uint64_t)new_g << 1) | (uint64_t)new_s;
            if (res == 0ULL) {
                if (extra == 0ULL) {
                    fp_set_zero(out, 0u);
                    return;
                }
                res = extra << 62;
                new_g = 0u;
                new_s = 0u;
                extra = 0ULL;
                exp -= 64;
            }
            uint32_t lz = fp_clz64(res);
            res = fp_shl64(res, lz);
            if (lz == 1u) {
                res |= (uint64_t)new_g;
                new_g = new_s;
                new_s = 0u;
            } else if (lz >= 2u) {
                res |= fp_shl64(extra, lz - 2u);
                new_g = 0u;
                new_s = 0u;
            }
            exp -= (int32_t)lz;
        }
        fp_ext_round(env, out, a.sign, exp, res, new_g, new_s, prec_ovr);
    }
}

void fp_sub(fp_env_t *env, fp_ext_t *out,
            const fp_ext_t *a, const fp_ext_t *b, int8_t prec_ovr)
{
    if (b->cls == FP_CLS_NAN) { *out = *b; return; }
    fp_ext_t nb;
    fp_neg(&nb, b);
    fp_add(env, out, a, &nb, prec_ovr);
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

void fp_mul(fp_env_t *env, fp_ext_t *out,
            const fp_ext_t *a, const fp_ext_t *b, int8_t prec_ovr)
{
    if (a->cls == FP_CLS_NAN) { *out = *a; return; }
    if (b->cls == FP_CLS_NAN) { *out = *b; return; }
    uint8_t sign = a->sign ^ b->sign;
    if ((a->cls == FP_CLS_INF && b->cls == FP_CLS_ZERO) ||
        (a->cls == FP_CLS_ZERO && b->cls == FP_CLS_INF)) {
        env->exc |= FP_EXC_INVAL;
        fp_set_nan(out, 0u, 0ULL);
        return;
    }
    if (a->cls == FP_CLS_INF || b->cls == FP_CLS_INF) { fp_set_inf(out, sign); return; }
    if (a->cls == FP_CLS_ZERO || b->cls == FP_CLS_ZERO) { fp_set_zero(out, sign); return; }

    uint64_t hi = 0ULL, lo = 0ULL;
    if (env->hw_enabled && fp_hw_try_lock(env)) {
        fp_hw_mul64(env, a->mant, b->mant, &hi, &lo);
        if (env->hw_mul_cnt)
            (*env->hw_mul_cnt)++;
        fp_hw_unlock(env);
    } else {
        mul64x64_128(a->mant, b->mant, &hi, &lo);
    }
    int32_t exp = a->exp + b->exp + 1;
    if ((hi >> 63) == 0ULL) {
        hi = (hi << 1) | (lo >> 63);
        lo <<= 1;
        exp--;
    }
    uint8_t guard  = (uint8_t)(lo >> 63);
    uint8_t sticky = ((lo << 1) != 0ULL) ? 1u : 0u;
    fp_ext_round(env, out, sign, exp, hi, guard, sticky, prec_ovr);
}

void fp_div(fp_env_t *env, fp_ext_t *out,
            const fp_ext_t *a, const fp_ext_t *b, int8_t prec_ovr)
{
    if (a->cls == FP_CLS_NAN) { *out = *a; return; }
    if (b->cls == FP_CLS_NAN) { *out = *b; return; }
    uint8_t sign = a->sign ^ b->sign;
    if ((a->cls == FP_CLS_ZERO && b->cls == FP_CLS_ZERO) ||
        (a->cls == FP_CLS_INF && b->cls == FP_CLS_INF)) {
        env->exc |= FP_EXC_INVAL;
        fp_set_nan(out, 0u, 0ULL);
        return;
    }
    if (b->cls == FP_CLS_ZERO) {
        env->exc |= FP_EXC_DZ;
        fp_set_inf(out, sign);
        return;
    }
    if (a->cls == FP_CLS_ZERO || b->cls == FP_CLS_INF) { fp_set_zero(out, sign); return; }
    if (a->cls == FP_CLS_INF) { fp_set_inf(out, sign); return; }

    int32_t exp = a->exp - b->exp;
    uint64_t q = 0ULL;
    uint8_t guard = 0u, sticky = 0u;

    if (env->hw_enabled && fp_hw_try_lock(env)) {
        uint8_t shift = 0u;
        fp_hw_div64(env, a->mant, b->mant, &q, &guard, &sticky, &shift);
        if (env->hw_div_cnt)
            (*env->hw_div_cnt)++;
        fp_hw_unlock(env);
        exp -= (int32_t)shift;
        fp_ext_round(env, out, sign, exp, q, guard, sticky, prec_ovr);
        return;
    }

    uint64_t div = b->mant;
    uint64_t r_lo, r_hi;
    if (a->mant < div) {
        r_hi = a->mant >> 63;
        r_lo = a->mant << 1;
        exp--;
    } else {
        r_hi = 0ULL;
        r_lo = a->mant;
    }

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
    guard = (r_hi != 0ULL || r_lo >= div) ? 1u : 0u;
    if (guard) {
        uint64_t borrow = (r_lo < div) ? 1ULL : 0ULL;
        r_lo -= div;
        r_hi -= borrow;
    }
    sticky = (r_hi != 0ULL || r_lo != 0ULL) ? 1u : 0u;
    fp_ext_round(env, out, sign, exp, q, guard, sticky, prec_ovr);
}

void fp_sqrt(fp_env_t *env, fp_ext_t *out, const fp_ext_t *a)
{
    if (a->cls == FP_CLS_NAN || a->cls == FP_CLS_ZERO) { *out = *a; return; }
    if (a->sign) {
        env->exc |= FP_EXC_INVAL;
        fp_set_nan(out, 0u, 0ULL);
        return;
    }
    if (a->cls == FP_CLS_INF) { *out = *a; return; }

    int32_t exp = a->exp;
    uint64_t x_hi = a->mant;
    if (exp & 1) {
        exp--;
    } else {
        x_hi >>= 1;
    }
    exp >>= 1;

    uint64_t q = 0ULL;
    if (env->hw_enabled && fp_hw_try_lock(env)) {
        uint8_t guard = 0u, sticky = 0u;
        fp_hw_sqrt64(env, x_hi, &q, &guard, &sticky);
        if (env->hw_sqrt_cnt)
            (*env->hw_sqrt_cnt)++;
        fp_hw_unlock(env);
        fp_ext_round(env, out, 0u, exp, q, guard, sticky, -1);
        return;
    }

    uint64_t r_hi = 0ULL, r_lo = 0ULL;
    uint64_t rem_hi = 0ULL, rem_lo = 0ULL;
    uint64_t in_hi = x_hi, in_lo = 0ULL;
    for (int i = 0; i < 65; i++) {
        rem_hi = (rem_hi << 2) | (rem_lo >> 62);
        rem_lo = (rem_lo << 2) | (in_hi >> 62);
        in_hi  = (in_hi << 2)  | (in_lo >> 62);
        in_lo <<= 2;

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
            fp_ext_round(env, out, 0u, exp, q, guard, sticky, -1);
            return;
        }
    }
    fp_set_zero(out, 0u);
}

void fp_round_int(fp_env_t *env, fp_ext_t *out, const fp_ext_t *a, uint8_t force_rz)
{
    if (a->cls != FP_CLS_NORM || a->exp >= 63) {
        *out = *a;
        return;
    }

    uint8_t rnd = force_rz ? FP_RND_RZ : (uint8_t)(env->rnd & 3u);
    if (a->exp < 0) {
        uint8_t g = (a->exp == -1) ? 1u : 0u;
        uint8_t s = (a->exp < -1) ? 1u : (((a->mant & 0x7FFFFFFFFFFFFFFFULL) != 0ULL) ? 1u : 0u);
        uint8_t sign = a->sign;
        env->exc |= FP_EXC_INEX;
        if (fp_round_inc(rnd, sign, 0u, g, s)) {
            out->mant = 0x8000000000000000ULL;
            out->exp  = 0;
            out->sign = sign;
            out->cls  = FP_CLS_NORM;
            return;
        }
        fp_set_zero(out, sign);
        return;
    }

    uint32_t frac_bits = (uint32_t)(63 - a->exp);
    uint64_t mask = (1ULL << frac_bits) - 1ULL;
    uint64_t frac = a->mant & mask;
    if (frac == 0ULL) {
        *out = *a;
        return;
    }

    env->exc |= FP_EXC_INEX;
    uint64_t m = a->mant & ~mask;
    uint8_t lsb = (uint8_t)((m >> frac_bits) & 1ULL);
    uint8_t g = (uint8_t)((frac >> (frac_bits - 1u)) & 1ULL);
    uint8_t s = ((frac & (mask >> 1)) != 0ULL) ? 1u : 0u;
    int32_t exp = a->exp;
    uint8_t sign = a->sign;
    if (fp_round_inc(rnd, sign, lsb, g, s)) {
        uint64_t inc = 1ULL << frac_bits;
        if (m > ~inc) {
            m = 0x8000000000000000ULL;
            exp++;
        } else {
            m += inc;
        }
    }
    out->mant = m;
    out->exp  = exp;
    out->sign = sign;
    out->cls  = FP_CLS_NORM;
}

int32_t fp_ext_to_i32(fp_env_t *env, const fp_ext_t *a,
                      int32_t min_v, int32_t max_v, uint8_t force_rz)
{
    if (a->cls == FP_CLS_NAN || a->cls == FP_CLS_INF) {
        env->exc |= FP_EXC_INVAL;
        return a->sign ? min_v : max_v;
    }
    if (a->cls == FP_CLS_ZERO)
        return 0;

    fp_ext_t ir;
    fp_round_int(env, &ir, a, force_rz);
    if (ir.cls == FP_CLS_ZERO)
        return 0;
    if (ir.exp > 31) {
        env->exc |= FP_EXC_INVAL;
        return ir.sign ? min_v : max_v;
    }
    uint64_t mag = ir.mant >> (63 - ir.exp);
    int64_t val = ir.sign ? -(int64_t)mag : (int64_t)mag;
    if (val < (int64_t)min_v || val > (int64_t)max_v) {
        env->exc |= FP_EXC_INVAL;
        return ir.sign ? min_v : max_v;
    }
    return (int32_t)val;
}

int64_t fp_ext_to_i64(fp_env_t *env, const fp_ext_t *a, uint8_t *invalid_out)
{
    if (invalid_out)
        *invalid_out = 0u;
    if (a->cls == FP_CLS_NAN || a->cls == FP_CLS_INF) {
        env->exc |= FP_EXC_INVAL;
        if (invalid_out)
            *invalid_out = 1u;
        return (int64_t)0x8000000000000000ULL;
    }
    if (a->cls == FP_CLS_ZERO)
        return 0;

    fp_ext_t ir;
    fp_round_int(env, &ir, a, 0u);
    if (ir.cls == FP_CLS_ZERO)
        return 0;
    if (ir.exp > 62) {
        env->exc |= FP_EXC_INVAL;
        if (invalid_out)
            *invalid_out = 1u;
        return (int64_t)0x8000000000000000ULL;
    }
    uint64_t mag = ir.mant >> (63 - ir.exp);
    return ir.sign ? -(int64_t)mag : (int64_t)mag;
}

void fp_rem_mod(fp_env_t *env, fp_ext_t *out,
                const fp_ext_t *a, const fp_ext_t *b, uint8_t is_ieee)
{
    if (a->cls == FP_CLS_NAN) { *out = *a; return; }
    if (b->cls == FP_CLS_NAN) { *out = *b; return; }
    if (a->cls == FP_CLS_INF || b->cls == FP_CLS_ZERO) {
        env->exc |= FP_EXC_INVAL;
        fp_set_nan(out, 0u, 0ULL);
        return;
    }
    if (a->cls == FP_CLS_ZERO || b->cls == FP_CLS_INF) {
        env->quot_sign = a->sign ^ b->sign;
        env->quot_mag  = 0u;
        *out = *a;
        return;
    }

    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    fp_ext_t qf, qi, prod, r;
    fp_div(env, &qf, a, b, FP_PREC_EXT);
    fp_round_int(env, &qi, &qf, is_ieee ? 0u : 1u);
    fp_mul(env, &prod, &qi, b, FP_PREC_EXT);
    fp_sub(env, &r, a, &prod, FP_PREC_EXT);

    env->rnd  = saved_rnd;
    env->prec = saved_prec;

    if (r.cls == FP_CLS_ZERO)
        r.sign = a->sign;

    uint8_t qmag = 0u;
    if (qi.cls == FP_CLS_NORM && qi.exp >= 0 && qi.exp < 64)
        qmag = (uint8_t)((qi.mant >> (63 - qi.exp)) & 0x7Fu);
    env->quot_sign = a->sign ^ b->sign;
    env->quot_mag  = qmag;
    *out = r;
}

void fp_scale(fp_env_t *env, fp_ext_t *out, const fp_ext_t *dst, const fp_ext_t *src)
{
    if (dst->cls == FP_CLS_NAN) { *out = *dst; return; }
    if (src->cls == FP_CLS_NAN) { *out = *src; return; }
    if (src->cls == FP_CLS_INF) {
        env->exc |= FP_EXC_INVAL;
        fp_set_nan(out, 0u, 0ULL);
        return;
    }
    if (dst->cls == FP_CLS_ZERO || dst->cls == FP_CLS_INF || src->cls == FP_CLS_ZERO) {
        *out = *dst;
        return;
    }

    int32_t k = fp_ext_to_i32(env, src, -32768, 32767, 1u);
    if (dst->exp + k > 16383) {
        env->exc |= FP_EXC_OVFL | FP_EXC_INEX;
        fp_set_inf(out, dst->sign);
        return;
    }
    if (dst->exp + k < -16382 - 63) {
        env->exc |= FP_EXC_UNFL | FP_EXC_INEX;
        fp_set_zero(out, dst->sign);
        return;
    }
    fp_ext_round(env, out, dst->sign, dst->exp + k, dst->mant, 0u, 0u, -1);
}

void fp_rom_const(fp_ext_t *out, uint8_t idx)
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
        fp_decode_x80(out, tbl[0].w0, tbl[0].hi, tbl[0].lo);
    else if (idx >= 0x0Bu && idx <= 0x0Fu)
        fp_decode_x80(out, tbl[idx - 0x0Au].w0, tbl[idx - 0x0Au].hi, tbl[idx - 0x0Au].lo);
    else if (idx >= 0x30u && idx <= 0x3Fu)
        fp_decode_x80(out, tbl[idx - 0x30u + 6u].w0, tbl[idx - 0x30u + 6u].hi, tbl[idx - 0x30u + 6u].lo);
    else
        fp_set_zero(out, 0u);
}

__attribute__((noinline, optimize("Os"))) void fp_pow10_int(fp_env_t *env, fp_ext_t *out, int32_t e)
{
    fp_ext_t one, c;
    fp_rom_const(&one, 0x32u);
    fp_rom_const(out, 0x32u);
    uint8_t neg = 0u;
    uint32_t ue;
    if (e < 0) {
        neg = 1u;
        ue = (uint32_t)(-e);
    } else {
        ue = (uint32_t)e;
    }
    if (ue > 4950u) {
        if (neg) fp_set_zero(out, 0u);
        else     fp_set_inf(out, 0u);
        return;
    }

    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    for (uint8_t bit = 0u; bit < 13u && ue != 0u; bit++) {
        if (ue & 1u) {
            fp_rom_const(&c, (uint8_t)(0x33u + bit));
            fp_mul(env, out, out, &c, FP_PREC_EXT);
        }
        ue >>= 1;
    }
    if (neg)
        fp_div(env, out, &one, out, FP_PREC_EXT);

    env->rnd  = saved_rnd;
    env->prec = saved_prec;
}

__attribute__((noinline, optimize("Os"))) void fp_decode_packed(fp_env_t *env, fp_ext_t *out,
                                                              uint32_t w0, uint32_t w1, uint32_t w2)
{
    uint8_t sm = (uint8_t)((w0 >> 31) & 1u);
    uint8_t se = (uint8_t)((w0 >> 30) & 1u);
    if (((w0 >> 28) & 3u) == 3u) {
        if ((w0 & 0x000Fu) != 0u || w1 != 0u || w2 != 0u)
            fp_set_nan(out, sm, ((uint64_t)w1 << 32) | w2);
        else
            fp_set_inf(out, sm);
        return;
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
    if (mant10 == 0ULL) {
        fp_set_zero(out, sm);
        return;
    }

    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;
    fp_ext_t val, scale;
    fp_ext_make_raw(&val, sm, 63, mant10);
    fp_pow10_int(env, &scale, dexp - 16);
    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    fp_mul(env, out, &val, &scale, -1);
}

__attribute__((noinline, optimize("Os"))) void fp_encode_packed(fp_env_t *env, const fp_ext_t *v,
                                                              int8_t k_factor, uint32_t *w0,
                                                              uint32_t *w1, uint32_t *w2)
{
    uint32_t sm = ((uint32_t)v->sign) << 31;
    if (v->cls == FP_CLS_ZERO) {
        *w0 = sm; *w1 = 0u; *w2 = 0u;
        return;
    }
    if (v->cls == FP_CLS_INF) {
        *w0 = sm | 0x3FFF0000u; *w1 = 0u; *w2 = 0u;
        return;
    }
    if (v->cls == FP_CLS_NAN) {
        *w0 = sm | 0x3FFF0000u | 0x000Fu;
        *w1 = (uint32_t)(v->mant >> 32) | 0x40000000u;
        *w2 = (uint32_t)v->mant;
        return;
    }

    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;
    fp_ext_t av, p10, p10_1, scaled, rscaled;
    fp_abs(&av, v);
    int32_t dexp = (av.exp * 30103) / 100000;
    fp_pow10_int(env, &p10, dexp);
    if (p10.cls == FP_CLS_NORM && fp_cmp_mag(&av, &p10) < 0) {
        dexp--;
    } else {
        fp_pow10_int(env, &p10_1, dexp + 1);
        if (p10_1.cls == FP_CLS_NORM && fp_cmp_mag(&av, &p10_1) >= 0)
            dexp++;
    }

    int32_t digits = (k_factor > 0) ? ((k_factor <= 17) ? k_factor : 17)
                                    : (dexp + 1 - k_factor);
    if (digits < 1) digits = 1;
    if (digits > 17) digits = 17;

    fp_pow10_int(env, &p10, (digits - 1) - dexp);
    fp_mul(env, &scaled, &av, &p10, FP_PREC_EXT);
    fp_round_int(env, &rscaled, &scaled, 0u);
    uint64_t val = (rscaled.cls == FP_CLS_NORM && rscaled.exp >= 0 && rscaled.exp < 64)
                 ? (rscaled.mant >> (63 - rscaled.exp))
                 : 0ULL;
    for (int i = digits; i < 17; i++)
        val *= 10ULL;

    if (val >= 100000000000000000ULL) {
        val /= 10ULL;
        dexp++;
    }
    env->rnd  = saved_rnd;
    env->prec = saved_prec;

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

typedef struct __attribute__((packed)) {
    uint64_t mant;
    int16_t  exp;
} fp_const_t;

static inline void fp_from_const(fp_ext_t *o, const fp_const_t *c)
{
    o->mant = c->mant;
    o->exp  = c->exp;
    o->sign = 0u;
    o->cls  = FP_CLS_NORM;
}

static const fp_const_t k_inv_odd[14] = {
    { 0xAAAAAAAAAAAAAAABULL, -2 }, /* 1/3 */
    { 0xCCCCCCCCCCCCCCCDULL, -3 }, /* 1/5 */
    { 0x9249249249249249ULL, -3 }, /* 1/7 */
    { 0xE38E38E38E38E38EULL, -4 }, /* 1/9 */
    { 0xBA2E8BA2E8BA2E8CULL, -4 }, /* 1/11 */
    { 0x9D89D89D89D89D8AULL, -4 }, /* 1/13 */
    { 0x8888888888888889ULL, -4 }, /* 1/15 */
    { 0xF0F0F0F0F0F0F0F1ULL, -5 }, /* 1/17 */
    { 0xD79435E50D79435EULL, -5 }, /* 1/19 */
    { 0xC30C30C30C30C30CULL, -5 }, /* 1/21 */
    { 0xB21642C8590B2164ULL, -5 }, /* 1/23 */
    { 0xA3D70A3D70A3D70AULL, -5 }, /* 1/25 */
    { 0x97B425ED097B425FULL, -5 }, /* 1/27 */
    { 0x8D3DCB08D3DCB08DULL, -5 }, /* 1/29 */
};

static const fp_const_t k_inv_int[23] = {
    { 0x8000000000000000ULL, -1 }, /* 1/2 */
    { 0xAAAAAAAAAAAAAAABULL, -2 }, /* 1/3 */
    { 0x8000000000000000ULL, -2 }, /* 1/4 */
    { 0xCCCCCCCCCCCCCCCDULL, -3 }, /* 1/5 */
    { 0xAAAAAAAAAAAAAAABULL, -3 }, /* 1/6 */
    { 0x9249249249249249ULL, -3 }, /* 1/7 */
    { 0x8000000000000000ULL, -3 }, /* 1/8 */
    { 0xE38E38E38E38E38EULL, -4 }, /* 1/9 */
    { 0xCCCCCCCCCCCCCCCDULL, -4 }, /* 1/10 */
    { 0xBA2E8BA2E8BA2E8CULL, -4 }, /* 1/11 */
    { 0xAAAAAAAAAAAAAAABULL, -4 }, /* 1/12 */
    { 0x9D89D89D89D89D8AULL, -4 }, /* 1/13 */
    { 0x9249249249249249ULL, -4 }, /* 1/14 */
    { 0x8888888888888889ULL, -4 }, /* 1/15 */
    { 0x8000000000000000ULL, -4 }, /* 1/16 */
    { 0xF0F0F0F0F0F0F0F1ULL, -5 }, /* 1/17 */
    { 0xE38E38E38E38E38EULL, -5 }, /* 1/18 */
    { 0xD79435E50D79435EULL, -5 }, /* 1/19 */
    { 0xCCCCCCCCCCCCCCCDULL, -5 }, /* 1/20 */
    { 0xC30C30C30C30C30CULL, -5 }, /* 1/21 */
    { 0xBA2E8BA2E8BA2E8CULL, -5 }, /* 1/22 */
    { 0xB21642C8590B2164ULL, -5 }, /* 1/23 */
    { 0xAAAAAAAAAAAAAAABULL, -5 }, /* 1/24 */
};

void fp_ln(fp_env_t *env, fp_ext_t *out, const fp_ext_t *xin)
{
    if (xin->cls == FP_CLS_NAN) { *out = *xin; return; }
    if (xin->cls == FP_CLS_ZERO) { env->exc |= FP_EXC_DZ; fp_set_inf(out, 1u); return; }
    if (xin->sign) { env->exc |= FP_EXC_INVAL; fp_set_nan(out, 0u, 0ULL); return; }
    if (xin->cls == FP_CLS_INF) { *out = *xin; return; }

    if (xin->exp == 0 && xin->mant == 0x8000000000000000ULL) {
        fp_set_zero(out, 0u);
        return;
    }

    fp_ext_t x = *xin;
    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    int32_t k = x.exp;
    x.exp = 0;
    fp_ext_t sqrt2 = { 0xB504F333F9DE6484ULL, 0, 0u, FP_CLS_NORM, {0u, 0u} };
    if (fp_cmp_mag(&x, &sqrt2) > 0) {
        x.exp = -1;
        k++;
    }
    fp_ext_t one, num, den, u, u2, inv, sum, tmp, nv, ln2;
    fp_rom_const(&one, 0x32u);
    fp_sub(env, &num, &x, &one, FP_PREC_EXT);
    fp_add(env, &den, &x, &one, FP_PREC_EXT);
    fp_div(env, &u, &num, &den, FP_PREC_EXT);
    fp_mul(env, &u2, &u, &u, FP_PREC_EXT);
    /* Horner: u * (1 + u2 * (1/3 + u2 * (1/5 + ... + u2 * 1/23))) */
    fp_from_const(&sum, &k_inv_odd[10]);
    for (int32_t i = 9; i >= 0; i--) {
        fp_mul(env, &tmp, &sum, &u2, FP_PREC_EXT);
        fp_from_const(&inv, &k_inv_odd[i]);
        fp_add(env, &sum, &tmp, &inv, FP_PREC_EXT);
    }
    fp_mul(env, &tmp, &sum, &u2, FP_PREC_EXT);
    fp_add(env, &sum, &tmp, &one, FP_PREC_EXT);
    fp_mul(env, &sum, &u, &sum, FP_PREC_EXT);
    sum.exp += 1; /* * 2 */
    if (k != 0) {
        fp_ext_from_i32(&nv, k);
        fp_rom_const(&ln2, 0x30u);
        fp_mul(env, &tmp, &nv, &ln2, FP_PREC_EXT);
        fp_add(env, &sum, &sum, &tmp, FP_PREC_EXT);
    }
    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    fp_ext_round(env, out, sum.sign, sum.exp, sum.mant, 0u, 0u, -1);
}

void fp_ln1p(fp_env_t *env, fp_ext_t *out, const fp_ext_t *xin)
{
    if (xin->cls == FP_CLS_NAN || xin->cls == FP_CLS_ZERO) { *out = *xin; return; }
    if (xin->cls == FP_CLS_INF) {
        if (xin->sign) { env->exc |= FP_EXC_INVAL; fp_set_nan(out, 0u, 0ULL); }
        else           *out = *xin;
        return;
    }
    if (xin->sign) {
        if (xin->exp > 0 || (xin->exp == 0 && xin->mant > 0x8000000000000000ULL)) {
            env->exc |= FP_EXC_INVAL;
            fp_set_nan(out, 0u, 0ULL);
            return;
        }
        if (xin->exp == 0 && xin->mant == 0x8000000000000000ULL) {
            env->exc |= FP_EXC_DZ;
            fp_set_inf(out, 1u);
            return;
        }
    }

    if (xin->exp < -4) {
        uint8_t saved_rnd  = env->rnd;
        uint8_t saved_prec = env->prec;
        env->rnd  = FP_RND_RN;
        env->prec = FP_PREC_EXT;

        fp_ext_t term = *xin, sum = *xin, tmp, inv;
        for (int32_t n = 2; n <= 24; n++) {
            fp_mul(env, &term, &term, xin, FP_PREC_EXT);
            fp_neg(&term, &term);
            fp_from_const(&inv, &k_inv_int[n - 2]);
            fp_mul(env, &tmp, &term, &inv, FP_PREC_EXT);
            fp_add(env, &sum, &sum, &tmp, FP_PREC_EXT);
            if (term.cls == FP_CLS_ZERO || term.exp < -70)
                break;
        }
        env->rnd  = saved_rnd;
        env->prec = saved_prec;
        env->exc |= FP_EXC_INEX;
        fp_ext_round(env, out, sum.sign, sum.exp, sum.mant, 0u, 0u, -1);
        return;
    }

    fp_ext_t one, xp1;
    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;
    fp_rom_const(&one, 0x32u);
    fp_add(env, &xp1, &one, xin, FP_PREC_EXT);
    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    fp_ln(env, out, &xp1);
}

void fp_log2(fp_env_t *env, fp_ext_t *out, const fp_ext_t *xin)
{
    if (xin->cls == FP_CLS_NAN) { *out = *xin; return; }
    if (xin->cls == FP_CLS_ZERO) { env->exc |= FP_EXC_DZ; fp_set_inf(out, 1u); return; }
    if (xin->sign) { env->exc |= FP_EXC_INVAL; fp_set_nan(out, 0u, 0ULL); return; }
    if (xin->cls == FP_CLS_INF) { *out = *xin; return; }
    if (xin->mant == 0x8000000000000000ULL) {
        fp_ext_from_i32(out, xin->exp);
        return;
    }

    fp_ext_t lnx, log2e;
    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;
    fp_ln(env, &lnx, xin);
    fp_rom_const(&log2e, 0x0Du);
    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    fp_mul(env, out, &lnx, &log2e, -1);
}

void fp_log21p(fp_env_t *env, fp_ext_t *out, const fp_ext_t *xin)
{
    fp_ext_t lnx, log2e;
    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;
    fp_ln1p(env, &lnx, xin);
    if (lnx.cls != FP_CLS_NORM) {
        env->rnd  = saved_rnd;
        env->prec = saved_prec;
        *out = lnx;
        return;
    }
    fp_rom_const(&log2e, 0x0Du);
    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    fp_mul(env, out, &lnx, &log2e, -1);
}

void fp_exp_core(fp_env_t *env, fp_ext_t *out, const fp_ext_t *x, uint8_t sub_one)
{
    if (x->cls == FP_CLS_NAN) { *out = *x; return; }
    if (x->cls == FP_CLS_ZERO) {
        if (sub_one) fp_set_zero(out, x->sign);
        else         fp_rom_const(out, 0x32u);
        return;
    }
    if (x->cls == FP_CLS_INF) {
        if (x->sign) {
            if (sub_one) { fp_rom_const(out, 0x32u); fp_neg(out, out); }
            else         fp_set_zero(out, 0u);
        } else {
            *out = *x;
        }
        return;
    }

    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    fp_ext_t term, sum, nv, tmp, inv;
    if (sub_one && x->exp < -4) {
        term = *x;
        sum = *x;
        for (int32_t n = 2; n <= 20; n++) {
            fp_mul(env, &tmp, &term, x, FP_PREC_EXT);
            fp_from_const(&inv, &k_inv_int[n - 2]);
            fp_mul(env, &term, &tmp, &inv, FP_PREC_EXT);
            fp_add(env, &sum, &sum, &term, FP_PREC_EXT);
            if (term.cls == FP_CLS_ZERO || term.exp < -70)
                break;
        }
        env->rnd  = saved_rnd;
        env->prec = saved_prec;
        env->exc |= FP_EXC_INEX;
        fp_ext_round(env, out, sum.sign, sum.exp, sum.mant, 0u, 0u, -1);
        return;
    }

    if (x->exp > 15) {
        env->rnd  = saved_rnd;
        env->prec = saved_prec;
        if (x->sign) {
            env->exc |= FP_EXC_UNFL | FP_EXC_INEX;
            if (sub_one) { fp_rom_const(out, 0x32u); fp_neg(out, out); }
            else         fp_set_zero(out, 0u);
        } else {
            env->exc |= FP_EXC_OVFL | FP_EXC_INEX;
            fp_set_inf(out, 0u);
        }
        return;
    }

    fp_ext_t ln2, log2e, qd, kd, r, one;
    fp_rom_const(&ln2, 0x30u);
    fp_rom_const(&log2e, 0x0Du);
    fp_mul(env, &qd, x, &log2e, FP_PREC_EXT);
    fp_round_int(env, &kd, &qd, 0u);
    int32_t k = (kd.cls == FP_CLS_NORM && kd.exp >= 0 && kd.exp < 30)
              ? ((kd.sign ? -1 : 1) * (int32_t)(kd.mant >> (63 - kd.exp)))
              : 0;
    fp_mul(env, &tmp, &kd, &ln2, FP_PREC_EXT);
    fp_sub(env, &r, x, &tmp, FP_PREC_EXT);
    fp_rom_const(&one, 0x32u);
    sum = one;
    term = r;
    fp_add(env, &sum, &sum, &term, FP_PREC_EXT);
    if (term.cls != FP_CLS_ZERO && term.exp >= -68) {
        for (int32_t n = 2; n <= 20; n++) {
            fp_mul(env, &tmp, &term, &r, FP_PREC_EXT);
            fp_from_const(&inv, &k_inv_int[n - 2]);
            fp_mul(env, &term, &tmp, &inv, FP_PREC_EXT);
            fp_add(env, &sum, &sum, &term, FP_PREC_EXT);
            if (term.cls == FP_CLS_ZERO || term.exp < -68)
                break;
        }
    }
    if (sum.cls == FP_CLS_NORM) {
        fp_ext_from_i32(&nv, k);
        fp_scale(env, &sum, &sum, &nv);
    }
    if (sub_one)
        fp_sub(env, &sum, &sum, &one, FP_PREC_EXT);
    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    fp_ext_round(env, out, sum.sign, sum.exp, sum.mant, 0u, 0u, -1);
}

void fp_exp2_core(fp_env_t *env, fp_ext_t *out, const fp_ext_t *x, uint8_t sub_one)
{
    if (x->cls == FP_CLS_NAN) { *out = *x; return; }
    if (x->cls == FP_CLS_ZERO) {
        if (sub_one) fp_set_zero(out, x->sign);
        else         fp_rom_const(out, 0x32u);
        return;
    }
    if (x->cls == FP_CLS_INF) {
        if (x->sign) {
            if (sub_one) { fp_rom_const(out, 0x32u); fp_neg(out, out); }
            else         fp_set_zero(out, 0u);
        } else {
            *out = *x;
        }
        return;
    }

    fp_ext_t ln2, scaled;
    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    if (!sub_one && x->exp >= 0 && x->exp <= 14) {
        uint64_t mask = (x->exp < 63) ? ((1ULL << (63 - x->exp)) - 1ULL) : 0ULL;
        if ((x->mant & mask) == 0ULL) {
            int32_t k = (int32_t)(x->mant >> (63 - x->exp));
            if (x->sign) k = -k;
            fp_ext_t one, kv;
            fp_rom_const(&one, 0x32u);
            fp_ext_from_i32(&kv, k);
            env->rnd  = saved_rnd;
            env->prec = saved_prec;
            fp_scale(env, out, &one, &kv);
            return;
        }
    }

    fp_rom_const(&ln2, 0x30u);
    fp_mul(env, &scaled, x, &ln2, FP_PREC_EXT);
    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    fp_exp_core(env, out, &scaled, sub_one);
}

void fp_sincos_core(fp_env_t *env, const fp_ext_t *x,
                    fp_ext_t *sin_out, fp_ext_t *cos_out)
{
    if (x->cls == FP_CLS_NAN) {
        if (sin_out) *sin_out = *x;
        if (cos_out) *cos_out = *x;
        return;
    }
    if (x->cls == FP_CLS_INF) {
        fp_ext_t nval;
        env->exc |= FP_EXC_INVAL;
        fp_set_nan(&nval, 0u, 0ULL);
        if (sin_out) *sin_out = nval;
        if (cos_out) *cos_out = nval;
        return;
    }
    if (x->cls == FP_CLS_ZERO) {
        if (sin_out) *sin_out = *x;
        if (cos_out) fp_rom_const(cos_out, 0x32u);
        return;
    }

    static const struct { uint64_t mant; int16_t exp; } k_inv_cos_step[12] = {
        { 0x8000000000000000ULL,  -1 }, /* 1/2 */
        { 0xAAAAAAAAAAAAAAABULL,  -4 }, /* 1/12 */
        { 0x8888888888888889ULL,  -5 }, /* 1/30 */
        { 0x9249249249249249ULL,  -6 }, /* 1/56 */
        { 0xB60B60B60B60B60BULL,  -7 }, /* 1/90 */
        { 0xF83E0F83E0F83E10ULL,  -8 }, /* 1/132 */
        { 0xB40B40B40B40B40BULL,  -8 }, /* 1/182 */
        { 0x8888888888888889ULL,  -8 }, /* 1/240 */
        { 0xD62B80D62B80D62CULL,  -9 }, /* 1/306 */
        { 0xAC7691840AC76918ULL,  -9 }, /* 1/380 */
        { 0x8DDA520237694809ULL,  -9 }, /* 1/462 */
        { 0xED7303B5CC0ED730ULL, -10 }, /* 1/552 */
    };
    static const struct { uint64_t mant; int16_t exp; } k_inv_sin_step[12] = {
        { 0xAAAAAAAAAAAAAAABULL,  -3 }, /* 1/6 */
        { 0xCCCCCCCCCCCCCCCDULL,  -5 }, /* 1/20 */
        { 0xC30C30C30C30C30CULL,  -6 }, /* 1/42 */
        { 0xE38E38E38E38E38EULL,  -7 }, /* 1/72 */
        { 0x94F2094F2094F209ULL,  -7 }, /* 1/110 */
        { 0xD20D20D20D20D20DULL,  -8 }, /* 1/156 */
        { 0x9C09C09C09C09C0AULL,  -8 }, /* 1/210 */
        { 0xF0F0F0F0F0F0F0F1ULL,  -9 }, /* 1/272 */
        { 0xBFA02FE80BFA02FFULL,  -9 }, /* 1/342 */
        { 0x9C09C09C09C09C0AULL,  -9 }, /* 1/420 */
        { 0x81848DA8FAF0D277ULL,  -9 }, /* 1/506 */
        { 0xDA740DA740DA740EULL, -10 }, /* 1/600 */
    };

    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    fp_ext_t half_pi, two_over_pi, qd, qf, tmp, r, r2, s_term, s_sum, c_term, c_sum;
    fp_ext_t inv = { 0ULL, 0, 0u, FP_CLS_NORM, {0u, 0u} };
    fp_rom_const(&half_pi, 0x00u);
    half_pi.exp -= 1;
    two_over_pi.mant = 0xA2F9836E4E44152AULL;
    two_over_pi.exp  = -1;
    two_over_pi.sign = 0u;
    two_over_pi.cls  = FP_CLS_NORM;

    fp_mul(env, &qd, x, &two_over_pi, FP_PREC_EXT);
    fp_round_int(env, &qf, &qd, 0u);
    int64_t q = 0;
    if (qf.cls == FP_CLS_NORM && qf.exp >= 0 && qf.exp < 62)
        q = (qf.sign ? -1 : 1) * (int64_t)(qf.mant >> (63 - qf.exp));
    int quad = (int)(q & 3);
    uint8_t need_s = (uint8_t)(((sin_out != 0) && ((quad & 1) == 0)) ||
                               ((cos_out != 0) && ((quad & 1) != 0)));
    uint8_t need_c = (uint8_t)(((cos_out != 0) && ((quad & 1) == 0)) ||
                               ((sin_out != 0) && ((quad & 1) != 0)));

    fp_mul(env, &tmp, &qf, &half_pi, FP_PREC_EXT);
    fp_sub(env, &r, x, &tmp, FP_PREC_EXT);
    fp_mul(env, &r2, &r, &r, FP_PREC_EXT);

    s_term = r; s_sum = r;
    fp_rom_const(&c_term, 0x32u); c_sum = c_term;
    for (int32_t k = 1; k <= 12; k++) {
        if (need_c) {
            fp_mul(env, &tmp, &c_term, &r2, FP_PREC_EXT);
            inv.mant = k_inv_cos_step[k - 1].mant;
            inv.exp  = k_inv_cos_step[k - 1].exp;
            fp_mul(env, &c_term, &tmp, &inv, FP_PREC_EXT);
            fp_neg(&c_term, &c_term);
            fp_add(env, &c_sum, &c_sum, &c_term, FP_PREC_EXT);
        }
        if (need_s) {
            fp_mul(env, &tmp, &s_term, &r2, FP_PREC_EXT);
            inv.mant = k_inv_sin_step[k - 1].mant;
            inv.exp  = k_inv_sin_step[k - 1].exp;
            fp_mul(env, &s_term, &tmp, &inv, FP_PREC_EXT);
            fp_neg(&s_term, &s_term);
            fp_add(env, &s_sum, &s_sum, &s_term, FP_PREC_EXT);
        }
        if ((!need_s || s_term.exp < -70) && (!need_c || c_term.exp < -70))
            break;
    }

    fp_ext_t rs, rc;
    switch (quad) {
    case 0: rs = s_sum; rc = c_sum; break;
    case 1: rs = c_sum; fp_neg(&rc, &s_sum); break;
    case 2: fp_neg(&rs, &s_sum); fp_neg(&rc, &c_sum); break;
    default: fp_neg(&rs, &c_sum); rc = s_sum; break;
    }
    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    if (sin_out)
        fp_ext_round(env, sin_out, rs.sign, rs.exp, rs.mant, 0u, 0u, -1);
    if (cos_out)
        fp_ext_round(env, cos_out, rc.sign, rc.exp, rc.mant, 0u, 0u, -1);
}

void fp_atan(fp_env_t *env, fp_ext_t *out, const fp_ext_t *xin)
{
    if (xin->cls == FP_CLS_NAN || xin->cls == FP_CLS_ZERO) { *out = *xin; return; }
    fp_ext_t half_pi;
    fp_rom_const(&half_pi, 0x00u);
    half_pi.exp -= 1;
    if (xin->cls == FP_CLS_INF) {
        if (xin->sign) fp_neg(out, &half_pi);
        else           *out = half_pi;
        env->exc |= FP_EXC_INEX;
        return;
    }

    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    uint8_t neg = xin->sign;
    fp_ext_t x, one;
    fp_abs(&x, xin);
    fp_rom_const(&one, 0x32u);
    uint8_t recip = 0u;
    if (fp_cmp_mag(&x, &one) > 0) {
        fp_div(env, &x, &one, &x, FP_PREC_EXT);
        recip = 1u;
    }

    uint8_t shift6 = 0u;
    fp_ext_t tan_pi12 = { 0x8930A2F4F66B4E5FULL, -2, 0u, FP_CLS_NORM, {0u, 0u} };
    if (fp_cmp_mag(&x, &tan_pi12) > 0) {
        fp_ext_t sqrt3 = { 0xDDB3D742C265539EULL, 0, 0u, FP_CLS_NORM, {0u, 0u} };
        fp_ext_t num, den;
        fp_mul(env, &num, &x, &sqrt3, FP_PREC_EXT);
        fp_sub(env, &num, &num, &one, FP_PREC_EXT);
        fp_add(env, &den, &x, &sqrt3, FP_PREC_EXT);
        fp_div(env, &x, &num, &den, FP_PREC_EXT);
        shift6 = 1u;
    }

    fp_ext_t x2, term, sum, tmp, inv;
    fp_mul(env, &x2, &x, &x, FP_PREC_EXT);
    term = x;
    sum = x;
    for (int32_t n = 3; n <= 29; n += 2) {
        fp_mul(env, &term, &term, &x2, FP_PREC_EXT);
        fp_neg(&term, &term);
        fp_from_const(&inv, &k_inv_odd[(n - 3) >> 1]);
        fp_mul(env, &tmp, &term, &inv, FP_PREC_EXT);
        fp_add(env, &sum, &sum, &tmp, FP_PREC_EXT);
        if (term.exp < -70)
            break;
    }

    if (shift6) {
        fp_ext_t pi6 = { 0x860A91C16B9B2C23ULL, -1, 0u, FP_CLS_NORM, {0u, 0u} };
        fp_add(env, &sum, &sum, &pi6, FP_PREC_EXT);
    }
    if (recip)
        fp_sub(env, &sum, &half_pi, &sum, FP_PREC_EXT);
    if (neg)
        fp_neg(&sum, &sum);
    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    fp_ext_round(env, out, sum.sign, sum.exp, sum.mant, 0u, 0u, -1);
}

void fp_pow_int(fp_env_t *env, fp_ext_t *out, const fp_ext_t *x, int16_t n)
{
    if (x->cls == FP_CLS_NAN) { *out = *x; return; }
    if (n == 0) {
        fp_rom_const(out, 0x32u);
        return;
    }

    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    uint32_t un = (n < 0) ? (uint32_t)(-(int32_t)n) : (uint32_t)n;
    fp_ext_t res, base, one;
    fp_rom_const(&one, 0x32u);
    res  = one;
    base = *x;

    while (un != 0u) {
        if (un & 1u)
            fp_mul(env, &res, &res, &base, FP_PREC_EXT);
        un >>= 1;
        if (un != 0u)
            fp_mul(env, &base, &base, &base, FP_PREC_EXT);
    }

    if (n < 0)
        fp_div(env, &res, &one, &res, FP_PREC_EXT);

    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    if (res.cls != FP_CLS_NORM)
        *out = res;
    else
        fp_ext_round(env, out, res.sign, res.exp, res.mant, 0u, 0u, -1);
}

void fp_pow_real(fp_env_t *env, fp_ext_t *out, const fp_ext_t *x, const fp_ext_t *y)
{
    if (x->cls == FP_CLS_NAN) { *out = *x; return; }
    if (y->cls == FP_CLS_NAN) { *out = *y; return; }
    if (y->cls == FP_CLS_ZERO) {
        fp_rom_const(out, 0x32u);
        return;
    }

    /* Check if y is an integer */
    uint8_t y_is_int = 0u;
    uint8_t y_is_odd = 0u;
    if (y->cls == FP_CLS_NORM && y->exp >= 0) {
        if (y->exp >= 63) {
            y_is_int = 1u;
            y_is_odd = (y->exp == 63) ? (uint8_t)(y->mant & 1ULL) : 0u;
        } else {
            uint64_t mask = (1ULL << (63 - y->exp)) - 1ULL;
            if ((y->mant & mask) == 0ULL) {
                y_is_int = 1u;
                y_is_odd = (uint8_t)((y->mant >> (63 - y->exp)) & 1ULL);
            }
        }
    }

    if (x->cls == FP_CLS_ZERO) {
        uint8_t neg_res = (x->sign && y_is_int && y_is_odd) ? 1u : 0u;
        if (y->sign) {
            env->exc |= FP_EXC_DZ;
            fp_set_inf(out, neg_res);
        } else {
            fp_set_zero(out, neg_res);
        }
        return;
    }

    if (x->cls == FP_CLS_NORM && x->exp == 0 && x->mant == 0x8000000000000000ULL && !x->sign) {
        /* 1.0^y = 1.0 */
        fp_rom_const(out, 0x32u);
        return;
    }

    if (x->cls == FP_CLS_INF) {
        uint8_t neg_res = (x->sign && y_is_int && y_is_odd) ? 1u : 0u;
        if (y->sign) fp_set_zero(out, neg_res);
        else         fp_set_inf(out, neg_res);
        return;
    }

    if (y->cls == FP_CLS_INF) {
        fp_ext_t ax, one;
        fp_abs(&ax, x);
        fp_rom_const(&one, 0x32u);
        int cmp = fp_cmp_mag(&ax, &one);
        if (cmp == 0) {
            env->exc |= FP_EXC_INVAL;
            fp_set_nan(out, 0u, 0ULL);
            return;
        }
        uint8_t gt1 = (cmp > 0) ? 1u : 0u;
        if (gt1 ^ y->sign) fp_set_inf(out, 0u);
        else               fp_set_zero(out, 0u);
        return;
    }

    if (x->sign && !y_is_int) {
        env->exc |= FP_EXC_INVAL;
        fp_set_nan(out, 0u, 0ULL);
        return;
    }

    /* Fast path for small integer exponents */
    if (y_is_int && y->exp <= 14) {
        int32_t yi = (int32_t)(y->mant >> (63 - y->exp));
        if (y->sign) yi = -yi;
        fp_pow_int(env, out, x, (int16_t)yi);
        return;
    }

    fp_ext_t ax, l2x, prod, res;
    fp_abs(&ax, x);
    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    fp_log2(env, &l2x, &ax);
    fp_mul(env, &prod, y, &l2x, FP_PREC_EXT);
    fp_exp2_core(env, &res, &prod, 0u);
    if (x->sign && y_is_int && y_is_odd && res.cls != FP_CLS_NAN)
        res.sign ^= 1u;

    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    if (res.cls != FP_CLS_NORM)
        *out = res;
    else
        fp_ext_round(env, out, res.sign, res.exp, res.mant, 0u, 0u, -1);
}

void fp_compound(fp_env_t *env, fp_ext_t *out, const fp_ext_t *rate, const fp_ext_t *nper)
{
    if (rate->cls == FP_CLS_NAN) { *out = *rate; return; }
    if (nper->cls == FP_CLS_NAN) { *out = *nper; return; }
    if (nper->cls == FP_CLS_ZERO) {
        fp_rom_const(out, 0x32u);
        return;
    }

    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    fp_ext_t l1p, prod, res;
    fp_ln1p(env, &l1p, rate);
    if (l1p.cls == FP_CLS_NAN) {
        env->rnd  = saved_rnd;
        env->prec = saved_prec;
        *out = l1p;
        return;
    }
    if (l1p.cls == FP_CLS_INF && l1p.sign) {
        /* rate == -1: 0^nper */
        env->rnd  = saved_rnd;
        env->prec = saved_prec;
        if (nper->sign) { env->exc |= FP_EXC_DZ; fp_set_inf(out, 0u); }
        else            fp_set_zero(out, 0u);
        return;
    }

    fp_mul(env, &prod, nper, &l1p, FP_PREC_EXT);
    fp_exp_core(env, &res, &prod, 0u);

    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    if (res.cls != FP_CLS_NORM)
        *out = res;
    else
        fp_ext_round(env, out, res.sign, res.exp, res.mant, 0u, 0u, -1);
}

void fp_annuity(fp_env_t *env, fp_ext_t *out, const fp_ext_t *rate, const fp_ext_t *nper)
{
    if (rate->cls == FP_CLS_NAN) { *out = *rate; return; }
    if (nper->cls == FP_CLS_NAN) { *out = *nper; return; }
    if (nper->cls == FP_CLS_ZERO) {
        fp_set_zero(out, 0u);
        return;
    }
    if (rate->cls == FP_CLS_ZERO) {
        *out = *nper;
        return;
    }

    uint8_t saved_rnd  = env->rnd;
    uint8_t saved_prec = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    fp_ext_t l1p, nn, prod, em1, num, res;
    fp_ln1p(env, &l1p, rate);
    if (l1p.cls == FP_CLS_NAN) {
        env->rnd  = saved_rnd;
        env->prec = saved_prec;
        *out = l1p;
        return;
    }
    if (l1p.cls == FP_CLS_INF && l1p.sign) {
        /* rate == -1: (1 - 0^(-nper)) / -1 */
        env->rnd  = saved_rnd;
        env->prec = saved_prec;
        if (!nper->sign) {
            env->exc |= FP_EXC_DZ;
            fp_set_inf(out, 1u);
        } else {
            fp_rom_const(out, 0x32u);
            fp_neg(out, out);
        }
        return;
    }

    fp_neg(&nn, nper);
    fp_mul(env, &prod, &nn, &l1p, FP_PREC_EXT);
    fp_exp_core(env, &em1, &prod, 1u);
    fp_neg(&num, &em1);
    fp_div(env, &res, &num, rate, FP_PREC_EXT);

    env->rnd  = saved_rnd;
    env->prec = saved_prec;
    if (res.cls != FP_CLS_NORM)
        *out = res;
    else
        fp_ext_round(env, out, res.sign, res.exp, res.mant, 0u, 0u, -1);
}
