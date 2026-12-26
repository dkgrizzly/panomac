/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Safe Classic Mac OS ShowINIT icon drawer (private A5 QuickDraw world) */

#ifndef PANOMAC_MAC_SHOWINIT_H
#define PANOMAC_MAC_SHOWINIT_H

#include <stdint.h>

typedef struct __attribute__((packed)) {
    uint32_t baseAddr;
    int16_t  rowBytes;
    int16_t  top, left, bottom, right;
} mac_showinit_bm_t;

typedef struct __attribute__((packed)) {
    int16_t top, left, bottom, right;
} mac_showinit_rect_t;

typedef struct __attribute__((packed)) {
    uint32_t new_a5;        /* +0:  &qd_space[212] (212 B below for QDGlobals + 4 B at +0) */
    uint32_t port;          /* +4:  port_buf[108] */
    uint32_t src_bm;        /* +8:  &src_bm */
    uint32_t mask_bm;       /* +12: &mask_bm */
    uint32_t src_r;         /* +16: &src_r ({0, 0, 32, 32}) */
    uint32_t dst_r;         /* +20: &dst_r (filled inside asm) */
    int16_t  icon_id;       /* +24: 128 (PanoFast) or -4064 (PanoMath) */
    uint8_t  has_cqd;       /* +26: Color QuickDraw present */
    uint8_t  has_icon_util; /* +27: _PlotIconID ($ABC9 / D0=$0500) available */
} mac_showinit_ctx_t;

static inline void **mac_si_get_1resource(uint32_t rtype, int16_t rid)
{
    void **res;
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.w %2, -(%%sp)\n\t"
        ".short 0xA81F\n\t" /* _Get1Resource */
        "move.l (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(rtype), "r"(rid)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return res;
}

static inline void mac_si_release_resource(void **h)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA9A3\n\t" /* _ReleaseResource */
        :
        : "r"(h)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static inline int32_t mac_si_get_handle_size(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register int32_t  d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA025\n\t" /* _GetHandleSize */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return d0;
}

static inline void mac_si_hlock(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA029\n\t" /* _HLock */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_si_hunlock(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA02A\n\t" /* _HUnlock */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline uint32_t mac_si_get_tool_trap(uint16_t trap_num)
{
    register uint32_t d0 __asm__("d0") = trap_num;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA746\n\t" /* _GetToolTrapAddress */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return a0;
}

/* Draw a ShowINIT startup icon into a fresh private QuickDraw port so we never
 * touch WMgrPort's potentially dangling visRgn/clipRgn handles at INIT time.
 */
static void mac_show_init_icon(int16_t icon_id)
{
    void **icn_h = mac_si_get_1resource(0x49434E23u /* 'ICN#' */, icon_id);
    if (!icn_h)
        return;
    if (mac_si_get_handle_size(icn_h) < 256) {
        mac_si_release_resource(icn_h);
        return;
    }

    mac_si_hlock(icn_h);

    uint32_t qd_space[55]; /* 220 B, 4-byte aligned */
    uint32_t port_buf[27]; /* 108 B, 4-byte aligned */
    for (uint32_t i = 0u; i < 55u; i++)
        qd_space[i] = 0u;
    for (uint32_t i = 0u; i < 27u; i++)
        port_buf[i] = 0u;

    uintptr_t raw_addr = (uintptr_t)(*icn_h);
    if ((*(volatile uint8_t *)0x0CB2u) == 0u)
        raw_addr &= 0x00FFFFFFu;

    mac_showinit_bm_t   src_bm  = { (uint32_t)raw_addr, 4, 0, 0, 32, 32 };
    mac_showinit_bm_t   mask_bm = { (uint32_t)(raw_addr + 128u), 4, 0, 0, 32, 32 };
    mac_showinit_rect_t src_r   = { 0, 0, 32, 32 };
    mac_showinit_rect_t dst_r   = { 0, 0, 0, 0 };

    uint8_t has_cqd = (((*(volatile uint16_t *)0x028Eu) & 0xC000u) == 0u) ? 1u : 0u;
    uint8_t has_icon_util = 0u;
    if (has_cqd) {
        uint32_t t_icon = mac_si_get_tool_trap(0xABC9u);
        uint32_t t_unim = mac_si_get_tool_trap(0xA89Fu);
        if (t_icon != t_unim)
            has_icon_util = 1u;
    }

    mac_showinit_ctx_t ctx;
    ctx.new_a5        = (uint32_t)(uintptr_t)&qd_space[53]; /* byte offset 212 */
    ctx.port          = (uint32_t)(uintptr_t)port_buf;
    ctx.src_bm        = (uint32_t)(uintptr_t)&src_bm;
    ctx.mask_bm       = (uint32_t)(uintptr_t)&mask_bm;
    ctx.src_r         = (uint32_t)(uintptr_t)&src_r;
    ctx.dst_r         = (uint32_t)(uintptr_t)&dst_r;
    ctx.icon_id       = icon_id;
    ctx.has_cqd       = has_cqd;
    ctx.has_icon_util = has_icon_util;

    register void *ctx_reg __asm__("a2") = &ctx;
    __asm__ volatile (
        "move.l  %%a5, -(%%sp)\n\t"
        "move.l  0x0904.w, -(%%sp)\n\t"   /* save CurrentA5 */
        "movea.l 0(%%a2), %%a5\n\t"       /* %a5 = ctx->new_a5 */
        "move.l  %%a5, 0x0904.w\n\t"      /* CurrentA5 = ctx->new_a5 */

        "lea     -4(%%a5), %%a0\n\t"
        "move.l  %%a0, -(%%sp)\n\t"
        ".short  0xA86E\n\t"              /* _InitGraf(&qd.thePort) */

        "move.l  4(%%a2), -(%%sp)\n\t"    /* ctx->port */
        "tst.b   26(%%a2)\n\t"            /* ctx->has_cqd */
        "beq.s   1f\n\t"
        ".short  0xAA00\n\t"              /* _OpenCPort */
        "bra.s   2f\n\t"
        "1:\n\t"
        ".short  0xA86F\n\t"              /* _OpenPort */
        "2:\n\t"

        "movea.l 4(%%a2), %%a0\n\t"       /* port */
        "move.w  20(%%a0), %%d3\n\t"      /* scr_b = portRect.bottom */
        "move.w  22(%%a0), %%d4\n\t"      /* scr_r = portRect.right */
        "cmpi.w  #64, %%d3\n\t"
        "blt.w   6f\n\t"
        "cmpi.w  #64, %%d4\n\t"
        "blt.w   6f\n\t"

        /* Validate ShowINIT horizontal position (0x092C) & checksum (0x092E) */
        "move.w  0x092C.w, %%d5\n\t"      /* x */
        "move.w  %%d5, %%d0\n\t"
        "rol.w   #1, %%d0\n\t"
        "eori.w  #0x1021, %%d0\n\t"
        "cmp.w   0x092E.w, %%d0\n\t"
        "bne.s   3f\n\t"
        "cmpi.w  #8, %%d5\n\t"
        "blt.s   3f\n\t"
        "move.w  %%d4, %%d1\n\t"
        "subi.w  #40, %%d1\n\t"
        "cmp.w   %%d1, %%d5\n\t"
        "ble.s   4f\n\t"
        "3:\n\t"
        "moveq   #8, %%d5\n\t"
        "4:\n\t"

        /* Fill dst_r = { scr_b - 40, x, scr_b - 8, x + 32 } */
        "movea.l 20(%%a2), %%a1\n\t"
        "move.w  %%d3, %%d0\n\t"
        "subi.w  #40, %%d0\n\t"
        "move.w  %%d0, 0(%%a1)\n\t"       /* top */
        "move.w  %%d5, 2(%%a1)\n\t"       /* left */
        "move.w  %%d3, %%d0\n\t"
        "subq.w  #8, %%d0\n\t"
        "move.w  %%d0, 4(%%a1)\n\t"       /* bottom */
        "move.w  %%d5, %%d0\n\t"
        "addi.w  #32, %%d0\n\t"
        "move.w  %%d0, 6(%%a1)\n\t"       /* right */

        /* Try Icon Utilities _PlotIconID (color icl8/icl4/ICN#) first */
        "tst.b   27(%%a2)\n\t"            /* ctx->has_icon_util */
        "beq.s   5f\n\t"
        "clr.w   -(%%sp)\n\t"             /* OSErr result */
        "move.l  20(%%a2), -(%%sp)\n\t"   /* &dst_r */
        "clr.w   -(%%sp)\n\t"             /* atNone */
        "clr.w   -(%%sp)\n\t"             /* ttNone */
        "move.w  24(%%a2), -(%%sp)\n\t"   /* icon_id */
        "move.w  #0x0500, %%d0\n\t"       /* _PlotIconID selector */
        ".short  0xABC9\n\t"              /* _IconDispatch */
        "tst.w   (%%sp)+\n\t"
        "beq.s   55f\n\t"
        "5:\n\t"

        /* 1-bit _CopyMask fallback */
        "move.l  #33, -(%%sp)\n\t"
        ".short  0xA862\n\t"              /* _ForeColor(blackColor) */
        "move.l  #30, -(%%sp)\n\t"
        ".short  0xA863\n\t"              /* _BackColor(whiteColor) */
        "move.l  8(%%a2), -(%%sp)\n\t"    /* &src_bm */
        "move.l  12(%%a2), -(%%sp)\n\t"   /* &mask_bm */
        "movea.l 4(%%a2), %%a0\n\t"       /* port */
        "pea     2(%%a0)\n\t"             /* &port->portBits */
        "move.l  16(%%a2), -(%%sp)\n\t"   /* &src_r */
        "move.l  16(%%a2), -(%%sp)\n\t"   /* &src_r */
        "move.l  20(%%a2), -(%%sp)\n\t"   /* &dst_r */
        ".short  0xA817\n\t"              /* _CopyMask */

        "55:\n\t"
        /* Advance ShowINIT x by 40 px (wrap to 8 if past right edge) */
        "addi.w  #40, %%d5\n\t"
        "move.w  %%d4, %%d1\n\t"
        "subi.w  #40, %%d1\n\t"
        "cmp.w   %%d1, %%d5\n\t"
        "ble.s   56f\n\t"
        "moveq   #8, %%d5\n\t"
        "56:\n\t"
        "move.w  %%d5, 0x092C.w\n\t"
        "rol.w   #1, %%d5\n\t"
        "eori.w  #0x1021, %%d5\n\t"
        "move.w  %%d5, 0x092E.w\n\t"

        "6:\n\t"
        "move.l  4(%%a2), -(%%sp)\n\t"    /* ctx->port */
        "tst.b   26(%%a2)\n\t"
        "beq.s   7f\n\t"
        ".short  0xAA01\n\t"              /* _CloseCPort */
        "bra.s   8f\n\t"
        "7:\n\t"
        ".short  0xA87D\n\t"              /* _ClosePort */
        "8:\n\t"
        "move.l  (%%sp)+, 0x0904.w\n\t"   /* restore CurrentA5 */
        "movea.l (%%sp)+, %%a5\n\t"       /* restore %a5 */
        : "+a"(ctx_reg)
        :
        : "d0", "d1", "d2", "d3", "d4", "d5", "a0", "a1", "cc", "memory"
    );

    mac_si_hunlock(icn_h);
    mac_si_release_resource(icn_h);
}

#endif /* PANOMAC_MAC_SHOWINIT_H */
