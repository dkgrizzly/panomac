/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 68881/68882 F-Line Coprocessor Emulator (Vector 11) for Slot $D (.PanoFPU) */

#include <stddef.h>
#include "fpu_emu.h"

_Static_assert(sizeof(fpu_regs_frame_t) == 76u, "fpu_regs_frame_t size mismatch");
_Static_assert(offsetof(fpu_regs_frame_t, a) == 32u, "frame.a offset mismatch");
_Static_assert(offsetof(fpu_regs_frame_t, pc) == 64u, "frame.pc offset mismatch");
_Static_assert(offsetof(fpu_regs_frame_t, orig_ssp) == 68u, "frame.orig_ssp offset mismatch");
_Static_assert(offsetof(fpu_regs_frame_t, sr) == 72u, "frame.sr offset mismatch");
_Static_assert(offsetof(fpu_regs_frame_t, fmt_vec) == 74u, "frame.fmt_vec offset mismatch");
_Static_assert(offsetof(fpu_ctx_t, frame) == 0u, "ctx.frame offset mismatch");
_Static_assert(offsetof(fpu_ctx_t, orig_vec11) == 76u, "ctx.orig_vec11 offset mismatch");
_Static_assert(offsetof(fpu_ctx_t, emu_stack) == 80u, "ctx.emu_stack offset mismatch");
#if defined(__m68k__) && !defined(HOST_UNIT_TEST)
_Static_assert(sizeof(fpu_ext_t) == 16u, "fpu_ext_t size mismatch");
_Static_assert(offsetof(fpu_ctx_t, fp) == 1104u, "ctx.fp offset mismatch");
_Static_assert(offsetof(fpu_ctx_t, fpcr) == 1232u, "ctx.fpcr offset mismatch");
_Static_assert(offsetof(fpu_ctx_t, fpsr) == 1236u, "ctx.fpsr offset mismatch");
_Static_assert(offsetof(fpu_ctx_t, fpiar) == 1240u, "ctx.fpiar offset mismatch");
_Static_assert(offsetof(fpu_ctx_t, idle) == 1256u, "ctx.idle offset mismatch");
#endif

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

static void fpsr_set_exc(fpu_ctx_t *ctx, uint32_t exc)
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

static void fpu_env_begin(fpu_ctx_t *ctx, fp_env_t *env)
{
    env->rnd         = (uint8_t)((ctx->fpcr >> FPCR_RND_SHIFT) & 3u);
    env->prec        = (uint8_t)((ctx->fpcr >> FPCR_PREC_SHIFT) & 3u);
    env->exc         = 0u;
    env->quot_sign   = 0u;
    env->quot_mag    = 0u;
    env->hw_enabled  = ctx->hw_enabled;
    env->pad[0]      = 0u;
    env->pad[1]      = 0u;
    env->hw_base_32  = ctx->hw_base_32;
    env->hw_base_24  = ctx->hw_base_24;
    env->hw_busy     = 0;
    env->hw_mul_cnt  = &ctx->hw_mul_cnt;
    env->hw_div_cnt  = &ctx->hw_div_cnt;
    env->hw_sqrt_cnt = &ctx->hw_sqrt_cnt;
}

static void fpu_env_commit(fpu_ctx_t *ctx, const fp_env_t *env)
{
    uint32_t exc = 0u;
    if (env->exc & FP_EXC_SNAN)  exc |= FPSR_EXC_SNAN;
    if (env->exc & FP_EXC_INVAL) exc |= FPSR_EXC_OPERR;
    if (env->exc & FP_EXC_OVFL)  exc |= FPSR_EXC_OVFL;
    if (env->exc & FP_EXC_UNFL)  exc |= FPSR_EXC_UNFL;
    if (env->exc & FP_EXC_DZ)    exc |= FPSR_EXC_DZ;
    if (env->exc & FP_EXC_INEX)  exc |= FPSR_EXC_INEX2;
    if (exc != 0u)
        fpsr_set_exc(ctx, exc);
}

static void update_fpcc(fpu_ctx_t *ctx, const fpu_ext_t *v)
{
    uint32_t cc = v->sign ? FPSR_N : 0u;
    if (v->cls == FPU_CLS_ZERO)
        cc |= FPSR_Z;
    else if (v->cls == FPU_CLS_INF)
        cc |= FPSR_I;
    else if (v->cls == FPU_CLS_NAN)
        cc |= FPSR_NAN;
    ctx->fpsr = (ctx->fpsr & ~FPSR_CC_MASK) | cc;
}

static void fp_cmp_set_cc(fpu_ctx_t *ctx, fp_env_t *env,
                          const fpu_ext_t *dst, const fpu_ext_t *src)
{
    fpu_ext_t t;
    if (dst->cls == FPU_CLS_NAN || src->cls == FPU_CLS_NAN) {
        fp_set_nan(&t, (dst->cls == FPU_CLS_NAN) ? dst->sign : src->sign, 1ULL);
        update_fpcc(ctx, &t);
        return;
    }
    if (dst->cls == FPU_CLS_ZERO && src->cls == FPU_CLS_ZERO) {
        fp_set_zero(&t, dst->sign);
        update_fpcc(ctx, &t);
        return;
    }
    if (dst->cls == FPU_CLS_INF && src->cls == FPU_CLS_INF && dst->sign == src->sign) {
        fp_set_zero(&t, dst->sign);
        update_fpcc(ctx, &t);
        return;
    }
    fp_sub(env, &t, dst, src, FP_PREC_EXT);
    update_fpcc(ctx, &t);
}

static __attribute__((noinline)) void eval_arith(fpu_ctx_t *ctx, uint8_t op,
                                                 fpu_ext_t *out, const fpu_ext_t *dst,
                                                 const fpu_ext_t *src, uint8_t *write_dst)
{
    fp_env_t env;
    fpu_env_begin(ctx, &env);

    int8_t prec = -1;
    uint8_t base_op = (uint8_t)(op & 0x3Fu);
    if ((op & 0x40u) != 0u)
        prec = ((op & 0x04u) != 0u) ? (int8_t)FP_PREC_DBL : (int8_t)FP_PREC_SGL;

    fpu_ext_t t1, t2, t3;
    *write_dst = 1u;
    switch (base_op) {
    case 0x00u: /* FMOVE */
        fp_ext_round(&env, out, src->sign, src->exp, src->mant, 0u, 0u, prec);
        if (src->cls != FPU_CLS_NORM)
            *out = *src;
        break;
    case 0x01u: /* FINT */
        fp_round_int(&env, out, src, 0u);
        break;
    case 0x02u: /* FSINH */
        if (src->cls != FPU_CLS_NORM) { *out = *src; break; }
        fp_exp_core(&env, &t1, src, 0u);
        fp_neg(&t2, src);
        fp_exp_core(&env, &t2, &t2, 0u);
        fp_sub(&env, &t3, &t1, &t2, FP_PREC_EXT);
        if (t3.cls == FPU_CLS_NORM) t3.exp--;
        fp_ext_round(&env, out, t3.sign, t3.exp, t3.mant, 0u, 0u, prec);
        break;
    case 0x03u: /* FINTRZ */
        fp_round_int(&env, out, src, 1u);
        break;
    case 0x04u: /* FSQRT */
        fp_sqrt(&env, out, src);
        break;
    case 0x06u: /* FLOGNP1 */
        fp_ln1p(&env, out, src);
        break;
    case 0x08u: /* FETOXM1 */
        fp_exp_core(&env, out, src, 1u);
        break;
    case 0x09u: /* FTANH */
        if (src->cls == FPU_CLS_NAN || src->cls == FPU_CLS_ZERO) { *out = *src; break; }
        if (src->cls == FPU_CLS_INF) {
            fp_rom_const(out, 0x32u);
            if (src->sign) fp_neg(out, out);
            break;
        }
        fp_exp_core(&env, &t1, src, 0u);
        fp_neg(&t2, src);
        fp_exp_core(&env, &t2, &t2, 0u);
        fp_sub(&env, &t3, &t1, &t2, FP_PREC_EXT);
        fp_add(&env, &t1, &t1, &t2, FP_PREC_EXT);
        fp_div(&env, out, &t3, &t1, prec);
        break;
    case 0x0Au: /* FATAN */
        fp_atan(&env, out, src);
        break;
    case 0x0Cu: /* FASIN */
        if (src->cls == FPU_CLS_NAN || src->cls == FPU_CLS_ZERO) { *out = *src; break; }
        fp_rom_const(&t1, 0x32u);
        fp_mul(&env, &t2, src, src, FP_PREC_EXT);
        fp_sub(&env, &t3, &t1, &t2, FP_PREC_EXT);
        if (t3.sign || t3.cls == FPU_CLS_INF) {
            env.exc |= FP_EXC_INVAL;
            fp_set_nan(out, 0u, 0ULL);
            break;
        }
        if (t3.cls == FPU_CLS_ZERO) {
            fp_rom_const(out, 0x00u);
            out->exp--;
            if (src->sign) fp_neg(out, out);
            break;
        }
        fp_sqrt(&env, &t1, &t3);
        fp_div(&env, &t2, src, &t1, prec);
        fp_atan(&env, out, &t2);
        break;
    case 0x0Du: /* FATANH */
        if (src->cls == FPU_CLS_NAN || src->cls == FPU_CLS_ZERO) { *out = *src; break; }
        fp_rom_const(&t1, 0x32u);
        fp_add(&env, &t2, &t1, src, FP_PREC_EXT);
        fp_sub(&env, &t3, &t1, src, FP_PREC_EXT);
        fp_div(&env, &t1, &t2, &t3, FP_PREC_EXT);
        fp_ln(&env, out, &t1);
        if (out->cls == FPU_CLS_NORM) out->exp--;
        break;
    case 0x0Eu: /* FSIN */
        fp_sincos_core(&env, src, out, 0);
        break;
    case 0x0Fu: /* FTAN */
        fp_sincos_core(&env, src, &t1, &t2);
        fp_div(&env, out, &t1, &t2, prec);
        break;
    case 0x10u: /* FETOX */
        fp_exp_core(&env, out, src, 0u);
        break;
    case 0x11u: /* FTWOTOX */
        fp_exp2_core(&env, out, src, 0u);
        break;
    case 0x12u: /* FTENTOX */
        fp_rom_const(&t1, 0x31u);
        fp_mul(&env, &t2, src, &t1, FP_PREC_EXT);
        fp_exp_core(&env, out, &t2, 0u);
        break;
    case 0x14u: /* FLOGN */
        fp_ln(&env, out, src);
        break;
    case 0x15u: /* FLOG10 */
        fp_ln(&env, &t1, src);
        fp_rom_const(&t2, 0x0Eu);
        fp_mul(&env, out, &t1, &t2, prec);
        break;
    case 0x16u: /* FLOG2 */
        fp_log2(&env, out, src);
        break;
    case 0x18u: /* FABS */
        if (src->cls != FPU_CLS_NORM) { fp_abs(out, src); break; }
        fp_ext_round(&env, out, 0u, src->exp, src->mant, 0u, 0u, prec);
        break;
    case 0x19u: /* FCOSH */
        if (src->cls == FPU_CLS_NAN) { *out = *src; break; }
        if (src->cls == FPU_CLS_INF) { fp_set_inf(out, 0u); break; }
        fp_exp_core(&env, &t1, src, 0u);
        fp_neg(&t2, src);
        fp_exp_core(&env, &t2, &t2, 0u);
        fp_add(&env, &t3, &t1, &t2, FP_PREC_EXT);
        if (t3.cls == FPU_CLS_NORM) t3.exp--;
        fp_ext_round(&env, out, t3.sign, t3.exp, t3.mant, 0u, 0u, prec);
        break;
    case 0x1Au: /* FNEG */
        fp_neg(out, src);
        break;
    case 0x1Cu: /* FACOS */
        fp_rom_const(&t1, 0x32u);
        fp_mul(&env, &t2, src, src, FP_PREC_EXT);
        fp_sub(&env, &t3, &t1, &t2, FP_PREC_EXT);
        if (t3.sign || t3.cls == FPU_CLS_INF) {
            env.exc |= FP_EXC_INVAL;
            fp_set_nan(out, 0u, 0ULL);
            break;
        }
        fp_rom_const(&t1, 0x00u);
        t1.exp--;
        if (t3.cls == FPU_CLS_ZERO) {
            if (src->sign) fp_neg(&t2, &t1);
            else           t2 = t1;
        } else {
            fp_sqrt(&env, &t2, &t3);
            fp_div(&env, &t3, src, &t2, FP_PREC_EXT);
            fp_atan(&env, &t2, &t3);
        }
        fp_sub(&env, out, &t1, &t2, prec);
        break;
    case 0x1Du: /* FCOS */
        fp_sincos_core(&env, src, 0, out);
        break;
    case 0x1Eu: /* FGETEXP */
        if (src->cls == FPU_CLS_NAN) { *out = *src; break; }
        if (src->cls == FPU_CLS_INF) { env.exc |= FP_EXC_INVAL; fp_set_nan(out, 0u, 0ULL); break; }
        if (src->cls == FPU_CLS_ZERO) { fp_set_zero(out, src->sign); break; }
        fp_ext_from_i32(out, src->exp);
        break;
    case 0x1Fu: /* FGETMAN */
        if (src->cls == FPU_CLS_NAN) { *out = *src; break; }
        if (src->cls == FPU_CLS_INF) { env.exc |= FP_EXC_INVAL; fp_set_nan(out, 0u, 0ULL); break; }
        if (src->cls == FPU_CLS_ZERO) { fp_set_zero(out, src->sign); break; }
        *out = *src;
        out->exp = 0;
        break;
    case 0x20u: /* FDIV */
        fp_div(&env, out, dst, src, prec);
        break;
    case 0x21u: /* FMOD */
        fp_rem_mod(&env, out, dst, src, 0u);
        ctx->fpsr = (ctx->fpsr & ~FPSR_QUOT_MASK) |
                    ((((uint32_t)env.quot_sign << 7) | (env.quot_mag & 0x7Fu)) << FPSR_QUOT_SHIFT);
        break;
    case 0x22u: /* FADD */
        fp_add(&env, out, dst, src, prec);
        break;
    case 0x23u: /* FMUL */
        fp_mul(&env, out, dst, src, prec);
        break;
    case 0x24u: /* FSGLDIV */
        fp_div(&env, out, dst, src, (int8_t)FP_PREC_SGL);
        break;
    case 0x25u: /* FREM */
        fp_rem_mod(&env, out, dst, src, 1u);
        ctx->fpsr = (ctx->fpsr & ~FPSR_QUOT_MASK) |
                    ((((uint32_t)env.quot_sign << 7) | (env.quot_mag & 0x7Fu)) << FPSR_QUOT_SHIFT);
        break;
    case 0x26u: /* FSCALE */
        fp_scale(&env, out, dst, src);
        break;
    case 0x27u: /* FSGLMUL */
        fp_mul(&env, out, dst, src, (int8_t)FP_PREC_SGL);
        break;
    case 0x28u: /* FSUB */
        fp_sub(&env, out, dst, src, prec);
        break;
    case 0x38u: /* FCMP */
        *write_dst = 0u;
        fp_cmp_set_cc(ctx, &env, dst, src);
        break;
    case 0x3Au: /* FTST */
        *write_dst = 0u;
        update_fpcc(ctx, src);
        break;
    default:
        *write_dst = 0u;
        break;
    }

    fpu_env_commit(ctx, &env);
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

static int ea_decode(fpu_ctx_t *ctx, uint16_t ea_bits, uint32_t xfer_bytes,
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
    case 0u:
        loc->is_reg = 1u;
        return 0;
    case 1u:
        loc->is_reg = 1u;
        loc->is_areg = 1u;
        return 0;
    case 2u:
        loc->addr = ctx->frame.a[reg];
        return 0;
    case 3u:
        loc->addr = ctx->frame.a[reg];
        loc->post_inc = 1u;
        ctx->frame.a[reg] += step;
        return 0;
    case 4u:
        ctx->frame.a[reg] -= step;
        loc->addr = ctx->frame.a[reg];
        loc->pre_dec = 1u;
        return 0;
    case 5u: {
        int32_t d16 = (int32_t)(int16_t)mem_r16(*cur_pc);
        *cur_pc += 2u;
        loc->addr = ctx->frame.a[reg] + (uint32_t)d16;
        return 0;
    }
    case 6u:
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

static void read_operand(fpu_ctx_t *ctx, fpu_ext_t *out,
                         const ea_loc_t *loc, uint8_t fmt, uint8_t is_imm)
{
    fp_env_t env;
    fpu_env_begin(ctx, &env);

    if (loc->is_reg) {
        uint32_t v = loc->is_areg ? ctx->frame.a[loc->reg] : ctx->frame.d[loc->reg];
        switch (fmt) {
        case 0u: fp_ext_from_i32(out, (int32_t)v); break;
        case 1u: fp_decode_s(out, v); break;
        case 4u: fp_ext_from_i32(out, (int32_t)(int16_t)(v & 0xFFFFu)); break;
        case 6u: fp_ext_from_i32(out, (int32_t)(int8_t)(v & 0xFFu)); break;
        default: fp_set_zero(out, 0u); break;
        }
        fpu_env_commit(ctx, &env);
        return;
    }
    uint32_t a = loc->addr;
    switch (fmt) {
    case 0u: fp_ext_from_i32(out, (int32_t)mem_r32(a)); break;
    case 1u: fp_decode_s(out, mem_r32(a)); break;
    case 2u: {
        uint16_t w0 = mem_r16(a);
        uint32_t hi = mem_r32(a + 4u);
        uint32_t lo = mem_r32(a + 8u);
        fp_decode_x80(out, w0, hi, lo);
        break;
    }
    case 3u:
    case 7u:
        fp_decode_packed(&env, out, mem_r32(a), mem_r32(a + 4u), mem_r32(a + 8u));
        break;
    case 4u: fp_ext_from_i32(out, (int32_t)(int16_t)mem_r16(a)); break;
    case 5u: fp_decode_d(out, mem_r32(a), mem_r32(a + 4u)); break;
    case 6u: {
        uint8_t b = is_imm ? (uint8_t)(mem_r16(a) & 0xFFu) : mem_r8(a);
        fp_ext_from_i32(out, (int32_t)(int8_t)b);
        break;
    }
    default: fp_set_zero(out, 0u); break;
    }
    fpu_env_commit(ctx, &env);
}

static void write_operand(fpu_ctx_t *ctx, const ea_loc_t *loc, uint8_t fmt,
                          int8_t k_factor, const fpu_ext_t *val)
{
    fp_env_t env;
    fpu_env_begin(ctx, &env);

    if (loc->is_reg) {
        uint32_t *r = loc->is_areg ? &ctx->frame.a[loc->reg] : &ctx->frame.d[loc->reg];
        switch (fmt) {
        case 0u: *r = (uint32_t)fp_ext_to_i32(&env, val, (-2147483647 - 1), 2147483647, 0u); break;
        case 1u: *r = fp_encode_s(&env, val); break;
        case 4u: *r = (*r & 0xFFFF0000u) | (uint16_t)fp_ext_to_i32(&env, val, -32768, 32767, 0u); break;
        case 6u: *r = (*r & 0xFFFFFF00u) | (uint8_t)fp_ext_to_i32(&env, val, -128, 127, 0u); break;
        default: break;
        }
        fpu_env_commit(ctx, &env);
        return;
    }
    uint32_t a = loc->addr;
    switch (fmt) {
    case 0u: mem_w32(a, (uint32_t)fp_ext_to_i32(&env, val, (-2147483647 - 1), 2147483647, 0u)); break;
    case 1u: mem_w32(a, fp_encode_s(&env, val)); break;
    case 2u: {
        uint16_t w0 = 0u;
        uint32_t hi = 0u, lo = 0u;
        fp_encode_x80(val, &w0, &hi, &lo);
        mem_w16(a, w0);
        mem_w16(a + 2u, 0u);
        mem_w32(a + 4u, hi);
        mem_w32(a + 8u, lo);
        break;
    }
    case 3u:
    case 7u: {
        uint32_t w0 = 0u, w1 = 0u, w2 = 0u;
        fp_encode_packed(&env, val, k_factor, &w0, &w1, &w2);
        mem_w32(a, w0);
        mem_w32(a + 4u, w1);
        mem_w32(a + 8u, w2);
        break;
    }
    case 4u: mem_w16(a, (uint16_t)fp_ext_to_i32(&env, val, -32768, 32767, 0u)); break;
    case 5u: {
        uint32_t hi = 0u, lo = 0u;
        fp_encode_d(&env, val, &hi, &lo);
        mem_w32(a, hi);
        mem_w32(a + 4u, lo);
        break;
    }
    case 6u: mem_w8(a, (uint8_t)fp_ext_to_i32(&env, val, -128, 127, 0u)); break;
    default: break;
    }
    fpu_env_commit(ctx, &env);
}

static uint8_t eval_cond(fpu_ctx_t *ctx, uint8_t cond)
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

static void fpu_reset_state(fpu_ctx_t *ctx)
{
    for (uint8_t i = 0u; i < 8u; i++)
        fp_set_zero(&ctx->fp[i], 0u);
    ctx->fpcr = 0u;
    ctx->fpsr = 0u;
    ctx->fpiar = 0u;
    ctx->idle = 0u;
}

void fpu_init_ctx(fpu_ctx_t *ctx)
{
    fpu_reset_state(ctx);
    ctx->installed = 0u;
    ctx->orig_vec11 = 0u;
    ctx->slot = 0u;
    ctx->hw_present = 0u;
    ctx->hw_enabled = 0u;
    ctx->hw_mul_cnt = 0u;
    ctx->hw_div_cnt = 0u;
    ctx->hw_sqrt_cnt = 0u;
    ctx->hw_base_32 = 0u;
    ctx->hw_base_24 = 0u;
}

#ifndef HOST_UNIT_TEST
void fpu_install(fpu_ctx_t *ctx, void *tramp_fn)
{
    if (!ctx || !tramp_fn)
        return;
    fpu_init_ctx(ctx);
    uint32_t ctx_a = (uint32_t)(uintptr_t)ctx;
    uint32_t fn_a  = (uint32_t)(uintptr_t)tramp_fn;
    ctx->stub[0] = 0x2F3Cu;
    ctx->stub[1] = (uint16_t)(ctx_a >> 16);
    ctx->stub[2] = (uint16_t)(ctx_a & 0xFFFFu);
    ctx->stub[3] = 0x4EF9u;
    ctx->stub[4] = (uint16_t)(fn_a >> 16);
    ctx->stub[5] = (uint16_t)(fn_a & 0xFFFFu);
    ctx->installed = 1u;
    fpu_ensure_vector(ctx);
}

void fpu_ensure_vector(fpu_ctx_t *ctx)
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

void fpu_uninstall(fpu_ctx_t *ctx)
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
void fpu_install(fpu_ctx_t *ctx, void *tramp_fn) { (void)tramp_fn; fpu_init_ctx(ctx); }
void fpu_ensure_vector(fpu_ctx_t *ctx) { (void)ctx; }
void fpu_uninstall(fpu_ctx_t *ctx) { (void)ctx; }
#endif

void fpu_fast_reg_alu(fpu_ctx_t *ctx, uint32_t cmd)
{
    uint8_t src_reg = (uint8_t)((cmd >> 10) & 7u);
    uint8_t dst_reg = (uint8_t)((cmd >> 7) & 7u);
    uint8_t op      = (uint8_t)(cmd & 0x7Fu);
    fpu_ext_t src   = ctx->fp[src_reg];
    fpu_ext_t res;
    fp_env_t env;

    ctx->fpsr &= ~FPSR_EXC_MASK;
    fpu_env_begin(ctx, &env);
    switch (op) {
    case 0x04u: fp_sqrt(&env, &res, &src); break;
    case 0x20u: fp_div(&env, &res, &ctx->fp[dst_reg], &src, -1); break;
    case 0x22u: fp_add(&env, &res, &ctx->fp[dst_reg], &src, -1); break;
    case 0x23u: fp_mul(&env, &res, &ctx->fp[dst_reg], &src, -1); break;
    default:    fp_sub(&env, &res, &ctx->fp[dst_reg], &src, -1); break; /* 0x28 */
    }
    fpu_env_commit(ctx, &env);
    ctx->fp[dst_reg] = res;
    update_fpcc(ctx, &res);
}

int32_t fpu_emulate(fpu_ctx_t *ctx)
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
                    fp_rom_const(&src, (uint8_t)(cmd & 0x7Fu));
                    op = 0u;
                } else {
                    ea_loc_t loc;
                    uint8_t is_imm = ((op1 & 0x3Fu) == 0x3Cu) ? 1u : 0u;
                    if (ea_decode(ctx, op1, fmt_size(sfmt), &cur_pc, &loc) != 0)
                        return -1;
                    read_operand(ctx, &src, &loc, sfmt, is_imm);
                }
            }

            if ((op & 0x3Fu) >= 0x30u && (op & 0x3Fu) <= 0x37u) {
                fpu_ext_t s, c;
                fp_env_t env;
                ctx->fpsr &= ~FPSR_EXC_MASK;
                fpu_env_begin(ctx, &env);
                fp_sincos_core(&env, &src, &s, &c);
                fpu_env_commit(ctx, &env);
                ctx->fp[cmd & 7u] = c;
                ctx->fp[dst_reg] = s;
                update_fpcc(ctx, &s);
            } else {
                uint8_t wr = 1u;
                fpu_ext_t res;
                ctx->fpsr &= ~FPSR_EXC_MASK;
                eval_arith(ctx, op, &res, &ctx->fp[dst_reg], &src, &wr);
                if (wr) {
                    ctx->fp[dst_reg] = res;
                    update_fpcc(ctx, &res);
                }
            }
            ctx->frame.pc = cur_pc;
            return 0;
        }

        if (grp == 3u) {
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
            write_operand(ctx, &loc, dfmt, k_factor, &ctx->fp[sreg]);
            ctx->frame.pc = cur_pc;
            return 0;
        }

        if (grp == 4u || grp == 5u) {
            uint8_t dir = (grp == 5u) ? 1u : 0u;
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

        if (grp == 6u || grp == 7u) {
            uint8_t dir = (grp == 7u) ? 1u : 0u;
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
                for (uint8_t r = 0u; r < 8u; r++) {
                    if (mask & (1u << r)) {
                        uint16_t w0 = 0u; uint32_t hi = 0u, lo = 0u;
                        fp_encode_x80(&ctx->fp[r], &w0, &hi, &lo);
                        mem_w16(a, w0); mem_w16(a + 2u, 0u);
                        mem_w32(a + 4u, hi); mem_w32(a + 8u, lo);
                        a += 12u;
                    }
                }
            } else {
                for (uint8_t b = 0u; b < 8u; b++) {
                    if (mask & (0x80u >> b)) {
                        if (dir) {
                            uint16_t w0 = 0u; uint32_t hi = 0u, lo = 0u;
                            fp_encode_x80(&ctx->fp[b], &w0, &hi, &lo);
                            mem_w16(a, w0); mem_w16(a + 2u, 0u);
                            mem_w32(a + 4u, hi); mem_w32(a + 8u, lo);
                        } else {
                            uint16_t w0 = mem_r16(a);
                            uint32_t hi = mem_r32(a + 4u);
                            uint32_t lo = mem_r32(a + 8u);
                            fp_decode_x80(&ctx->fp[b], w0, hi, lo);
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

    if (type == 1u) {
        uint16_t pred = mem_r16(cur_pc);
        cur_pc += 2u;
        uint8_t cond = (uint8_t)(pred & 0x3Fu);
        uint8_t mode = (uint8_t)((op1 >> 3) & 7u);
        uint8_t reg  = (uint8_t)(op1 & 7u);
        ctx->idle = 1u;

        if (mode == 1u) {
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
        if (mode == 7u && (reg == 2u || reg == 3u || reg == 4u)) {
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

    if (type == 2u || type == 3u) {
        uint8_t cond = (uint8_t)(op1 & 0x3Fu);
        if (op1 == 0xF280u) {
            uint16_t disp = mem_r16(cur_pc);
            if (disp == 0u) {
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

    if (type == 4u) {
        uint32_t fsz = ctx->idle ? 60u : 4u;
        ea_loc_t loc;
        if (ea_decode(ctx, op1, fsz, &cur_pc, &loc) != 0 || loc.is_reg)
            return -1;
        uint32_t a = loc.addr;
        if (!ctx->idle) {
            mem_w32(a, 0x00000000u);
        } else {
            mem_w32(a, 0x1F380000u);
            for (uint32_t i = 4u; i < 60u; i += 4u)
                mem_w32(a + i, 0u);
        }
        ctx->frame.pc = cur_pc;
        return 0;
    }

    if (type == 5u) {
        uint8_t mode = (uint8_t)((op1 >> 3) & 7u);
        uint8_t reg  = (uint8_t)(op1 & 7u);
        uint32_t addr;
        if (mode == 3u) {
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
