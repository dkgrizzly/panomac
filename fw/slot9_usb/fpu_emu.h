/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Software 68881/68882 F-Line Coprocessor Emulator State & API for .PanoUSB9 */

#ifndef FPU_EMU_H
#define FPU_EMU_H

#include <stdint.h>

#define FPU_CLS_ZERO 0u
#define FPU_CLS_NORM 1u
#define FPU_CLS_INF  2u
#define FPU_CLS_NAN  3u

typedef struct {
    uint64_t mant;
    int32_t  exp;
    uint8_t  sign;
    uint8_t  cls;
} fpu_ext_t;

/* Exact layout shared with slot9_drvr.S fpu_fline_trampoline (76 bytes) */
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
} usb9_fpu_ctx_t;

void    usb9_fpu_init_ctx(usb9_fpu_ctx_t *ctx);
void    usb9_fpu_install(usb9_fpu_ctx_t *ctx, void *tramp_fn);
void    usb9_fpu_ensure_vector(usb9_fpu_ctx_t *ctx);
void    usb9_fpu_uninstall(usb9_fpu_ctx_t *ctx);
int32_t usb9_fpu_emulate(usb9_fpu_ctx_t *ctx);

#endif /* FPU_EMU_H */
