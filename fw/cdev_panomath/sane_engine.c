/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMath Resident SANE Engine (_FP68K / PACK 4 and _Elems68K / PACK 5) */

#include "panomath_state.h"
#include "../common/fp_math.h"

/* SANE _FP68K formats (opword & 0x3800) */
#define FFEXT   0u
#define FFDBL   1u
#define FFSGL   2u
#define FFINT   4u
#define FFLNG   5u
#define FFCOMP  6u

/* SANE FPState ($0A4A) environment bits */
#define SANE_RND_SHIFT   13u
#define SANE_EXC_SHIFT   8u
#define SANE_PREC_SHIFT  5u
#define SANE_HALT_MASK   0x001Fu

/* 68000 CCR bit masks */
#define M68K_CCR_GT  0x0000u
#define M68K_CCR_LT  0x0019u /* X=1, N=1, C=1 */
#define M68K_CCR_EQ  0x0004u /* Z=1 */
#define M68K_CCR_UO  0x0002u /* V=1 */

#ifdef HOST_UNIT_TEST
extern void *pm_host_ptr(uint32_t addr);

static inline void *pm_clean_ptr(uint32_t addr)
{
    return pm_host_ptr(addr);
}

static inline uint8_t pm_r8(uint32_t addr)
{
    return *(const uint8_t *)pm_clean_ptr(addr);
}

static inline uint16_t pm_r16(uint32_t addr)
{
    const uint8_t *p = (const uint8_t *)pm_clean_ptr(addr);
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t pm_r32(uint32_t addr)
{
    const uint8_t *p = (const uint8_t *)pm_clean_ptr(addr);
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static inline void pm_w8(uint32_t addr, uint8_t v)
{
    *(uint8_t *)pm_clean_ptr(addr) = v;
}

static inline void pm_w16(uint32_t addr, uint16_t v)
{
    uint8_t *p = (uint8_t *)pm_clean_ptr(addr);
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static inline void pm_w32(uint32_t addr, uint32_t v)
{
    uint8_t *p = (uint8_t *)pm_clean_ptr(addr);
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
#else
static inline uint32_t pm_clean_addr(uint32_t addr)
{
    if ((*(volatile uint8_t *)0x0CB2u) == 0u)
        addr &= 0x00FFFFFFu;
    return addr;
}

static inline uint8_t pm_r8(uint32_t addr)
{
    return *(volatile uint8_t *)(uintptr_t)pm_clean_addr(addr);
}

static inline uint16_t pm_r16(uint32_t addr)
{
    return *(volatile uint16_t *)(uintptr_t)pm_clean_addr(addr);
}

static inline uint32_t pm_r32(uint32_t addr)
{
    return *(volatile uint32_t *)(uintptr_t)pm_clean_addr(addr);
}

static inline void pm_w8(uint32_t addr, uint8_t v)
{
    *(volatile uint8_t *)(uintptr_t)pm_clean_addr(addr) = v;
}

static inline void pm_w16(uint32_t addr, uint16_t v)
{
    *(volatile uint16_t *)(uintptr_t)pm_clean_addr(addr) = v;
}

static inline void pm_w32(uint32_t addr, uint32_t v)
{
    *(volatile uint32_t *)(uintptr_t)pm_clean_addr(addr) = v;
}
#endif

static inline uint64_t pm_r64(uint32_t addr)
{
    return ((uint64_t)pm_r32(addr) << 32) | (uint64_t)pm_r32(addr + 4u);
}

static inline void pm_w64(uint32_t addr, uint64_t v)
{
    pm_w32(addr, (uint32_t)(v >> 32));
    pm_w32(addr + 4u, (uint32_t)v);
}

static void pm_env_init(panomath_resident_t *st, fp_env_t *env, uint8_t use_default_rm)
{
    if (use_default_rm) {
        env->rnd  = FP_RND_RN;
        env->prec = FP_PREC_EXT;
    } else {
        uint8_t sr = (uint8_t)((st->sane_env >> SANE_RND_SHIFT) & 3u);
        uint8_t sp = (uint8_t)((st->sane_env >> SANE_PREC_SHIFT) & 3u);
        /* SANE rnd (0=RN,1=RP,2=RM,3=RZ) -> 68881 (0=RN,1=RZ,2=RM,3=RP) */
        env->rnd  = (uint8_t)((0x01020300u >> (sr * 8u)) & 3u);
        /* SANE prec (0=Ext,1=Dbl,2=Sgl,3=Ext) -> 68881 (0=Ext,1=Sgl,2=Dbl) */
        env->prec = (uint8_t)((0x00010200u >> (sp * 8u)) & 3u);
    }
    env->exc         = 0u;
    env->quot_sign   = 0u;
    env->quot_mag    = 0u;
    env->hw_enabled  = st->hw_enabled;
    env->pad[0]      = 0u;
    env->pad[1]      = 0u;
    env->hw_base_32  = st->hw_base_32;
    env->hw_base_24  = st->hw_base_24;
    env->hw_busy     = &st->hw_busy;
    env->hw_mul_cnt  = &st->hw_mul_cnt;
    env->hw_div_cnt  = &st->hw_div_cnt;
    env->hw_sqrt_cnt = &st->hw_sqrt_cnt;
}

static uint8_t pm_is_snan(const fp_ext_t *v)
{
    return (v->cls == FP_CLS_NAN && ((v->mant & 0x4000000000000000ULL) == 0ULL)) ? 1u : 0u;
}

static void pm_read_ext80(uint32_t addr, fp_ext_t *out, uint8_t *snan_out)
{
    uint16_t w0 = pm_r16(addr);
    uint32_t hi = pm_r32(addr + 2u);
    uint32_t lo = pm_r32(addr + 6u);
    uint8_t sign = (uint8_t)(w0 >> 15);
    uint32_t exp = w0 & 0x7FFFu;
    uint64_t mant = ((uint64_t)hi << 32) | lo;

    if (snan_out)
        *snan_out = 0u;
    if (exp == 0x7FFFu) {
        if ((mant & 0x7FFFFFFFFFFFFFFFULL) == 0ULL) {
            fp_set_inf(out, sign);
            return;
        }
        if ((mant & 0x4000000000000000ULL) == 0ULL && snan_out)
            *snan_out = 1u;
        out->mant = mant;
        out->exp  = 0;
        out->sign = sign;
        out->cls  = FP_CLS_NAN;
        return;
    }
    fp_decode_x80(out, w0, hi, lo);
}

static void pm_write_ext80(uint32_t addr, const fp_ext_t *v)
{
    uint16_t w0 = 0u;
    uint32_t hi = 0u, lo = 0u;
    fp_encode_x80(v, &w0, &hi, &lo);
    pm_w16(addr, w0);
    pm_w32(addr + 2u, hi);
    pm_w32(addr + 6u, lo);
}

static uint8_t pm_read_fmt(uint32_t addr, uint8_t fmt, fp_ext_t *out, uint8_t *snan_out)
{
    if (snan_out)
        *snan_out = 0u;
    switch (fmt) {
    case FFEXT:
        pm_read_ext80(addr, out, snan_out);
        return 1u;
    case FFDBL: {
        uint32_t hi = pm_r32(addr);
        uint32_t lo = pm_r32(addr + 4u);
        uint32_t exp = (hi >> 20) & 0x7FFu;
        uint64_t frac = (((uint64_t)(hi & 0xFFFFFu)) << 32) | lo;
        if (exp == 0x7FFu && frac != 0ULL && ((hi & 0x00080000u) == 0u) && snan_out)
            *snan_out = 1u;
        fp_decode_d(out, hi, lo);
        return 1u;
    }
    case FFSGL: {
        uint32_t v = pm_r32(addr);
        uint32_t exp = (v >> 23) & 0xFFu;
        uint32_t frac = v & 0x7FFFFFu;
        if (exp == 0xFFu && frac != 0u && ((v & 0x00400000u) == 0u) && snan_out)
            *snan_out = 1u;
        fp_decode_s(out, v);
        return 1u;
    }
    case FFINT:
        fp_ext_from_i32(out, (int32_t)(int16_t)pm_r16(addr));
        return 1u;
    case FFLNG:
        fp_ext_from_i32(out, (int32_t)pm_r32(addr));
        return 1u;
    case FFCOMP: {
        int64_t v = (int64_t)pm_r64(addr);
        if (v == (int64_t)0x8000000000000000ULL)
            fp_set_nan(out, 0u, 0ULL);
        else
            fp_ext_from_i64(out, v);
        return 1u;
    }
    default:
        return 0u;
    }
}

typedef struct {
    uint8_t  bytes[10];
    uint8_t  len;
} pm_encoded_t;

static uint8_t pm_encode_fmt(fp_env_t *env, const fp_ext_t *val, uint8_t fmt, pm_encoded_t *out)
{
    uint8_t *b = out->bytes;
    switch (fmt) {
    case FFEXT: {
        fp_ext_t rv = *val;
        if (rv.cls == FP_CLS_NORM && env->prec != FP_PREC_EXT)
            fp_ext_round(env, &rv, rv.sign, rv.exp, rv.mant, 0u, 0u, -1);
        uint16_t w0 = 0u;
        uint32_t hi = 0u, lo = 0u;
        fp_encode_x80(&rv, &w0, &hi, &lo);
        b[0] = (uint8_t)(w0 >> 8); b[1] = (uint8_t)w0;
        b[2] = (uint8_t)(hi >> 24); b[3] = (uint8_t)(hi >> 16);
        b[4] = (uint8_t)(hi >> 8);  b[5] = (uint8_t)hi;
        b[6] = (uint8_t)(lo >> 24); b[7] = (uint8_t)(lo >> 16);
        b[8] = (uint8_t)(lo >> 8);  b[9] = (uint8_t)lo;
        out->len = 10u;
        return 1u;
    }
    case FFDBL: {
        uint32_t hi = 0u, lo = 0u;
        fp_encode_d(env, val, &hi, &lo);
        b[0] = (uint8_t)(hi >> 24); b[1] = (uint8_t)(hi >> 16);
        b[2] = (uint8_t)(hi >> 8);  b[3] = (uint8_t)hi;
        b[4] = (uint8_t)(lo >> 24); b[5] = (uint8_t)(lo >> 16);
        b[6] = (uint8_t)(lo >> 8);  b[7] = (uint8_t)lo;
        out->len = 8u;
        return 1u;
    }
    case FFSGL: {
        uint32_t v = fp_encode_s(env, val);
        b[0] = (uint8_t)(v >> 24); b[1] = (uint8_t)(v >> 16);
        b[2] = (uint8_t)(v >> 8);  b[3] = (uint8_t)v;
        out->len = 4u;
        return 1u;
    }
    case FFINT: {
        uint16_t v = (uint16_t)fp_ext_to_i32(env, val, -32768, 32767, 0u);
        b[0] = (uint8_t)(v >> 8); b[1] = (uint8_t)v;
        out->len = 2u;
        return 1u;
    }
    case FFLNG: {
        uint32_t v = (uint32_t)fp_ext_to_i32(env, val, (-2147483647 - 1), 2147483647, 0u);
        b[0] = (uint8_t)(v >> 24); b[1] = (uint8_t)(v >> 16);
        b[2] = (uint8_t)(v >> 8);  b[3] = (uint8_t)v;
        out->len = 4u;
        return 1u;
    }
    case FFCOMP: {
        uint8_t inv = 0u;
        uint64_t v = (uint64_t)fp_ext_to_i64(env, val, &inv);
        for (int i = 0; i < 8; i++)
            b[i] = (uint8_t)(v >> ((7 - i) * 8));
        out->len = 8u;
        return 1u;
    }
    default:
        return 0u;
    }
}

static void pm_store_encoded(uint32_t addr, const pm_encoded_t *enc)
{
    for (uint8_t i = 0u; i < enc->len; i++)
        pm_w8(addr + i, enc->bytes[i]);
}

static uint8_t pm_fallback(panomath_resident_t *st, pm_trap_frame_t *tf)
{
    pm_sync_env_to_rom(st);
    st->fallback_cnt++;
    tf->do_fallback = 1u;
    return 1u;
}

static uint8_t pm_check_fallback(panomath_resident_t *st, pm_trap_frame_t *tf, const fp_env_t *env)
{
    uint8_t armed = (uint8_t)(st->sane_env & SANE_HALT_MASK);
    if ((env->exc & armed) != 0u)
        return pm_fallback(st, tf);
    return 0u;
}

static void pm_commit_exc(panomath_resident_t *st, const fp_env_t *env)
{
    uint16_t flags = (uint16_t)(env->exc & 0x1Fu) << SANE_EXC_SHIFT;
    st->sane_env |= flags;
}

static int16_t pm_classify(uint32_t addr, uint8_t fmt)
{
    uint8_t neg = 0u;
    int16_t cls = 5;
    switch (fmt) {
    case FFEXT: {
        uint16_t w0 = pm_r16(addr);
        uint64_t m  = pm_r64(addr + 2u);
        uint16_t e  = w0 & 0x7FFFu;
        neg = (uint8_t)(w0 >> 15);
        if (e == 0x7FFFu) {
            if ((m & 0x7FFFFFFFFFFFFFFFULL) == 0ULL) cls = 3;
            else cls = ((m & 0x4000000000000000ULL) != 0ULL) ? 2 : 1;
        } else if (m == 0ULL) {
            cls = 4;
        } else if (e == 0u || ((m >> 63) == 0ULL)) {
            cls = 6;
        } else {
            cls = 5;
        }
        break;
    }
    case FFDBL: {
        uint64_t u = pm_r64(addr);
        uint32_t e = (uint32_t)((u >> 52) & 0x7FFu);
        uint64_t f = u & 0x000FFFFFFFFFFFFFULL;
        neg = (uint8_t)(u >> 63);
        if (e == 0x7FFu) {
            if (f == 0ULL) cls = 3;
            else cls = ((f & 0x0008000000000000ULL) != 0ULL) ? 2 : 1;
        } else if (e == 0u) {
            cls = (f == 0ULL) ? 4 : 6;
        } else {
            cls = 5;
        }
        break;
    }
    case FFSGL: {
        uint32_t u = pm_r32(addr);
        uint32_t e = (u >> 23) & 0xFFu;
        uint32_t f = u & 0x7FFFFFu;
        neg = (uint8_t)(u >> 31);
        if (e == 0xFFu) {
            if (f == 0u) cls = 3;
            else cls = ((f & 0x00400000u) != 0u) ? 2 : 1;
        } else if (e == 0u) {
            cls = (f == 0u) ? 4 : 6;
        } else {
            cls = 5;
        }
        break;
    }
    case FFINT: {
        int16_t v = (int16_t)pm_r16(addr);
        neg = (v < 0) ? 1u : 0u;
        cls = (v == 0) ? 4 : 5;
        break;
    }
    case FFLNG: {
        int32_t v = (int32_t)pm_r32(addr);
        neg = (v < 0) ? 1u : 0u;
        cls = (v == 0) ? 4 : 5;
        break;
    }
    case FFCOMP: {
        int64_t v = (int64_t)pm_r64(addr);
        if (v == (int64_t)0x8000000000000000ULL) {
            neg = 0u;
            cls = 2;
        } else if (v == 0) {
            neg = 0u;
            cls = 4;
        } else {
            neg = (v < 0) ? 1u : 0u;
            cls = 5;
        }
        break;
    }
    default:
        break;
    }
    return neg ? (int16_t)(-cls) : cls;
}

static uint16_t pm_cmp_ccr(fp_env_t *env, const fp_ext_t *a, const fp_ext_t *b,
                           uint8_t is_cpX, uint8_t snan)
{
    if (a->cls == FP_CLS_NAN || b->cls == FP_CLS_NAN) {
        if (is_cpX || snan || pm_is_snan(a) || pm_is_snan(b))
            env->exc |= FP_EXC_INVAL;
        return M68K_CCR_UO;
    }
    if (a->cls == FP_CLS_ZERO && b->cls == FP_CLS_ZERO)
        return M68K_CCR_EQ;
    if (a->cls == FP_CLS_INF && b->cls == FP_CLS_INF) {
        if (a->sign == b->sign) return M68K_CCR_EQ;
        return a->sign ? M68K_CCR_LT : M68K_CCR_GT;
    }
    if (a->cls == FP_CLS_INF) return a->sign ? M68K_CCR_LT : M68K_CCR_GT;
    if (b->cls == FP_CLS_INF) return b->sign ? M68K_CCR_GT : M68K_CCR_LT;
    if (a->cls == FP_CLS_ZERO) return b->sign ? M68K_CCR_GT : M68K_CCR_LT;
    if (b->cls == FP_CLS_ZERO) return a->sign ? M68K_CCR_LT : M68K_CCR_GT;

    if (a->sign != b->sign)
        return a->sign ? M68K_CCR_LT : M68K_CCR_GT;
    int cm = fp_cmp_mag(a, b);
    if (cm == 0) return M68K_CCR_EQ;
    if (a->sign) return (cm > 0) ? M68K_CCR_LT : M68K_CCR_GT;
    return (cm > 0) ? M68K_CCR_GT : M68K_CCR_LT;
}

static uint8_t pm_nextafter(fp_env_t *env, uint32_t addr_toward, uint32_t addr_x,
                            uint8_t fmt, pm_encoded_t *out)
{
    fp_ext_t x, y;
    uint8_t sx = 0u, sy = 0u;
    if (!pm_read_fmt(addr_x, fmt, &x, &sx) || !pm_read_fmt(addr_toward, fmt, &y, &sy))
        return 0u;

    if (x.cls == FP_CLS_NAN || y.cls == FP_CLS_NAN) {
        if (sx || sy || pm_is_snan(&x) || pm_is_snan(&y))
            env->exc |= FP_EXC_INVAL;
        fp_ext_t nr = (x.cls == FP_CLS_NAN) ? x : y;
        nr.mant |= 0x4000000000000000ULL;
        return pm_encode_fmt(env, &nr, fmt, out);
    }

    int cm = 0;
    if (x.cls == FP_CLS_ZERO && y.cls == FP_CLS_ZERO) {
        cm = 0;
    } else {
        uint16_t ccr = pm_cmp_ccr(env, &x, &y, 0u, 0u);
        cm = (ccr == M68K_CCR_EQ) ? 0 : ((ccr == M68K_CCR_LT) ? -1 : 1);
    }
    if (cm == 0)
        return pm_encode_fmt(env, &x, fmt, out);

    /* Determine whether step is +1 ULP (inc=1) or -1 ULP (inc=0) in sign-magnitude */
    uint8_t step_up_mag = (cm < 0) ? (uint8_t)(!x.sign) : (uint8_t)x.sign;

    if (fmt == FFSGL) {
        uint32_t ux = pm_r32(addr_x);
        uint32_t sgn = ux & 0x80000000u;
        uint32_t mag = ux & 0x7FFFFFFFu;
        if (mag == 0u) {
            sgn = (cm < 0) ? 0u : 0x80000000u;
            mag = 1u;
        } else if (step_up_mag) {
            mag++;
        } else {
            mag--;
        }
        uint32_t res = sgn | mag;
        if ((mag & 0x7FFFFFFFu) >= 0x7F800000u)
            env->exc |= FP_EXC_OVFL | FP_EXC_INEX;
        else if ((mag >> 23) == 0u)
            env->exc |= FP_EXC_UNFL | FP_EXC_INEX;
        out->bytes[0] = (uint8_t)(res >> 24);
        out->bytes[1] = (uint8_t)(res >> 16);
        out->bytes[2] = (uint8_t)(res >> 8);
        out->bytes[3] = (uint8_t)res;
        out->len = 4u;
        return 1u;
    }

    if (fmt == FFDBL) {
        uint64_t ux = pm_r64(addr_x);
        uint64_t sgn = ux & 0x8000000000000000ULL;
        uint64_t mag = ux & 0x7FFFFFFFFFFFFFFFULL;
        if (mag == 0ULL) {
            sgn = (cm < 0) ? 0ULL : 0x8000000000000000ULL;
            mag = 1ULL;
        } else if (step_up_mag) {
            mag++;
        } else {
            mag--;
        }
        uint64_t res = sgn | mag;
        if (mag >= 0x7FF0000000000000ULL)
            env->exc |= FP_EXC_OVFL | FP_EXC_INEX;
        else if ((mag >> 52) == 0ULL)
            env->exc |= FP_EXC_UNFL | FP_EXC_INEX;
        for (int i = 0; i < 8; i++)
            out->bytes[i] = (uint8_t)(res >> ((7 - i) * 8));
        out->len = 8u;
        return 1u;
    }

    if (fmt == FFEXT) {
        uint16_t w0 = pm_r16(addr_x);
        uint64_t m  = pm_r64(addr_x + 2u);
        uint16_t sgn = w0 & 0x8000u;
        uint16_t e   = w0 & 0x7FFFu;
        if (e == 0u && m == 0ULL) {
            sgn = (cm < 0) ? 0u : 0x8000u;
            m = 1ULL;
        } else if (step_up_mag) {
            if (m == 0xFFFFFFFFFFFFFFFFULL) {
                if (e < 0x7FFFu) {
                    e++;
                    m = 0x8000000000000000ULL;
                }
            } else {
                m++;
                if (e == 0u && (m >> 63) != 0ULL)
                    e = 1u;
            }
        } else {
            if (m == 0ULL) {
                if (e > 0u) {
                    e--;
                    m = 0xFFFFFFFFFFFFFFFFULL;
                }
            } else if (e > 0u && m == 0x8000000000000000ULL) {
                e--;
                if (e == 0u)
                    m = 0x7FFFFFFFFFFFFFFFULL;
                else
                    m = 0xFFFFFFFFFFFFFFFFULL;
            } else {
                m--;
            }
        }
        if (e == 0x7FFFu) {
            m = 0x8000000000000000ULL;
            env->exc |= FP_EXC_OVFL | FP_EXC_INEX;
        } else if (e == 0u) {
            env->exc |= FP_EXC_UNFL | FP_EXC_INEX;
        }
        uint16_t rw0 = sgn | e;
        uint32_t hi  = (uint32_t)(m >> 32);
        uint32_t lo  = (uint32_t)m;
        out->bytes[0] = (uint8_t)(rw0 >> 8); out->bytes[1] = (uint8_t)rw0;
        out->bytes[2] = (uint8_t)(hi >> 24); out->bytes[3] = (uint8_t)(hi >> 16);
        out->bytes[4] = (uint8_t)(hi >> 8);  out->bytes[5] = (uint8_t)hi;
        out->bytes[6] = (uint8_t)(lo >> 24); out->bytes[7] = (uint8_t)(lo >> 16);
        out->bytes[8] = (uint8_t)(lo >> 8);  out->bytes[9] = (uint8_t)lo;
        out->len = 10u;
        return 1u;
    }

    return 0u;
}

static uint8_t pm_dec2x(fp_env_t *env, uint32_t dec_addr, uint8_t fmt, pm_encoded_t *out)
{
    uint8_t  sgn  = (pm_r8(dec_addr) != 0u) ? 1u : 0u;
    int16_t  dexp = (int16_t)pm_r16(dec_addr + 2u);
    uint8_t  len  = pm_r8(dec_addr + 4u);
    fp_ext_t val;

    if (len == 0u) {
        fp_set_zero(&val, sgn);
        return pm_encode_fmt(env, &val, fmt, out);
    }

    uint8_t c0 = pm_r8(dec_addr + 5u);
    if (c0 == 'I' || c0 == 'i') {
        fp_set_inf(&val, sgn);
        return pm_encode_fmt(env, &val, fmt, out);
    }
    if (c0 == 'N' || c0 == 'n') {
        uint64_t code = 0ULL;
        for (uint8_t i = 1u; i < len && i <= 5u; i++) {
            uint8_t ch = pm_r8(dec_addr + 5u + i);
            uint8_t nib = 0u;
            if (ch >= '0' && ch <= '9') nib = (uint8_t)(ch - '0');
            else if (ch >= 'A' && ch <= 'F') nib = (uint8_t)(ch - 'A' + 10u);
            else if (ch >= 'a' && ch <= 'f') nib = (uint8_t)(ch - 'a' + 10u);
            code = (code << 4) | nib;
        }
        fp_set_nan(&val, sgn, code ? code : 0x0015ULL);
        return pm_encode_fmt(env, &val, fmt, out);
    }

    uint64_t mant10 = 0ULL;
    uint32_t kept = 0u;
    int32_t  extra_exp = 0;
    uint8_t  round_dig = 0u;
    uint8_t  sticky = 0u;

    for (uint8_t i = 0u; i < len; i++) {
        uint8_t ch = pm_r8(dec_addr + 5u + i);
        if (ch < '0' || ch > '9')
            continue;
        uint8_t d = (uint8_t)(ch - '0');
        if (mant10 == 0ULL && d == 0u)
            continue;
        if (kept < 18u) {
            mant10 = mant10 * 10ULL + d;
            kept++;
        } else {
            if (extra_exp == 0)
                round_dig = d;
            else if (d != 0u)
                sticky = 1u;
            extra_exp++;
        }
    }

    if (mant10 == 0ULL) {
        fp_set_zero(&val, sgn);
        return pm_encode_fmt(env, &val, fmt, out);
    }

    if (round_dig > 5u || (round_dig == 5u && (sticky || (mant10 & 1ULL))))
        mant10++;
    if (round_dig != 0u || sticky)
        env->exc |= FP_EXC_INEX;

    int32_t eff_exp = (int32_t)dexp + extra_exp;
    if (eff_exp > 4950) {
        env->exc |= FP_EXC_OVFL | FP_EXC_INEX;
        fp_set_inf(&val, sgn);
        return pm_encode_fmt(env, &val, fmt, out);
    }
    if (eff_exp < -4950) {
        env->exc |= FP_EXC_UNFL | FP_EXC_INEX;
        fp_set_zero(&val, sgn);
        return pm_encode_fmt(env, &val, fmt, out);
    }

    fp_ext_t raw, p10;
    fp_ext_make_raw(&raw, sgn, 63, mant10);
    if (eff_exp == 0) {
        val = raw;
    } else if (eff_exp > 0) {
        uint8_t sr = env->rnd, sp = env->prec;
        env->rnd = FP_RND_RN;
        env->prec = FP_PREC_EXT;
        fp_pow10_int(env, &p10, eff_exp);
        env->rnd = sr;
        env->prec = sp;
        fp_mul(env, &val, &raw, &p10, (fmt == FFEXT) ? -1 : (int8_t)FP_PREC_EXT);
    } else {
        uint8_t sr = env->rnd, sp = env->prec;
        env->rnd = FP_RND_RN;
        env->prec = FP_PREC_EXT;
        fp_pow10_int(env, &p10, -eff_exp);
        env->rnd = sr;
        env->prec = sp;
        fp_div(env, &val, &raw, &p10, (fmt == FFEXT) ? -1 : (int8_t)FP_PREC_EXT);
    }

    return pm_encode_fmt(env, &val, fmt, out);
}

typedef struct {
    uint8_t sgn;
    int16_t exp;
    uint8_t len;
    char    sig[20];
} pm_decimal_t;

static uint8_t pm_x2dec(fp_env_t *env, uint32_t df_addr, uint32_t src_addr,
                        uint8_t fmt, pm_decimal_t *dec)
{
    uint8_t style   = pm_r8(df_addr);
    int16_t digits  = (int16_t)pm_r16(df_addr + 2u);
    fp_ext_t v;
    uint8_t snan = 0u;

    if (!pm_read_fmt(src_addr, fmt, &v, &snan))
        return 0u;
    if (snan)
        env->exc |= FP_EXC_INVAL;

    dec->sgn = v.sign ? 1u : 0u;
    if (v.cls == FP_CLS_ZERO) {
        dec->exp = 0;
        dec->len = 1u;
        dec->sig[0] = '0';
        return 1u;
    }
    if (v.cls == FP_CLS_INF) {
        dec->exp = 0;
        dec->len = 1u;
        dec->sig[0] = 'I';
        return 1u;
    }
    if (v.cls == FP_CLS_NAN) {
        uint16_t code = (uint16_t)((v.mant >> 48) & 0x0FFFu);
        if (code == 0u)
            code = 0x0015u;
        dec->exp = 0;
        dec->len = 5u;
        dec->sig[0] = 'N';
        for (int i = 0; i < 4; i++) {
            uint8_t nib = (uint8_t)((code >> ((3 - i) * 4)) & 0xFu);
            dec->sig[1 + i] = (char)((nib < 10u) ? ((uint32_t)'0' + nib) : ((uint32_t)'A' + (nib - 10u)));
        }
        return 1u;
    }

    uint8_t sr = env->rnd, sp = env->prec;
    env->rnd  = FP_RND_RN;
    env->prec = FP_PREC_EXT;

    fp_ext_t av, p10;
    fp_abs(&av, &v);
    int32_t dexp = (av.exp >= 0) ? ((av.exp * 30103) / 100000)
                                 : (-(((-av.exp) * 30103 + 99999) / 100000));
    for (int step = 0; step < 3; step++) {
        fp_pow10_int(env, &p10, dexp);
        if (p10.cls == FP_CLS_NORM && fp_cmp_mag(&av, &p10) < 0) {
            dexp--;
            continue;
        }
        fp_pow10_int(env, &p10, dexp + 1);
        if (p10.cls == FP_CLS_NORM && fp_cmp_mag(&av, &p10) >= 0) {
            dexp++;
            continue;
        }
        break;
    }

    int32_t n;
    int32_t shift;
    if (style == 0u) { /* FLOATDECIMAL */
        n = (digits < 1) ? 1 : ((digits > 19) ? 19 : digits);
        shift = (n - 1) - dexp;
    } else {           /* FIXEDDECIMAL */
        n = dexp + 1 + digits;
        if (n > 19) {
            env->rnd = sr;
            env->prec = sp;
            env->exc |= FP_EXC_INEX;
            dec->exp = 0;
            dec->len = 1u;
            dec->sig[0] = '?';
            return 1u;
        }
        shift = digits;
        if (n < 0) {
            env->rnd = sr;
            env->prec = sp;
            env->exc |= FP_EXC_INEX;
            uint8_t away = (uint8_t)((sr == FP_RND_RP && !v.sign) || (sr == FP_RND_RM && v.sign));
            if (away) {
                dec->exp = (int16_t)(-digits);
                dec->len = 1u;
                dec->sig[0] = '1';
            } else {
                dec->exp = 0;
                dec->len = 1u;
                dec->sig[0] = '0';
            }
            return 1u;
        }
        if (n == 0)
            n = 1;
    }

    fp_ext_t scaled, rscaled;
    uint32_t prev_exc = env->exc;
    env->exc = 0u;
    if (shift == 0) {
        scaled = av;
    } else if (shift > 0) {
        fp_pow10_int(env, &p10, shift);
        fp_mul(env, &scaled, &av, &p10, FP_PREC_EXT);
    } else {
        fp_pow10_int(env, &p10, -shift);
        fp_div(env, &scaled, &av, &p10, FP_PREC_EXT);
    }
    env->rnd = sr;
    fp_round_int(env, &rscaled, &scaled, 0u);
    uint8_t round_exc = env->exc & FP_EXC_INEX;
    env->exc = prev_exc | round_exc;
    env->prec = sp;

    uint64_t val = (rscaled.cls == FP_CLS_NORM && rscaled.exp >= 0 && rscaled.exp < 64)
                 ? fp_shr64(rscaled.mant, (uint32_t)(63 - rscaled.exp))
                 : 0ULL;

    if (val == 0ULL) {
        dec->exp = 0;
        dec->len = 1u;
        dec->sig[0] = '0';
        return 1u;
    }

    uint64_t lim = 1ULL;
    for (int32_t i = 0; i < n && i < 19; i++)
        lim *= 10ULL;
    if (style == 0u && n < 19 && val >= lim) {
        val /= 10ULL;
        dexp++;
    } else if (style != 0u && n < 19 && val >= lim) {
        if (n + 1 > 19) {
            env->exc |= FP_EXC_INEX;
            dec->exp = 0;
            dec->len = 1u;
            dec->sig[0] = '?';
            return 1u;
        }
        n++;
    }

    char tmp[20];
    int pos = 0;
    uint64_t tv = val;
    while (tv > 0ULL && pos < 19) {
        tmp[pos++] = (char)('0' + (tv % 10ULL));
        tv /= 10ULL;
    }
    for (int i = 0; i < pos; i++)
        dec->sig[i] = tmp[pos - 1 - i];
    dec->len = (uint8_t)pos;
    if (style == 0u)
        dec->exp = (int16_t)(dexp - (pos - 1));
    else
        dec->exp = (int16_t)(-digits);
    return 1u;
}

static void pm_store_decimal(uint32_t dec_addr, const pm_decimal_t *dec)
{
    pm_w8(dec_addr, dec->sgn);
    pm_w8(dec_addr + 1u, 0u);
    pm_w16(dec_addr + 2u, (uint16_t)dec->exp);
    pm_w8(dec_addr + 4u, dec->len);
    for (uint8_t i = 0u; i < dec->len; i++)
        pm_w8(dec_addr + 5u + i, (uint8_t)dec->sig[i]);
}

void pm_handle_fp68k(panomath_resident_t *st, pm_trap_frame_t *tf)
{
    uint16_t op = tf->opword;
    uint8_t fmt = (uint8_t)((op >> 11) & 7u);
    fp_env_t env;
    pm_env_init(st, &env, 0u);

    tf->do_fallback = 0u;
    tf->flags       = 0u;
    tf->new_ccr     = 0u;
    tf->new_d0w     = 0u;

    if ((op & 1u) == 0u) {
        uint8_t code = (uint8_t)(op & 0x1Eu);
        switch (code) {
        case 0x00u: /* FOADD */
        case 0x02u: /* FOSUB */
        case 0x04u: /* FOMUL */
        case 0x06u: /* FODIV */
        {
            fp_ext_t a, b, res;
            uint8_t sa = 0u, sb = 0u;
            tf->pop_bytes = 10u;
            if (!pm_read_fmt(tf->args[1], fmt, &b, &sb)) {
                pm_fallback(st, tf);
                return;
            }
            pm_read_ext80(tf->args[0], &a, &sa);
            if (sa || sb)
                env.exc |= FP_EXC_INVAL;
            if (code == 0x00u)      fp_add(&env, &res, &a, &b, -1);
            else if (code == 0x02u) fp_sub(&env, &res, &a, &b, -1);
            else if (code == 0x04u) fp_mul(&env, &res, &a, &b, -1);
            else                    fp_div(&env, &res, &a, &b, -1);
            if (pm_check_fallback(st, tf, &env))
                return;
            pm_write_ext80(tf->args[0], &res);
            pm_commit_exc(st, &env);
            st->fp68k_cnt++;
            return;
        }
        case 0x08u: /* FOCMP */
        case 0x0Au: /* FOCPX */
        {
            fp_ext_t a, b;
            uint8_t sa = 0u, sb = 0u;
            tf->pop_bytes = 10u;
            if (!pm_read_fmt(tf->args[1], fmt, &b, &sb)) {
                pm_fallback(st, tf);
                return;
            }
            pm_read_ext80(tf->args[0], &a, &sa);
            uint16_t ccr = pm_cmp_ccr(&env, &a, &b, (code == 0x0Au) ? 1u : 0u, (sa | sb));
            if (pm_check_fallback(st, tf, &env))
                return;
            tf->new_ccr = ccr;
            tf->flags  |= PM_FLAG_SET_CCR;
            pm_commit_exc(st, &env);
            st->fp68k_cnt++;
            return;
        }
        case 0x0Cu: /* FOREM */
        {
            fp_ext_t a, b, res;
            uint8_t sa = 0u, sb = 0u;
            tf->pop_bytes = 10u;
            if (!pm_read_fmt(tf->args[1], fmt, &b, &sb)) {
                pm_fallback(st, tf);
                return;
            }
            pm_read_ext80(tf->args[0], &a, &sa);
            if (sa || sb)
                env.exc |= FP_EXC_INVAL;
            fp_rem_mod(&env, &res, &a, &b, 1u);
            if (pm_check_fallback(st, tf, &env))
                return;
            pm_write_ext80(tf->args[0], &res);
            int16_t q = env.quot_sign ? (int16_t)(-(int)env.quot_mag) : (int16_t)env.quot_mag;
            tf->new_d0w = (uint16_t)q;
            tf->flags  |= PM_FLAG_WRITE_D0W;
            pm_commit_exc(st, &env);
            st->fp68k_cnt++;
            return;
        }
        case 0x0Eu: /* FOZ2X */
        {
            fp_ext_t src;
            uint8_t snan = 0u;
            tf->pop_bytes = 10u;
            if (!pm_read_fmt(tf->args[1], fmt, &src, &snan)) {
                pm_fallback(st, tf);
                return;
            }
            if (snan)
                env.exc |= FP_EXC_INVAL;
            if (src.cls == FP_CLS_NAN)
                src.mant |= 0x4000000000000000ULL;
            if (pm_check_fallback(st, tf, &env))
                return;
            pm_write_ext80(tf->args[0], &src);
            pm_commit_exc(st, &env);
            st->fp68k_cnt++;
            return;
        }
        case 0x10u: /* FOX2Z */
        {
            fp_ext_t src;
            pm_encoded_t enc;
            uint8_t snan = 0u;
            tf->pop_bytes = 10u;
            pm_read_ext80(tf->args[1], &src, &snan);
            if (snan)
                env.exc |= FP_EXC_INVAL;
            if (!pm_encode_fmt(&env, &src, fmt, &enc)) {
                pm_fallback(st, tf);
                return;
            }
            if (pm_check_fallback(st, tf, &env))
                return;
            pm_store_encoded(tf->args[0], &enc);
            pm_commit_exc(st, &env);
            st->fp68k_cnt++;
            return;
        }
        case 0x12u: /* FOSQRT */
        case 0x14u: /* FORTI */
        case 0x16u: /* FOTTI */
        case 0x1Au: /* FOLOGB */
        {
            fp_ext_t src, res;
            uint8_t snan = 0u;
            tf->pop_bytes = 6u;
            pm_read_ext80(tf->args[0], &src, &snan);
            if (snan)
                env.exc |= FP_EXC_INVAL;
            if (code == 0x12u) {
                fp_sqrt(&env, &res, &src);
            } else if (code == 0x14u) {
                fp_round_int(&env, &res, &src, 0u);
            } else if (code == 0x16u) {
                fp_round_int(&env, &res, &src, 1u);
            } else {
                if (src.cls == FP_CLS_NAN) {
                    res = src;
                    res.mant |= 0x4000000000000000ULL;
                } else if (src.cls == FP_CLS_INF) {
                    fp_set_inf(&res, 0u);
                } else if (src.cls == FP_CLS_ZERO) {
                    env.exc |= FP_EXC_DZ;
                    fp_set_inf(&res, 1u);
                } else {
                    fp_ext_from_i32(&res, src.exp);
                }
            }
            if (pm_check_fallback(st, tf, &env))
                return;
            pm_write_ext80(tf->args[0], &res);
            pm_commit_exc(st, &env);
            st->fp68k_cnt++;
            return;
        }
        case 0x18u: /* FOSCALB */
        {
            fp_ext_t src, kext, res;
            uint8_t snan = 0u;
            tf->pop_bytes = 10u;
            pm_read_ext80(tf->args[0], &src, &snan);
            if (snan)
                env.exc |= FP_EXC_INVAL;
            int16_t k = (int16_t)pm_r16(tf->args[1]);
            fp_ext_from_i32(&kext, (int32_t)k);
            fp_scale(&env, &res, &src, &kext);
            if (pm_check_fallback(st, tf, &env))
                return;
            pm_write_ext80(tf->args[0], &res);
            pm_commit_exc(st, &env);
            st->fp68k_cnt++;
            return;
        }
        case 0x1Cu: /* FOCLASS */
        {
            tf->pop_bytes = 10u;
            if (fmt == 3u || fmt == 7u) {
                pm_fallback(st, tf);
                return;
            }
            int16_t cls = pm_classify(tf->args[1], fmt);
            pm_w16(tf->args[0], (uint16_t)cls);
            st->fp68k_cnt++;
            return;
        }
        default:
            pm_fallback(st, tf);
            return;
        }
    } else {
        uint8_t code = (uint8_t)(op & 0x1Fu);
        switch (code) {
        case 0x01u: /* FOSETENV */
            tf->pop_bytes = 6u;
            st->sane_env = pm_r16(tf->args[0]);
            pm_w16(0x0A4Au, st->sane_env);
            st->fp68k_cnt++;
            return;
        case 0x03u: /* FOGETENV */
            tf->pop_bytes = 6u;
            pm_w16(tf->args[0], st->sane_env);
            st->fp68k_cnt++;
            return;
        case 0x05u: /* FOSETHV */
            tf->pop_bytes = 6u;
            pm_w32(0x0A4Cu, pm_r32(tf->args[0]));
            st->fp68k_cnt++;
            return;
        case 0x07u: /* FOGETHV */
            tf->pop_bytes = 6u;
            pm_w32(tf->args[0], pm_r32(0x0A4Cu));
            st->fp68k_cnt++;
            return;
        case 0x09u: /* FODEC2X */
        {
            pm_encoded_t enc;
            tf->pop_bytes = 10u;
            if (!pm_dec2x(&env, tf->args[1], fmt, &enc)) {
                pm_fallback(st, tf);
                return;
            }
            if (pm_check_fallback(st, tf, &env))
                return;
            pm_store_encoded(tf->args[0], &enc);
            pm_commit_exc(st, &env);
            st->fp68k_cnt++;
            return;
        }
        case 0x0Bu: /* FOX2DEC */
        {
            pm_decimal_t dec;
            tf->pop_bytes = 14u;
            if (!pm_x2dec(&env, tf->args[2], tf->args[1], fmt, &dec)) {
                pm_fallback(st, tf);
                return;
            }
            if (pm_check_fallback(st, tf, &env))
                return;
            pm_store_decimal(tf->args[0], &dec);
            pm_commit_exc(st, &env);
            st->fp68k_cnt++;
            return;
        }
        case 0x0Du: /* FONEG */
            tf->pop_bytes = 6u;
            pm_w8(tf->args[0], (uint8_t)(pm_r8(tf->args[0]) ^ 0x80u));
            st->fp68k_cnt++;
            return;
        case 0x0Fu: /* FOABS */
            tf->pop_bytes = 6u;
            pm_w8(tf->args[0], (uint8_t)(pm_r8(tf->args[0]) & 0x7Fu));
            st->fp68k_cnt++;
            return;
        case 0x11u: /* FOCPYSGN (ROM: copy sign of arg1[6(sp)] into arg2[10(sp)]) */
        {
            tf->pop_bytes = 10u;
            uint8_t b1 = pm_r8(tf->args[0]) & 0x80u;
            uint8_t b2 = pm_r8(tf->args[1]) & 0x7Fu;
            pm_w8(tf->args[1], (uint8_t)(b2 | b1));
            st->fp68k_cnt++;
            return;
        }
        case 0x13u: /* FONEXT (ROM: step *arg2[10(sp)] toward *arg1[6(sp)]) */
        {
            pm_encoded_t enc;
            tf->pop_bytes = 10u;
            if (!pm_nextafter(&env, tf->args[0], tf->args[1], fmt, &enc)) {
                pm_fallback(st, tf);
                return;
            }
            if (pm_check_fallback(st, tf, &env))
                return;
            pm_store_encoded(tf->args[1], &enc);
            pm_commit_exc(st, &env);
            st->fp68k_cnt++;
            return;
        }
        case 0x15u: /* FOSETXCP */
        {
            tf->pop_bytes = 6u;
            uint16_t idx = pm_r16(tf->args[0]);
            if (idx <= 4u) {
                uint8_t bit = (uint8_t)(1u << idx);
                if ((st->sane_env & bit) != 0u) {
                    pm_fallback(st, tf);
                    return;
                }
                st->sane_env |= (uint16_t)bit << SANE_EXC_SHIFT;
            }
            st->fp68k_cnt++;
            return;
        }
        case 0x17u: /* FOPROCENTRY */
            tf->pop_bytes = 6u;
            pm_w16(tf->args[0], st->sane_env);
            st->sane_env = 0u;
            pm_w16(0x0A4Au, 0u);
            st->fp68k_cnt++;
            return;
        case 0x19u: /* FOPROCEXIT */
        {
            tf->pop_bytes = 6u;
            uint16_t old_env = pm_r16(tf->args[0]);
            uint16_t cur_exc = st->sane_env & 0x1F00u;
            uint8_t  armed   = (uint8_t)(old_env & SANE_HALT_MASK);
            if ((((uint8_t)(cur_exc >> SANE_EXC_SHIFT)) & armed) != 0u) {
                pm_fallback(st, tf);
                return;
            }
            st->sane_env = old_env | cur_exc;
            pm_w16(0x0A4Au, st->sane_env);
            st->fp68k_cnt++;
            return;
        }
        case 0x1Bu: /* FOTESTXCP */
        {
            tf->pop_bytes = 6u;
            uint16_t idx = pm_r16(tf->args[0]);
            uint16_t flag = (idx <= 4u && (st->sane_env & (1u << (SANE_EXC_SHIFT + idx)))) ? 0x0100u : 0x0000u;
            pm_w16(tf->args[0], flag);
            st->fp68k_cnt++;
            return;
        }
        default:
            pm_fallback(st, tf);
            return;
        }
    }
}

void pm_handle_elems68k(panomath_resident_t *st, pm_trap_frame_t *tf)
{
    uint16_t op = tf->opword;
    uint8_t code = (uint8_t)(op & 0xFEu);
    fp_env_t env;
    pm_env_init(st, &env, 1u);

    tf->do_fallback = 0u;
    tf->flags       = 0u;
    tf->new_ccr     = 0u;
    tf->new_d0w     = 0u;

    fp_ext_t x, y, res;
    uint8_t sx = 0u, sy = 0u;

    switch (code) {
    case 0x00u: /* FOLNX */
    case 0x02u: /* FOLOG2X */
    case 0x04u: /* FOLN1X */
    case 0x06u: /* FOLOG21X */
    case 0x08u: /* FOEXPX */
    case 0x0Au: /* FOEXP2X */
    case 0x0Cu: /* FOEXP1X */
    case 0x0Eu: /* FOEXP21X */
    case 0x18u: /* FOSINX */
    case 0x1Au: /* FOCOSX */
    case 0x1Cu: /* FOTANX */
    case 0x1Eu: /* FOATANX */
    {
        if ((op & 0xC000u) != 0u) {
            pm_fallback(st, tf);
            return;
        }
        tf->pop_bytes = 6u;
        pm_read_ext80(tf->args[0], &x, &sx);
        if (sx)
            env.exc |= FP_EXC_INVAL;
        if (code == 0x00u)      fp_ln(&env, &res, &x);
        else if (code == 0x02u) fp_log2(&env, &res, &x);
        else if (code == 0x04u) fp_ln1p(&env, &res, &x);
        else if (code == 0x06u) fp_log21p(&env, &res, &x);
        else if (code == 0x08u) fp_exp_core(&env, &res, &x, 0u);
        else if (code == 0x0Au) fp_exp2_core(&env, &res, &x, 0u);
        else if (code == 0x0Cu) fp_exp_core(&env, &res, &x, 1u);
        else if (code == 0x0Eu) fp_exp2_core(&env, &res, &x, 1u);
        else if (code == 0x18u) fp_sincos_core(&env, &x, &res, &y);
        else if (code == 0x1Au) fp_sincos_core(&env, &x, &y, &res);
        else if (code == 0x1Cu) {
            fp_ext_t s, c;
            fp_sincos_core(&env, &x, &s, &c);
            fp_div(&env, &res, &s, &c, FP_PREC_EXT);
        } else {
            fp_atan(&env, &res, &x);
        }
        if (pm_check_fallback(st, tf, &env))
            return;
        pm_write_ext80(tf->args[0], &res);
        pm_commit_exc(st, &env);
        st->elems68k_cnt++;
        return;
    }
    case 0x10u: /* FOXPWRI */
    {
        if (op != 0x8010u) {
            pm_fallback(st, tf);
            return;
        }
        tf->pop_bytes = 10u;
        pm_read_ext80(tf->args[0], &x, &sx);
        if (sx)
            env.exc |= FP_EXC_INVAL;
        int16_t n = (int16_t)pm_r16(tf->args[1]);
        fp_pow_int(&env, &res, &x, n);
        if (pm_check_fallback(st, tf, &env))
            return;
        pm_write_ext80(tf->args[0], &res);
        pm_commit_exc(st, &env);
        st->elems68k_cnt++;
        return;
    }
    case 0x12u: /* FOXPWRY */
    {
        if (op != 0x8012u) {
            pm_fallback(st, tf);
            return;
        }
        tf->pop_bytes = 10u;
        pm_read_ext80(tf->args[0], &x, &sx);
        pm_read_ext80(tf->args[1], &y, &sy);
        if (sx || sy)
            env.exc |= FP_EXC_INVAL;
        fp_pow_real(&env, &res, &x, &y);
        if (pm_check_fallback(st, tf, &env))
            return;
        pm_write_ext80(tf->args[0], &res);
        pm_commit_exc(st, &env);
        st->elems68k_cnt++;
        return;
    }
    case 0x14u: /* FOCOMPOUND */
    case 0x16u: /* FOANNUITY */
    {
        if (op != 0xC014u && op != 0xC016u) {
            pm_fallback(st, tf);
            return;
        }
        tf->pop_bytes = 14u;
        pm_read_ext80(tf->args[2], &x, &sx); /* rate r */
        pm_read_ext80(tf->args[1], &y, &sy); /* periods n */
        if (sx || sy)
            env.exc |= FP_EXC_INVAL;
        if (code == 0x14u) fp_compound(&env, &res, &x, &y);
        else               fp_annuity(&env, &res, &x, &y);
        if (pm_check_fallback(st, tf, &env))
            return;
        pm_write_ext80(tf->args[0], &res);
        pm_commit_exc(st, &env);
        st->elems68k_cnt++;
        return;
    }
    case 0x20u: /* FORANDX */
    {
        if (op != 0x0020u) {
            pm_fallback(st, tf);
            return;
        }
        tf->pop_bytes = 6u;
        pm_read_ext80(tf->args[0], &x, &sx);
        if (sx) {
            env.exc |= FP_EXC_INVAL;
            res = x;
            res.mant |= 0x4000000000000000ULL;
        } else {
            uint32_t xi = (uint32_t)fp_ext_to_i32(&env, &x, 1, 2147483646, 1u);
            if (xi == 0u || xi >= 2147483647u)
                xi = 1u;
            uint64_t next = (uint64_t)xi * 16807ULL;
            next = (next & 0x7FFFFFFFULL) + (next >> 31);
            if (next >= 0x7FFFFFFFULL)
                next -= 0x7FFFFFFFULL;
            if (next == 0ULL)
                next = 1ULL;
            fp_ext_from_i32(&res, (int32_t)next);
        }
        if (pm_check_fallback(st, tf, &env))
            return;
        pm_write_ext80(tf->args[0], &res);
        pm_commit_exc(st, &env);
        st->elems68k_cnt++;
        return;
    }
    default:
        pm_fallback(st, tf);
        return;
    }
}
