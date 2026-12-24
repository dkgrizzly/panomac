/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared IEEE-754 Extended-Precision & Slot $D Hardware Multiplier Math Core */

#ifndef PANOMAC_FP_MATH_H
#define PANOMAC_FP_MATH_H

#include <stdint.h>

#define FP_CLS_ZERO 0u
#define FP_CLS_NORM 1u
#define FP_CLS_INF  2u
#define FP_CLS_NAN  3u

/* Rounding directions (68881 FPCR convention) */
#define FP_RND_RN   0u
#define FP_RND_RZ   1u
#define FP_RND_RM   2u
#define FP_RND_RP   3u

/* Rounding precisions (68881 FPCR convention) */
#define FP_PREC_EXT 0u
#define FP_PREC_SGL 1u
#define FP_PREC_DBL 2u

/* Exception flags */
#define FP_EXC_INVAL (1u << 0)
#define FP_EXC_UNFL  (1u << 1)
#define FP_EXC_OVFL  (1u << 2)
#define FP_EXC_DZ    (1u << 3)
#define FP_EXC_INEX  (1u << 4)
#define FP_EXC_SNAN  (1u << 5)

/* Slot $D hardware multiplier MMIO definitions */
#define FP_HW_ID_MAGIC 0x504D4650u /* 'PMFP' */

#define FP_HW_ID     0x00u
#define FP_HW_STATUS 0x04u
#define FP_HW_CMD    0x08u
#define FP_HW_A_HI   0x10u
#define FP_HW_A_LO   0x14u
#define FP_HW_B_HI   0x18u
#define FP_HW_B_LO   0x1Cu
#define FP_HW_RES3   0x20u
#define FP_HW_RES2   0x24u
#define FP_HW_RES1   0x28u
#define FP_HW_RES0   0x2Cu
#define FP_HW_CLZ    0x30u

#define FP_CMD_MUL64  1u
#define FP_CMD_DIV64  2u
#define FP_CMD_SQRT64 3u

#define FP_STAT_BUSY      (1u << 0)
#define FP_STAT_GUARD     (1u << 1)
#define FP_STAT_STICKY    (1u << 2)
#define FP_STAT_DIV_SHIFT (1u << 3)
#define FP_STAT_RES_LO_NZ (1u << 4)
#define FP_STAT_RESET     (1u << 31)

/* Exact 16-byte extended-precision unpacked representation */
typedef struct {
    uint64_t mant;
    int32_t  exp;
    uint8_t  sign;
    uint8_t  cls;
    uint8_t  pad[2];
} fp_ext_t;

typedef struct {
    uint8_t  rnd;
    uint8_t  prec;
    uint8_t  exc;
    uint8_t  quot_sign;
    uint8_t  quot_mag;
    uint8_t  hw_enabled;
    uint8_t  pad[2];
    uint32_t hw_base_32;
    uint32_t hw_base_24;
    volatile uint8_t *hw_busy;
    uint32_t *hw_mul_cnt;
    uint32_t *hw_div_cnt;
    uint32_t *hw_sqrt_cnt;
} fp_env_t;

static inline void fp_set_zero(fp_ext_t *out, uint8_t sign)
{
    out->mant = 0ULL;
    out->exp  = 0;
    out->sign = sign;
    out->cls  = FP_CLS_ZERO;
}

static inline void fp_set_inf(fp_ext_t *out, uint8_t sign)
{
    out->mant = 0ULL;
    out->exp  = 0;
    out->sign = sign;
    out->cls  = FP_CLS_INF;
}

static inline void fp_set_nan(fp_ext_t *out, uint8_t sign, uint64_t payload)
{
    out->mant = payload ? (payload | 0x4000000000000000ULL) : 0x7FFFFFFFFFFFFFFFULL;
    out->exp  = 0;
    out->sign = sign;
    out->cls  = FP_CLS_NAN;
}

static inline void fp_neg(fp_ext_t *out, const fp_ext_t *v)
{
    *out = *v;
    if (out->cls != FP_CLS_NAN)
        out->sign ^= 1u;
}

static inline void fp_abs(fp_ext_t *out, const fp_ext_t *v)
{
    *out = *v;
    if (out->cls != FP_CLS_NAN)
        out->sign = 0u;
}

uint32_t fp_clz64(uint64_t x);
uint64_t fp_shl64(uint64_t v, uint32_t s);
uint64_t fp_shr64(uint64_t v, uint32_t s);
int      fp_round_inc(uint8_t rnd, uint8_t sign, uint8_t lsb, uint8_t guard, uint8_t sticky);
int      fp_cmp_mag(const fp_ext_t *a, const fp_ext_t *b);

void     fp_ext_make_raw(fp_ext_t *out, uint8_t sign, int32_t exp, uint64_t mant);
void     fp_ext_from_i32(fp_ext_t *out, int32_t v);
void     fp_ext_from_i64(fp_ext_t *out, int64_t v);
void     fp_ext_round(fp_env_t *env, fp_ext_t *out, uint8_t sign, int32_t exp,
                      uint64_t mant, uint8_t guard, uint8_t sticky, int8_t prec_ovr);

void     fp_decode_s(fp_ext_t *out, uint32_t v);
uint32_t fp_encode_s(fp_env_t *env, const fp_ext_t *vin);
void     fp_decode_d(fp_ext_t *out, uint32_t hi, uint32_t lo);
void     fp_encode_d(fp_env_t *env, const fp_ext_t *vin, uint32_t *hi_out, uint32_t *lo_out);
void     fp_decode_x80(fp_ext_t *out, uint16_t w0, uint32_t hi, uint32_t lo);
void     fp_encode_x80(const fp_ext_t *v, uint16_t *w0_out, uint32_t *hi_out, uint32_t *lo_out);

void     fp_add(fp_env_t *env, fp_ext_t *out, const fp_ext_t *a, const fp_ext_t *b, int8_t prec_ovr);
void     fp_sub(fp_env_t *env, fp_ext_t *out, const fp_ext_t *a, const fp_ext_t *b, int8_t prec_ovr);
void     fp_mul(fp_env_t *env, fp_ext_t *out, const fp_ext_t *a, const fp_ext_t *b, int8_t prec_ovr);
void     fp_div(fp_env_t *env, fp_ext_t *out, const fp_ext_t *a, const fp_ext_t *b, int8_t prec_ovr);
void     fp_sqrt(fp_env_t *env, fp_ext_t *out, const fp_ext_t *a);

void     fp_round_int(fp_env_t *env, fp_ext_t *out, const fp_ext_t *a, uint8_t force_rz);
int32_t  fp_ext_to_i32(fp_env_t *env, const fp_ext_t *a, int32_t min_v, int32_t max_v, uint8_t force_rz);
int64_t  fp_ext_to_i64(fp_env_t *env, const fp_ext_t *a, uint8_t *invalid_out);

void     fp_rem_mod(fp_env_t *env, fp_ext_t *out, const fp_ext_t *a, const fp_ext_t *b, uint8_t is_ieee);
void     fp_scale(fp_env_t *env, fp_ext_t *out, const fp_ext_t *dst, const fp_ext_t *src);

void     fp_rom_const(fp_ext_t *out, uint8_t idx);
void     fp_pow10_int(fp_env_t *env, fp_ext_t *out, int32_t e);
void     fp_decode_packed(fp_env_t *env, fp_ext_t *out, uint32_t w0, uint32_t w1, uint32_t w2);
void     fp_encode_packed(fp_env_t *env, const fp_ext_t *v, int8_t k_factor,
                          uint32_t *w0, uint32_t *w1, uint32_t *w2);

void     fp_ln(fp_env_t *env, fp_ext_t *out, const fp_ext_t *xin);
void     fp_ln1p(fp_env_t *env, fp_ext_t *out, const fp_ext_t *xin);
void     fp_log2(fp_env_t *env, fp_ext_t *out, const fp_ext_t *xin);
void     fp_log21p(fp_env_t *env, fp_ext_t *out, const fp_ext_t *xin);
void     fp_exp_core(fp_env_t *env, fp_ext_t *out, const fp_ext_t *x, uint8_t sub_one);
void     fp_exp2_core(fp_env_t *env, fp_ext_t *out, const fp_ext_t *x, uint8_t sub_one);
void     fp_sincos_core(fp_env_t *env, const fp_ext_t *x, fp_ext_t *sin_out, fp_ext_t *cos_out);
void     fp_atan(fp_env_t *env, fp_ext_t *out, const fp_ext_t *xin);
void     fp_pow_int(fp_env_t *env, fp_ext_t *out, const fp_ext_t *x, int16_t n);
void     fp_pow_real(fp_env_t *env, fp_ext_t *out, const fp_ext_t *x, const fp_ext_t *y);
void     fp_compound(fp_env_t *env, fp_ext_t *out, const fp_ext_t *rate, const fp_ext_t *nper);
void     fp_annuity(fp_env_t *env, fp_ext_t *out, const fp_ext_t *rate, const fp_ext_t *nper);

#endif /* PANOMAC_FP_MATH_H */