/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared State & Register Definitions for Slot $C .PanoQD Driver */

#ifndef QD_STATE_H
#define QD_STATE_H

#include <stdint.h>

#define PMQD_MAGIC              0x504D5144u /* 'PMQD' */
#define PANOMAC_CS_QD_GET       0x5010u
#define PANOMAC_CS_QD_SET       0x5011u
#define PANOMAC_CS_QD_HWCUR_GET 0x5012u
#define PANOMAC_CS_QD_HWCUR_SET 0x5013u
#define PANOMAC_CS_QD_YUV2RGB   0x5014u

/* Blitter & Video/Cursor MMIO Offsets (relative to slot base) */
#define BLT_ID             0x00u
#define BLT_STATUS         0x04u
#define BLT_CMD            0x08u
#define BLT_DST_ADDR       0x0Cu
#define BLT_SRC_ADDR       0x10u
#define BLT_STRIDE         0x14u
#define BLT_SIZE           0x18u
#define BLT_SRC_INFO       0x1Cu
#define BLT_FIRST_MASK     0x20u
#define BLT_LAST_MASK      0x24u
#define BLT_FG_COLOR       0x28u
#define BLT_BG_COLOR       0x2Cu
#define BLT_PAT_LO         0x30u
#define BLT_PAT_HI         0x34u
#define BLT_OP_COLOR       0x38u
#define BLT_SCALE_DX       0x3Cu
#define BLT_SCALE_DY       0x40u
#define BLT_SCALE_X0       0x44u
#define BLT_SCALE_Y0       0x48u

#define VID_CTRL           0x100u
#define CUR_CTRL           0x110u
#define CUR_POS            0x114u
#define CUR_DATA0          0x120u
#define CUR_MASK0          0x140u

#define BLT_OP_FILL        0u
#define BLT_OP_BLIT        1u
#define BLT_OP_EXPAND      2u
#define BLT_OP_SCALE       3u
#define BLT_OP_YUV2RGB     4u

#define BLT_CMD_OP(op)     ((((uint32_t)(op) & 4u) << 13) | ((uint32_t)(op) & 3u))
#define BLT_CMD_DEPTH(d)   ((((uint32_t)(d) & 4u) << 14) | (((uint32_t)(d) & 3u) << 6))

#define BLT_ROP_COPY       0u
#define BLT_ROP_OR         1u
#define BLT_ROP_XOR        2u
#define BLT_ROP_BIC        3u

#define BLT_ARITH_NONE     0u
#define BLT_ARITH_ADDPIN   1u
#define BLT_ARITH_SUBPIN   2u
#define BLT_ARITH_BLEND    3u

#define QD_TRAP_ERASE_RECT     0u
#define QD_TRAP_PAINT_RECT     1u
#define QD_TRAP_INVERT_RECT    2u
#define QD_TRAP_FILL_RECT      3u
#define QD_TRAP_SCROLL_RECT    4u
#define QD_TRAP_COPY_BITS      5u
#define QD_TRAP_INIT_CURSOR    6u
#define QD_TRAP_SET_CURSOR     7u
#define QD_TRAP_HIDE_CURSOR    8u
#define QD_TRAP_SHOW_CURSOR    9u
#define QD_TRAP_SHIELD_CURSOR  10u
#define QD_TRAP_OBSCURE_CURSOR 11u
#define QD_TRAP_FRAME_RECT     12u
#define QD_TRAP_LINE_TO        13u
#define QD_TRAP_LINE           14u
#define QD_TRAP_COUNT          15u

typedef struct {
    uint32_t magic;                     /* +0:   0x504D5144 'PMQD' */
    uint32_t mmio_base;                 /* +4:   Dynamic slot MMIO base */
    uint8_t  enabled;                   /* +8:   0=disabled, 1=enabled */
    uint8_t  in_blit;                   /* +9:   Re-entrancy guard (cursor shield) */
    uint8_t  slot;                      /* +10:  Dynamic NuBus slot ($9..$E) */
    uint8_t  traps_installed;           /* +11 */
    uint8_t  vbl_installed;             /* +12 */
    uint8_t  hwcur_enabled;             /* +13:  1=HW cursor desired (PRAM) */
    uint8_t  hwcur_active;              /* +14:  1=HW cursor & jCrsrTask live */
    uint8_t  hw_obscured;               /* +15:  1=ObscureCursor active */
    int16_t  hw_hide_cnt;               /* +16:  Balanced HideCursor nesting */
    int16_t  hw_shield_cnt;             /* +18:  Balanced ShieldCursor nesting */
    int16_t  last_mx;                   /* +20 */
    int16_t  last_my;                   /* +22 */
    uint32_t orig_jcrsrtask;            /* +24:  Saved jCrsrTask ($08EE) */
    uint32_t orig_trap[QD_TRAP_COUNT];  /* +28..87 */
    uint16_t stub_code[QD_TRAP_COUNT][6]; /* +88..267 */
    uint16_t jcrsr_stub[6];             /* +268..279 */
    uint8_t  vbl_task[18];              /* +280..297: Mac OS VBLTask (14B) + st (4B) */
    uint16_t pad298;                    /* +298..299 */
    uint32_t ops_fill;                  /* +300 */
    uint32_t ops_blit;                  /* +304 */
    uint32_t ops_expand;                /* +308 */
    uint32_t ops_fallback;              /* +312 */
    uint32_t ops_scale;                 /* +316 */
    uint32_t ops_arith;                 /* +320 */
    uint32_t ops_yuv;                   /* +324 */
    int32_t  c2i_fg_seed;               /* +328: 1-entry FG Color2Index cache */
    uint16_t c2i_fg_r;                  /* +332 */
    uint16_t c2i_fg_g;                  /* +334 */
    uint16_t c2i_fg_b;                  /* +336 */
    uint8_t  c2i_fg_idx;                /* +338 */
    uint8_t  c2i_fg_valid;              /* +339 */
    int32_t  c2i_bg_seed;               /* +340: 1-entry BG Color2Index cache */
    uint16_t c2i_bg_r;                  /* +344 */
    uint16_t c2i_bg_g;                  /* +346 */
    uint16_t c2i_bg_b;                  /* +348 */
    uint8_t  c2i_bg_idx;                /* +350 */
    uint8_t  c2i_bg_valid;              /* +351 */
} qd_state_t;

#endif
