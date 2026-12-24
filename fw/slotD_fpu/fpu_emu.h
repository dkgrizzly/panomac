/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 68881/68882 F-Line Coprocessor Emulator State & API for Slot $D (.PanoFPU) */

#ifndef FPU_EMU_H
#define FPU_EMU_H

#include <stdint.h>
#include "../common/fp_math.h"

#define FPU_CLS_ZERO FP_CLS_ZERO
#define FPU_CLS_NORM FP_CLS_NORM
#define FPU_CLS_INF  FP_CLS_INF
#define FPU_CLS_NAN  FP_CLS_NAN

#define FPU_HW_ID_MAGIC FP_HW_ID_MAGIC

#define FPU_HW_ID     FP_HW_ID
#define FPU_HW_STATUS FP_HW_STATUS
#define FPU_HW_CMD    FP_HW_CMD
#define FPU_HW_A_HI   FP_HW_A_HI
#define FPU_HW_A_LO   FP_HW_A_LO
#define FPU_HW_B_HI   FP_HW_B_HI
#define FPU_HW_B_LO   FP_HW_B_LO
#define FPU_HW_RES3   FP_HW_RES3
#define FPU_HW_RES2   FP_HW_RES2
#define FPU_HW_RES1   FP_HW_RES1
#define FPU_HW_RES0   FP_HW_RES0
#define FPU_HW_CLZ    FP_HW_CLZ

#define FPU_CMD_MUL64  FP_CMD_MUL64
#define FPU_CMD_DIV64  FP_CMD_DIV64
#define FPU_CMD_SQRT64 FP_CMD_SQRT64

#define FPU_STAT_BUSY      FP_STAT_BUSY
#define FPU_STAT_GUARD     FP_STAT_GUARD
#define FPU_STAT_STICKY    FP_STAT_STICKY
#define FPU_STAT_DIV_SHIFT FP_STAT_DIV_SHIFT
#define FPU_STAT_RES_LO_NZ FP_STAT_RES_LO_NZ
#define FPU_STAT_RESET     FP_STAT_RESET

typedef fp_ext_t fpu_ext_t;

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
void    fpu_fast_reg_alu(fpu_ctx_t *ctx, uint32_t cmd);

#endif /* FPU_EMU_H */