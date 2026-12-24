/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 68881/68882 F-Line Coprocessor Emulator State & API for Slot $D (.PanoFPU) */

#ifndef FPU_EMU_H
#define FPU_EMU_H

#include <stdint.h>

#define FPU_CLS_ZERO 0u
#define FPU_CLS_NORM 1u
#define FPU_CLS_INF  2u
#define FPU_CLS_NAN  3u

#define FPU_HW_ID_MAGIC 0x504D4650u /* 'PMFP' */

#define FPU_HW_ID     0x00u
#define FPU_HW_STATUS 0x04u
#define FPU_HW_CMD    0x08u
#define FPU_HW_A_HI   0x10u
#define FPU_HW_A_LO   0x14u
#define FPU_HW_B_HI   0x18u
#define FPU_HW_B_LO   0x1Cu
#define FPU_HW_RES3   0x20u
#define FPU_HW_RES2   0x24u
#define FPU_HW_RES1   0x28u
#define FPU_HW_RES0   0x2Cu
#define FPU_HW_CLZ    0x30u

#define FPU_CMD_MUL64  1u
#define FPU_CMD_DIV64  2u
#define FPU_CMD_SQRT64 3u

#define FPU_STAT_BUSY      (1u << 0)
#define FPU_STAT_GUARD     (1u << 1)
#define FPU_STAT_STICKY    (1u << 2)
#define FPU_STAT_DIV_SHIFT (1u << 3)
#define FPU_STAT_RES_LO_NZ (1u << 4)
#define FPU_STAT_RESET     (1u << 31)

typedef struct {
    uint64_t mant;
    int32_t  exp;
    uint8_t  sign;
    uint8_t  cls;
    uint8_t  pad[2];
} fpu_ext_t;

/* Exact layout shared with slotD_drvr.S fpu_fline_trampoline (76 bytes) */
typedef struct {
    uint32_t d[8];      /* +0..+28  */
    uint32_t a[8];      /* +32..+60 (a[6]=+56, a[7]=+60) */
    uint32_t pc;        /* +64      */
    uint32_t orig_ssp;  /* +68      */
    uint16_t sr;        /* +72      */
    uint16_t fmt_vec;   /* +74      */
} fpu_regs_frame_t;

typedef struct {
    fpu_regs_frame_t frame;          /* +0    (76 B)  */
    uint32_t         orig_vec11;     /* +76   (4 B)   */
    uint32_t         emu_stack[256]; /* +80   (1024 B, top at +1104) */
    fpu_ext_t        fp[8];
    uint32_t         fpcr;
    uint32_t         fpsr;
    uint32_t         fpiar;
    uint16_t         stub[6];
    uint8_t          idle;
    uint8_t          installed;
    uint8_t          slot;
    uint8_t          hw_present;
    uint8_t          hw_enabled;
    uint32_t         hw_mul_cnt;
    uint32_t         hw_div_cnt;
    uint32_t         hw_sqrt_cnt;
    uint32_t         hw_base_32;
    uint32_t         hw_base_24;
} fpu_ctx_t;

void    fpu_init_ctx(fpu_ctx_t *ctx);
void    fpu_install(fpu_ctx_t *ctx, void *tramp_fn);
void    fpu_ensure_vector(fpu_ctx_t *ctx);
void    fpu_uninstall(fpu_ctx_t *ctx);
int32_t fpu_emulate(fpu_ctx_t *ctx);

#endif /* FPU_EMU_H */
