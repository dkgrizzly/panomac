/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $C .PanoQD QuickDraw Hardware Blitter Driver */

#include "qd_state.h"
#include <stddef.h>

_Static_assert(offsetof(qd_state_t, enabled)        == 8u,  "enabled offset");
_Static_assert(offsetof(qd_state_t, in_blit)        == 9u,  "in_blit offset");
_Static_assert(offsetof(qd_state_t, hwcur_active)   == 14u, "hwcur_active offset");
_Static_assert(offsetof(qd_state_t, orig_jcrsrtask) == 24u, "orig_jcrsrtask offset");
_Static_assert(offsetof(qd_state_t, orig_trap)      == 28u, "orig_trap offset");

#define ERR_NO_ERR       0
#define ERR_CONTROL      (-17)
#define ERR_STATUS       (-18)
#define ERR_OPEN         (-23)

#define QD_MIN_PIXELS    64u

typedef struct __attribute__((packed)) {
    int16_t top;
    int16_t left;
    int16_t bottom;
    int16_t right;
} qd_rect_t;

typedef struct __attribute__((packed)) {
    uint32_t baseAddr;
    uint16_t rowBytes;
    qd_rect_t bounds;
} qd_bitmap_t;

typedef struct __attribute__((packed)) {
    int32_t  ctSeed;
    int16_t  ctFlags;
    int16_t  ctSize;
} qd_ctab_t;

typedef struct __attribute__((packed)) {
    uint32_t baseAddr;
    uint16_t rowBytes;
    qd_rect_t bounds;
    int16_t  pmVersion;
    int16_t  packType;
    int32_t  packSize;
    uint32_t hRes;
    uint32_t vRes;
    int16_t  pixelType;
    int16_t  pixelSize;
    int16_t  cmpCount;
    int16_t  cmpSize;
    int32_t  planeBytes;
    qd_ctab_t **pmTable;
} qd_pixmap_t;

typedef struct __attribute__((packed)) {
    int16_t   patType;
    void    **patMap;
    void    **patData;
    void    **patXData;
    int16_t   patXValid;
    void    **patXMap;
    uint8_t   pat1Data[8];
} qd_pixpat_t;

typedef struct __attribute__((packed)) {
    int16_t   rgnSize;
    qd_rect_t rgnBBox;
} qd_rgn_t;

typedef struct __attribute__((packed)) {
    uint16_t red;
    uint16_t green;
    uint16_t blue;
} qd_rgb_t;

static inline uint8_t qd_mmu32(void)
{
    return (*(volatile uint8_t *)0x0CB2u) != 0u;
}

static inline uint32_t qd_slot_base(uint8_t slot)
{
    return qd_mmu32() ? (0xF0000000u | ((uint32_t)slot << 24))
                      : ((uint32_t)slot << 20);
}

static inline uint32_t qd_sys_base(void)
{
    return qd_mmu32() ? 0x50FF0000u : 0x00FF0000u;
}

static inline void *qd_clean_ptr(void *p)
{
    uintptr_t a = (uintptr_t)p;
    if (!qd_mmu32())
        a &= 0x00FFFFFFu;
    return (void *)a;
}

static inline uint32_t qd_clean_addr(uint32_t a)
{
    if (!qd_mmu32())
        a &= 0x00FFFFFFu;
    return a;
}

static inline uint32_t qd_norm_vram_addr(uint32_t a)
{
    uint32_t hi = a >> 24;
    if ((hi >= 0xF9u && hi <= 0xFEu) || (a >> 20) == 0xFBBu || (a >> 28) == 4u)
        return a;
    return qd_clean_addr(a);
}

static inline uint32_t blt_rd32(uint32_t base, uint32_t off)
{
    return *(volatile uint32_t *)(uintptr_t)(base + off);
}

static inline void blt_wr32(uint32_t base, uint32_t off, uint32_t v)
{
    *(volatile uint32_t *)(uintptr_t)(base + off) = v;
}

static inline uint8_t qd_pram_read(uint8_t addr)
{
    uint32_t sys = qd_sys_base();
    *(volatile uint32_t *)(uintptr_t)(sys + 0x10u) = (uint32_t)addr;
    return (uint8_t)*(volatile uint32_t *)(uintptr_t)(sys + 0x14u);
}

static inline void qd_pram_write(uint8_t addr, uint8_t val)
{
    uint32_t sys = qd_sys_base();
    *(volatile uint32_t *)(uintptr_t)(sys + 0x10u) = (uint32_t)addr;
    *(volatile uint32_t *)(uintptr_t)(sys + 0x14u) = (uint32_t)val;
}

static inline void **mac_new_ptr_sys_clear(uint32_t bytes)
{
    register uint32_t d0 __asm__("d0") = bytes;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA71E\n\t" /* _NewPtrSysClear */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return ((int16_t)d0 == 0) ? (void **)a0 : 0;
}

static inline int16_t mac_vinstall(void *vbl_task)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)vbl_task;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA033\n\t" /* _VInstall */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return (int16_t)d0;
}

static inline void mac_vremove(void *vbl_task)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)vbl_task;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA034\n\t" /* _VRemove */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline uint32_t mac_get_tool_trap(uint16_t trap_num)
{
    register uint32_t d0 __asm__("d0") = (uint32_t)trap_num;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA746\n\t" /* _GetToolTrapAddress */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return a0;
}

static inline void mac_set_tool_trap(uint32_t addr, uint16_t trap_num)
{
    register uint32_t d0 __asm__("d0") = (uint32_t)trap_num;
    register uint32_t a0 __asm__("a0") = addr;
    __asm__ volatile (
        ".short 0xA647\n\t" /* _SetToolTrapAddress */
        : "+a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_get_port(void **port_out)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA874\n\t" /* _GetPort */
        :
        : "r"(port_out)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static inline int32_t mac_color2index(const qd_rgb_t *rgb)
{
    int32_t res;
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        ".short 0xAA33\n\t" /* _Color2Index */
        "move.l (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(rgb)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return res;
}

static inline void mac_rect_rgn(void **rgn, const qd_rect_t *r)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        ".short 0xA8DF\n\t" /* _RectRgn */
        :
        : "r"(rgn), "r"(r)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static inline void mac_shield_cursor(const qd_rect_t *r, uint32_t offset_pt)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        ".short 0xA855\n\t" /* _ShieldCursor */
        :
        : "r"(r), "r"(offset_pt)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static inline void mac_show_cursor(void)
{
    __asm__ volatile (
        ".short 0xA853\n\t" /* _ShowCursor */
        :
        :
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static inline void mac_call_void_trap(uint32_t addr)
{
    register uint32_t a0 __asm__("a0") = addr;
    __asm__ volatile (
        "jsr (%0)\n\t"
        : "+a"(a0)
        :
        : "d0", "d1", "d2", "a1", "cc", "memory"
    );
}

static uint16_t rgb_to_rgb555(const qd_rgb_t *rgb)
{
    uint16_t r = (uint16_t)(rgb->red >> 11) & 0x1Fu;
    uint16_t g = (uint16_t)(rgb->green >> 11) & 0x1Fu;
    uint16_t b = (uint16_t)(rgb->blue >> 11) & 0x1Fu;
    return (uint16_t)((r << 10) | (g << 5) | b);
}

static uint32_t expand_pixel(uint32_t pix, uint8_t depth_log2)
{
    switch (depth_log2) {
    case 0u: return (pix & 1u) ? 0xFFFFFFFFu : 0x00000000u;
    case 1u: return (pix & 3u) * 0x55555555u;
    case 2u: return (pix & 0xFu) * 0x11111111u;
    case 3u: return (pix & 0xFFu) * 0x01010101u;
    default: {
        uint32_t p = pix & 0x7FFFu;
        return (p << 16) | p;
    }
    }
}

static int depth_to_log2(int16_t pixel_size, uint8_t *out)
{
    switch (pixel_size) {
    case 1:  *out = 0u; return 1;
    case 2:  *out = 1u; return 1;
    case 4:  *out = 2u; return 1;
    case 8:  *out = 3u; return 1;
    case 16: *out = 4u; return 1;
    default: return 0;
    }
}

static int qd_translate_span(uint32_t log_addr, uint32_t span_bytes,
                             uint32_t blt_status, uint8_t slot, uint8_t is_write,
                             uint32_t *phys_out)
{
    uint32_t vram_32k   = (blt_status >> 12) & 0x1Fu;
    uint8_t  mmu_active = (uint8_t)((blt_status >> 17) & 1u);
    uint8_t  mmu_32bit  = (uint8_t)((blt_status >> 18) & 1u);
    uint32_t vram_bytes = vram_32k << 15;
    uint32_t a          = mmu_32bit ? log_addr : (log_addr & 0x00FFFFFFu);

    if (span_bytes == 0u)
        return 0;

    /* 32-bit Slot $C VRAM ($Fs00_8000..$Fs10_7FFF), even when MMU32Bit=0 (baseAddr32) */
    if ((log_addr >> 24) == (0xF0u | (uint32_t)slot)) {
        uint32_t lo24 = log_addr & 0x00FFFFFFu;
        if (lo24 >= 0x00008000u && (lo24 + span_bytes) <= 0x00108000u) {
            *phys_out = 0x01F00000u + (lo24 - 0x00008000u);
            return 1;
        }
        return 0;
    }
    /* Never alias any other 32-bit NuBus slot address ($F9..$FE) down to low RAM */
    if ((log_addr >> 24) >= 0xF9u && (log_addr >> 24) <= 0xFEu)
        return 0;

    if (!mmu_32bit && (a >> 20) == (uint32_t)slot) {
        uint32_t lo20 = a & 0x000FFFFFu;
        if (lo20 >= 0x00008000u && (lo20 + span_bytes) <= 0x000F8000u) {
            *phys_out = 0x01F00000u + (lo20 - 0x00008000u);
            return 1;
        }
        return 0;
    }

    /* RBV VRAM window: $FBB0_0000..$FBBF_FFFF (32b) or $00B0_0000..$00BF_FFFF (24b) */
    if (vram_32k != 0u &&
        ((log_addr >> 20) == 0xFBBu || (!mmu_32bit && (a >> 20) == 0x00Bu))) {
        uint32_t lo20 = log_addr & 0x000FFFFFu;
        if (lo20 < 0x08000u && (lo20 + span_bytes) <= 0x08000u) {
            *phys_out = lo20;
            return 1;
        }
        if (lo20 >= 0x08000u && (lo20 + span_bytes) <= (0x08000u + vram_bytes)) {
            *phys_out = lo20 - 0x08000u;
            return 1;
        }
        return 0;
    }

    /* Mac IIci ROM (read-only) */
    if (!is_write &&
        ((log_addr >> 28) == 4u || (!mmu_32bit && (a >> 20) == 8u))) {
        uint32_t roff = log_addr & 0x0007FFFFu;
        if ((roff + span_bytes) <= 0x00080000u) {
            *phys_out = 0x01800000u + roff;
            return 1;
        }
        return 0;
    }

    /* Logical RAM */
    if (mmu_32bit ? (a >= 0x02000000u) : (a >= 0x00800000u))
        return 0;

    if (!mmu_active) {
        if ((a + span_bytes) <= 0x00800000u) {
            *phys_out = a;
            return 1;
        }
        return 0;
    }

    if (vram_32k == 0u) {
        if ((a + span_bytes) <= 0x01800000u) {
            *phys_out = a;
            return 1;
        }
        return 0;
    }

    {
        uint32_t b_main_end = 0x00800000u - vram_bytes;
        uint32_t a_end      = 0x01800000u - (vram_bytes << 1);
        uint32_t ram_top    = 0x01800000u - vram_bytes;

        if (a < b_main_end) {
            if ((a + span_bytes) <= b_main_end) {
                *phys_out = 0x01000000u + a;
                return 1;
            }
        } else if (a < a_end) {
            if ((a + span_bytes) <= a_end) {
                *phys_out = (a - b_main_end) + vram_bytes;
                return 1;
            }
        } else if (a < ram_top) {
            if ((a + span_bytes) <= ram_top) {
                *phys_out = a + vram_bytes;
                return 1;
            }
        }
    }
    return 0;
}

static int qd_pixmap_ok(const qd_pixmap_t *pm, uint8_t *depth_log2_out, int32_t *ct_seed_out)
{
    if (!pm)
        return 0;
    if (pm->pixelType == 16) {
        if (pm->pixelSize != 16 || pm->cmpCount != 3 || pm->cmpSize != 5)
            return 0;
        *depth_log2_out = 4u;
        *ct_seed_out    = 0;
        return 1;
    }
    if (pm->pixelType != 0 || pm->cmpCount != 1)
        return 0;
    if (!depth_to_log2(pm->pixelSize, depth_log2_out))
        return 0;
    if (pm->pixelSize > 1) {
        qd_ctab_t **ct_h = (qd_ctab_t **)qd_clean_ptr((void *)pm->pmTable);
        qd_ctab_t *ct = ct_h ? (qd_ctab_t *)qd_clean_ptr(*ct_h) : 0;
        *ct_seed_out = ct ? ct->ctSeed : -1;
    } else {
        *ct_seed_out = 0;
    }
    return 1;
}

/* Extract PixMap or BitMap metadata cleanly (handling PixMapHandle if portBits/portPixMap) */
static int qd_decode_bits(const qd_bitmap_t *bm_or_portbits, uint32_t *base_out,
                          uint16_t *stride_out, qd_rect_t *bounds_out,
                          uint8_t *depth_log2_out, int32_t *ct_seed_out)
{
    uint16_t rb = bm_or_portbits->rowBytes;

    if ((rb & 0xC000u) == 0xC000u) {
        /* CGrafPort portBits: baseAddr field is a PixMapHandle (PixMap **) */
        void **pm_h = (void **)qd_clean_ptr((void *)(uintptr_t)bm_or_portbits->baseAddr);
        if (!pm_h)
            return 0;
        const qd_pixmap_t *pm = (const qd_pixmap_t *)qd_clean_ptr(*pm_h);
        if (!qd_pixmap_ok(pm, depth_log2_out, ct_seed_out))
            return 0;
        *base_out   = qd_norm_vram_addr(pm->baseAddr);
        *stride_out = pm->rowBytes & 0x3FFFu;
        *bounds_out = pm->bounds;
        return ((*stride_out & 3u) == 0u && *stride_out != 0u);
    }

    if ((rb & 0x8000u) != 0u) {
        /* Direct PixMap */
        const qd_pixmap_t *pm = (const qd_pixmap_t *)bm_or_portbits;
        if (!qd_pixmap_ok(pm, depth_log2_out, ct_seed_out))
            return 0;
        *base_out   = qd_norm_vram_addr(pm->baseAddr);
        *stride_out = pm->rowBytes & 0x3FFFu;
        *bounds_out = pm->bounds;
        return ((*stride_out & 3u) == 0u && *stride_out != 0u);
    }

    /* Classic 1bpp BitMap */
    *base_out       = qd_norm_vram_addr(bm_or_portbits->baseAddr);
    *stride_out     = rb & 0x3FFFu;
    *bounds_out     = bm_or_portbits->bounds;
    *depth_log2_out = 0u;
    *ct_seed_out    = 0;
    return ((*stride_out & 3u) == 0u && *stride_out != 0u);
}

static int qd_port_ok(const uint8_t *port, uint8_t *is_cport, qd_rect_t *clip_rect)
{
    if (!port)
        return 0;
    /* picSave (+92), rgnSave (+96), polySave (+100), grafProcs (+104) must all be NULL */
    if (*(const uint32_t *)(port + 92u) != 0u ||
        *(const uint32_t *)(port + 96u) != 0u ||
        *(const uint32_t *)(port + 100u) != 0u ||
        *(const uint32_t *)(port + 104u) != 0u)
        return 0;

    void **vis_h  = *(void ***)(port + 24u);
    void **clip_h = *(void ***)(port + 28u);
    vis_h  = (void **)qd_clean_ptr(vis_h);
    clip_h = (void **)qd_clean_ptr(clip_h);
    if (!vis_h || !clip_h)
        return 0;

    const qd_rgn_t *vis  = (const qd_rgn_t *)qd_clean_ptr(*vis_h);
    const qd_rgn_t *clip = (const qd_rgn_t *)qd_clean_ptr(*clip_h);
    if (!vis || !clip || vis->rgnSize != 10 || clip->rgnSize != 10)
        return 0;

    const qd_rect_t *pr = (const qd_rect_t *)(port + 16u);
    const qd_rect_t *vr = &vis->rgnBBox;
    const qd_rect_t *cr = &clip->rgnBBox;

    int16_t top    = pr->top;
    int16_t left   = pr->left;
    int16_t bottom = pr->bottom;
    int16_t right  = pr->right;

    if (vr->top > top) top = vr->top;
    if (vr->left > left) left = vr->left;
    if (vr->bottom < bottom) bottom = vr->bottom;
    if (vr->right < right) right = vr->right;

    if (cr->top > top) top = cr->top;
    if (cr->left > left) left = cr->left;
    if (cr->bottom < bottom) bottom = cr->bottom;
    if (cr->right < right) right = cr->right;

    clip_rect->top    = top;
    clip_rect->left   = left;
    clip_rect->bottom = bottom;
    clip_rect->right  = right;

    *is_cport = ((*(const uint16_t *)(port + 6u) & 0xC000u) == 0xC000u) ? 1u : 0u;
    return 1;
}

static int qd_is_screen_dev(uint32_t base, uint8_t depth_log2, int32_t ct_seed)
{
    uint32_t scrn = qd_norm_vram_addr(*(volatile uint32_t *)0x0824u); /* ScrnBase */
    if (base != scrn)
        return 0;
    if (depth_log2 == 0u || depth_log2 == 4u)
        return 1;

    void **gd_h = *(void ***)0x0CC8u; /* TheGDevice */
    gd_h = (void **)qd_clean_ptr(gd_h);
    if (!gd_h)
        return 0;
    const uint8_t *gd = (const uint8_t *)qd_clean_ptr(*gd_h);
    if (!gd)
        return 0;
    void **gd_pm_h = *(void ***)(gd + 22u);
    gd_pm_h = (void **)qd_clean_ptr(gd_pm_h);
    if (!gd_pm_h)
        return 0;
    const qd_pixmap_t *gd_pm = (const qd_pixmap_t *)qd_clean_ptr(*gd_pm_h);
    if (!gd_pm)
        return 0;
    qd_ctab_t **ct_h = (qd_ctab_t **)qd_clean_ptr((void *)gd_pm->pmTable);
    qd_ctab_t *ct = ct_h ? (qd_ctab_t *)qd_clean_ptr(*ct_h) : 0;
    return ct && (ct->ctSeed == ct_seed);
}

static uint8_t qd_c2i_cached(qd_state_t *st, const qd_rgb_t *rgb, int32_t ct_seed, uint8_t is_fg)
{
    uint16_t r = rgb->red;
    uint16_t g = rgb->green;
    uint16_t b = rgb->blue;
    int32_t  *c_seed = is_fg ? &st->c2i_fg_seed  : &st->c2i_bg_seed;
    uint16_t *c_r    = is_fg ? &st->c2i_fg_r     : &st->c2i_bg_r;
    uint16_t *c_g    = is_fg ? &st->c2i_fg_g     : &st->c2i_bg_g;
    uint16_t *c_b    = is_fg ? &st->c2i_fg_b     : &st->c2i_bg_b;
    uint8_t  *c_idx  = is_fg ? &st->c2i_fg_idx   : &st->c2i_bg_idx;
    uint8_t  *c_val  = is_fg ? &st->c2i_fg_valid : &st->c2i_bg_valid;

    if (*c_val && *c_seed == ct_seed && *c_r == r && *c_g == g && *c_b == b)
        return *c_idx;
    uint8_t idx = (uint8_t)mac_color2index(rgb);
    *c_seed = ct_seed;
    *c_r    = r;
    *c_g    = g;
    *c_b    = b;
    *c_idx  = idx;
    *c_val  = 1u;
    return idx;
}

static int qd_resolve_port_colors(qd_state_t *st, const uint8_t *port, uint8_t is_cport,
                                  uint8_t depth_log2, uint32_t dst_base, int32_t ct_seed,
                                  uint8_t need_fg, uint8_t need_bg,
                                  uint32_t *fg_out, uint32_t *bg_out)
{
    *fg_out = 0xFFFFFFFFu;
    *bg_out = 0u;
    if (is_cport) {
        if (depth_log2 == 4u) {
            if (need_fg)
                *fg_out = expand_pixel(rgb_to_rgb555((const qd_rgb_t *)(port + 36u)), 4u);
            if (need_bg)
                *bg_out = expand_pixel(rgb_to_rgb555((const qd_rgb_t *)(port + 42u)), 4u);
        } else if (depth_log2 > 0u) {
            if (!qd_is_screen_dev(dst_base, depth_log2, ct_seed))
                return 0;
            if (need_fg) {
                uint32_t fg = (uint32_t)qd_c2i_cached(st, (const qd_rgb_t *)(port + 36u), ct_seed, 1u);
                *fg_out = expand_pixel(fg, depth_log2);
            }
            if (need_bg) {
                uint32_t bg = (uint32_t)qd_c2i_cached(st, (const qd_rgb_t *)(port + 42u), ct_seed, 0u);
                *bg_out = expand_pixel(bg, depth_log2);
            }
        } else {
            if (need_fg) {
                const qd_rgb_t *fgc = (const qd_rgb_t *)(port + 36u);
                uint32_t fg = ((fgc->red | fgc->green | fgc->blue) < 0x8000u) ? 1u : 0u;
                *fg_out = expand_pixel(fg, 0u);
            }
            if (need_bg) {
                const qd_rgb_t *bgc = (const qd_rgb_t *)(port + 42u);
                uint32_t bg = ((bgc->red | bgc->green | bgc->blue) < 0x8000u) ? 1u : 0u;
                *bg_out = expand_pixel(bg, 0u);
            }
        }
        return 1;
    }

    int32_t fg32 = *(const int32_t *)(port + 80u);
    int32_t bg32 = *(const int32_t *)(port + 84u);
    if (fg32 != 33 || bg32 != 30) /* blackColor=33, whiteColor=30 */
        return 0;
    if (depth_log2 == 0u) {
        *fg_out = 0xFFFFFFFFu;
        *bg_out = 0x00000000u;
        return 1;
    }
    if (depth_log2 == 4u) {
        *fg_out = 0x00000000u;
        *bg_out = 0x7FFF7FFFu;
        return 1;
    }
    if (!qd_is_screen_dev(dst_base, depth_log2, ct_seed))
        return 0;
    static const qd_rgb_t rgb_black = { 0x0000u, 0x0000u, 0x0000u };
    static const qd_rgb_t rgb_white = { 0xFFFFu, 0xFFFFu, 0xFFFFu };
    if (need_fg)
        *fg_out = expand_pixel((uint32_t)qd_c2i_cached(st, &rgb_black, ct_seed, 1u), depth_log2);
    if (need_bg)
        *bg_out = expand_pixel((uint32_t)qd_c2i_cached(st, &rgb_white, ct_seed, 0u), depth_log2);
    return 1;
}

static void qd_wait_idle(uint32_t mmio)
{
    while (blt_rd32(mmio, BLT_STATUS) & 1u) {
    }
}

static int qd_bits_depth_safe(uint32_t base, uint8_t dlog2, uint32_t blt_stat, uint32_t mmio)
{
    uint32_t vctrl = blt_rd32(mmio, VID_CTRL);
    uint32_t act_depth = (vctrl & (1u << 8)) ? (vctrl & 7u) : ((blt_stat >> 19) & 3u);
    if (dlog2 == 0u && act_depth != 0u) {
        uint32_t scrn = qd_norm_vram_addr(*(volatile uint32_t *)0x0824u);
        if (base == scrn)
            return 0;
    }
    return 1;
}

static int qd_is_screen_phys(uint32_t phys, uint32_t blt_stat)
{
    uint32_t vram_bytes = ((blt_stat >> 12) & 0x1Fu) << 15;
    return (phys < vram_bytes) || (phys >= 0x01F00000u && phys < 0x02000000u);
}

static inline uint32_t qd_fill_min_pixels(const qd_state_t *st)
{
    return st->hwcur_active ? 16u : 32u;
}

static int qd_exec_rects_fill(qd_state_t *st, uint8_t *port,
                              const qd_rect_t *rects, uint32_t count,
                              const uint8_t *pat_bytes, uint8_t rop,
                              uint8_t invert_src, uint8_t trans_bg,
                              uint8_t use_invert_mask, uint32_t min_pixels)
{
    if (!rects || count == 0u || count > 4u)
        return 0;
    if (!port) {
        mac_get_port((void **)&port);
        port = (uint8_t *)qd_clean_ptr(port);
    }

    uint8_t is_cport = 0u;
    qd_rect_t clip;
    if (!qd_port_ok(port, &is_cport, &clip))
        return 0;

    uint32_t dst_base = 0u;
    uint16_t dst_stride = 0u;
    qd_rect_t dst_bounds;
    uint8_t depth_log2 = 0u;
    int32_t ct_seed = 0;
    if (!qd_decode_bits((const qd_bitmap_t *)(port + 2u), &dst_base, &dst_stride,
                        &dst_bounds, &depth_log2, &ct_seed))
        return 0;

    if (dst_bounds.top > clip.top) clip.top = dst_bounds.top;
    if (dst_bounds.left > clip.left) clip.left = dst_bounds.left;
    if (dst_bounds.bottom < clip.bottom) clip.bottom = dst_bounds.bottom;
    if (dst_bounds.right < clip.right) clip.right = dst_bounds.right;
    if (clip.bottom <= clip.top || clip.right <= clip.left)
        return 1;

    qd_rect_t cr[4];
    uint32_t n_draw = 0u;
    uint32_t total_pix = 0u;
    qd_rect_t u_dr = { 0, 0, 0, 0 };

    for (uint32_t i = 0u; i < count; i++) {
        qd_rect_t dr = rects[i];
        if (dr.top < clip.top) dr.top = clip.top;
        if (dr.left < clip.left) dr.left = clip.left;
        if (dr.bottom > clip.bottom) dr.bottom = clip.bottom;
        if (dr.right > clip.right) dr.right = clip.right;
        if (dr.bottom <= dr.top || dr.right <= dr.left)
            continue;

        uint32_t w = (uint32_t)(uint16_t)(dr.right - dr.left);
        uint32_t h = (uint32_t)(uint16_t)(dr.bottom - dr.top);
        if (h > 1024u)
            return 0;
        total_pix += w * h;
        if (n_draw == 0u) {
            u_dr = dr;
        } else {
            if (dr.top < u_dr.top) u_dr.top = dr.top;
            if (dr.left < u_dr.left) u_dr.left = dr.left;
            if (dr.bottom > u_dr.bottom) u_dr.bottom = dr.bottom;
            if (dr.right > u_dr.right) u_dr.right = dr.right;
        }
        cr[n_draw++] = dr;
    }

    if (n_draw == 0u)
        return 1;
    if (total_pix < min_pixels)
        return 0;

    uint32_t mmio = qd_slot_base(st->slot);
    uint32_t blt_stat = blt_rd32(mmio, BLT_STATUS);
    if ((blt_stat & 1u) || !qd_bits_depth_safe(dst_base, depth_log2, blt_stat, mmio))
        return 0;

    uint32_t fg = 0xFFFFFFFFu, bg = 0u;
    uint8_t pat_solid = 1u;
    uint32_t pat_lo = 0xFFFFFFFFu, pat_hi = 0xFFFFFFFFu;

    if (!use_invert_mask) {
        uint8_t need_fg = 1u, need_bg = 1u;
        uint8_t use_bg_for_fg = 0u;

        if (pat_bytes) {
            uint8_t b0 = pat_bytes[0];
            uint8_t same = 1u;
            for (uint32_t k = 1u; k < 8u; k++) {
                if (pat_bytes[k] != b0) {
                    same = 0u;
                    break;
                }
            }
            if (same && (b0 == 0xFFu || b0 == 0x00u)) {
                uint8_t eff_bit = (uint8_t)(((b0 == 0xFFu) ? 1u : 0u) ^ (invert_src ? 1u : 0u));
                if (eff_bit == 0u) {
                    if (trans_bg)
                        return 1;
                    need_fg = 0u;
                    use_bg_for_fg = 1u;
                } else if (trans_bg && rop == BLT_ROP_BIC) {
                    need_fg = 0u;
                    use_bg_for_fg = 1u;
                } else {
                    need_bg = 0u;
                }
                pat_solid  = 1u;
                invert_src = 0u;
                trans_bg   = 0u;
                rop        = BLT_ROP_COPY;
            } else {
                if (depth_log2 == 3u && (dst_stride & 7u) != 0u)
                    return 0;
                if (depth_log2 == 4u && (dst_stride & 15u) != 0u)
                    return 0;
                uint8_t rot = (uint8_t)((-((int32_t)dst_bounds.left)) & 7);
                uint8_t rp[8];
                for (uint32_t k = 0u; k < 8u; k++) {
                    uint8_t v = pat_bytes[k];
                    rp[k] = (rot == 0u) ? v : (uint8_t)((v >> rot) | (v << (8u - rot)));
                }
                pat_lo = ((uint32_t)rp[0] << 24) | ((uint32_t)rp[1] << 16) |
                         ((uint32_t)rp[2] << 8)  | (uint32_t)rp[3];
                pat_hi = ((uint32_t)rp[4] << 24) | ((uint32_t)rp[5] << 16) |
                         ((uint32_t)rp[6] << 8)  | (uint32_t)rp[7];
                pat_solid = 0u;
                if (trans_bg) {
                    if (rop == BLT_ROP_BIC) {
                        need_fg = 0u;
                        use_bg_for_fg = 1u;
                    } else {
                        need_bg = 0u;
                    }
                }
            }
        } else {
            need_bg = 0u;
        }

        if (!qd_resolve_port_colors(st, port, is_cport, depth_log2, dst_base, ct_seed,
                                    need_fg, need_bg, &fg, &bg))
            return 0;
        if (use_bg_for_fg)
            fg = bg;
        if (trans_bg && rop == BLT_ROP_BIC) {
            fg = bg;
            rop = BLT_ROP_COPY;
        }
    }

    uint32_t phys_word0[4];
    uint32_t first_mask[4];
    uint32_t last_mask[4];
    uint32_t dst_words[4];
    uint32_t rect_h[4];
    uint8_t  pat_y0[4];
    uint8_t  on_screen = 0u;

    for (uint32_t i = 0u; i < n_draw; i++) {
        uint32_t w = (uint32_t)(uint16_t)(cr[i].right - cr[i].left);
        uint32_t h = (uint32_t)(uint16_t)(cr[i].bottom - cr[i].top);
        uint32_t start_bit = (uint32_t)(uint16_t)(cr[i].left - dst_bounds.left) << depth_log2;
        uint32_t width_bits = w << depth_log2;
        uint32_t row_off = (uint32_t)(uint16_t)(cr[i].top - dst_bounds.top) * dst_stride;

        uint32_t phys_row0 = 0u;
        if (!qd_translate_span(dst_base + row_off, (h - 1u) * dst_stride + ((start_bit + width_bits + 7u) >> 3),
                               blt_stat, st->slot, 1u, &phys_row0))
            return 0;
        if (!pat_solid) {
            if (depth_log2 == 3u && (phys_row0 & 7u) != 0u)
                return 0;
            if (depth_log2 == 4u && (phys_row0 & 15u) != 0u)
                return 0;
        }

        start_bit += (phys_row0 & 3u) << 3;
        phys_word0[i] = (phys_row0 & ~3u) + ((start_bit >> 5) << 2);
        uint32_t bit_in_w = start_bit & 31u;
        uint32_t total_end = bit_in_w + width_bits;
        uint32_t dw = (total_end + 31u) >> 5;
        if (dw == 0u || dw > 512u)
            return 0;

        uint32_t fm = 0xFFFFFFFFu >> bit_in_w;
        uint32_t rem_end = total_end & 31u;
        uint32_t lm = (rem_end == 0u) ? 0xFFFFFFFFu : (0xFFFFFFFFu << (32u - rem_end));
        if (dw == 1u)
            fm &= lm;

        first_mask[i] = fm;
        last_mask[i]  = lm;
        dst_words[i]  = dw;
        rect_h[i]     = h;
        pat_y0[i]     = pat_solid ? 0u : (uint8_t)(cr[i].top & 7);
        if (qd_is_screen_phys(phys_row0, blt_stat))
            on_screen = 1u;
    }

    uint8_t need_shield = (on_screen && !st->hwcur_active) ? 1u : 0u;
    st->in_blit = 1u;
    if (need_shield) {
        qd_rect_t sr;
        sr.top    = (int16_t)(u_dr.top - dst_bounds.top);
        sr.left   = (int16_t)(u_dr.left - dst_bounds.left);
        sr.bottom = (int16_t)(u_dr.bottom - dst_bounds.top);
        sr.right  = (int16_t)(u_dr.right - dst_bounds.left);
        mac_shield_cursor(&sr, 0u);
    }

    uint32_t base_cmd = ((uint32_t)pat_solid << 9) | ((uint32_t)trans_bg << 8) |
                        BLT_CMD_DEPTH(depth_log2) | ((uint32_t)invert_src << 4) |
                        ((uint32_t)rop << 2) | BLT_CMD_OP(BLT_OP_FILL);

    for (uint32_t i = 0u; i < n_draw; i++) {
        if (i != 0u)
            qd_wait_idle(mmio);
        blt_wr32(mmio, BLT_DST_ADDR,   phys_word0[i]);
        blt_wr32(mmio, BLT_STRIDE,     (uint32_t)dst_stride);
        blt_wr32(mmio, BLT_SIZE,       (rect_h[i] << 16) | dst_words[i]);
        blt_wr32(mmio, BLT_FIRST_MASK, first_mask[i]);
        blt_wr32(mmio, BLT_LAST_MASK,  last_mask[i]);
        blt_wr32(mmio, BLT_FG_COLOR,   fg);
        blt_wr32(mmio, BLT_BG_COLOR,   bg);
        blt_wr32(mmio, BLT_PAT_LO,     pat_lo);
        blt_wr32(mmio, BLT_PAT_HI,     pat_hi);
        blt_wr32(mmio, BLT_CMD,        ((uint32_t)pat_y0[i] << 10) | base_cmd);
    }
    qd_wait_idle(mmio);

    if (need_shield)
        mac_show_cursor();
    st->in_blit = 0u;
    st->ops_fill += n_draw;
    return 1;
}

static int qd_exec_rect_fill(qd_state_t *st, const qd_rect_t *r_in, const uint8_t *pat_bytes,
                             uint8_t rop, uint8_t invert_src, uint8_t trans_bg,
                             uint8_t use_invert_mask, uint32_t min_pixels)
{
    if (!r_in)
        return 0;
    return qd_exec_rects_fill(st, 0, r_in, 1u, pat_bytes, rop, invert_src, trans_bg,
                              use_invert_mask, min_pixels);
}

static int qd_decode_pat_mode(int16_t mode, uint8_t *rop_out, uint8_t *inv_out, uint8_t *trans_out)
{
    uint16_t m = (uint16_t)mode & 7u;
    if ((uint16_t)mode >= 16u) /* Arithmetic / dither modes >= 16 -> fallback */
        return 0;
    *inv_out = (m >= 4u) ? 1u : 0u;
    switch (m & 3u) {
    case 0u: *rop_out = BLT_ROP_COPY; *trans_out = 0u; return 1; /* patCopy */
    case 1u: *rop_out = BLT_ROP_COPY; *trans_out = 1u; return 1; /* patOr (1->fg, 0->nop) */
    case 3u: *rop_out = BLT_ROP_BIC;  *trans_out = 1u; return 1; /* patBic (1->bg, 0->nop) */
    default: return 0; /* patXor on multi-bit colors uses subtle CLUT complement */
    }
}

static int qd_port_pattern(const uint8_t *port, uint8_t is_cport, uint16_t pixpat_off,
                           uint8_t pat_out[8])
{
    if (!is_cport) {
        const uint8_t *src = port + ((pixpat_off == 32u) ? 32u : 58u);
        for (uint32_t i = 0u; i < 8u; i++)
            pat_out[i] = src[i];
        return 1;
    }
    void **pp_h = *(void ***)(port + pixpat_off);
    pp_h = (void **)qd_clean_ptr(pp_h);
    if (!pp_h)
        return 0;
    const qd_pixpat_t *pp = (const qd_pixpat_t *)qd_clean_ptr(*pp_h);
    if (!pp || pp->patType != 0)
        return 0;
    /* For patType == 0 (old-style 1-bit pattern), BackPat/PenPat/OpenCPort write
     * the 8-byte pattern into *(pp->patData); pp->pat1Data holds ROM's 0xAA55 stub. */
    void **pd_h = (void **)qd_clean_ptr(pp->patData);
    if (!pd_h)
        return 0;
    const uint8_t *pd = (const uint8_t *)qd_clean_ptr(*pd_h);
    if (!pd)
        return 0;
    for (uint32_t i = 0u; i < 8u; i++)
        pat_out[i] = pd[i];
    return 1;
}

uint32_t qd_handle_erase_rect(qd_state_t *st, const uint8_t *args)
{
    const qd_rect_t *r = *(const qd_rect_t *const *)(args + 0u);
    r = (const qd_rect_t *)qd_clean_ptr((void *)r);
    if (!r) return 0u;

    uint8_t *port = 0;
    mac_get_port((void **)&port);
    port = (uint8_t *)qd_clean_ptr(port);
    if (!port) return 0u;

    uint8_t is_cport = ((*(const uint16_t *)(port + 6u) & 0xC000u) == 0xC000u) ? 1u : 0u;
    uint8_t pat[8];
    if (!qd_port_pattern(port, is_cport, 32u, pat))
        return 0u;

    if (!qd_exec_rects_fill(st, port, r, 1u, pat, BLT_ROP_COPY, 0u, 0u, 0u, qd_fill_min_pixels(st))) {
        st->ops_fallback++;
        return 0u;
    }
    return 1u;
}

uint32_t qd_handle_paint_rect(qd_state_t *st, const uint8_t *args)
{
    const qd_rect_t *r = *(const qd_rect_t *const *)(args + 0u);
    r = (const qd_rect_t *)qd_clean_ptr((void *)r);
    if (!r) return 0u;

    uint8_t *port = 0;
    mac_get_port((void **)&port);
    port = (uint8_t *)qd_clean_ptr(port);
    if (!port) return 0u;

    if (*(const int16_t *)(port + 66u) < 0) /* pnVis < 0: HidePen active */
        return 1u;

    uint8_t is_cport = ((*(const uint16_t *)(port + 6u) & 0xC000u) == 0xC000u) ? 1u : 0u;
    int16_t pn_mode = *(const int16_t *)(port + 56u);
    uint8_t rop = 0u, inv = 0u, trans = 0u;
    if (!qd_decode_pat_mode(pn_mode, &rop, &inv, &trans))
        return 0u;

    uint8_t pat[8];
    if (!qd_port_pattern(port, is_cport, 58u, pat))
        return 0u;

    if (!qd_exec_rects_fill(st, port, r, 1u, pat, rop, inv, trans, 0u, qd_fill_min_pixels(st))) {
        st->ops_fallback++;
        return 0u;
    }
    return 1u;
}

uint32_t qd_handle_invert_rect(qd_state_t *st, const uint8_t *args)
{
    /* Respect Color QuickDraw HiliteMode ($0938 bit 7): only normal XOR invert here */
    if ((*(volatile uint8_t *)0x0938u & 0x80u) == 0u) {
        st->ops_fallback++;
        return 0u;
    }
    const qd_rect_t *r = *(const qd_rect_t *const *)(args + 0u);
    r = (const qd_rect_t *)qd_clean_ptr((void *)r);
    if (!r) return 0u;
    if (!qd_exec_rects_fill(st, 0, r, 1u, 0, BLT_ROP_XOR, 0u, 0u, 1u, qd_fill_min_pixels(st))) {
        st->ops_fallback++;
        return 0u;
    }
    return 1u;
}

uint32_t qd_handle_fill_rect(qd_state_t *st, const uint8_t *args)
{
    const uint8_t *pat = *(const uint8_t *const *)(args + 0u);
    const qd_rect_t *r = *(const qd_rect_t *const *)(args + 4u);
    pat = (const uint8_t *)qd_clean_ptr((void *)pat);
    r   = (const qd_rect_t *)qd_clean_ptr((void *)r);
    if (!pat || !r)
        return 0u;
    if (!qd_exec_rects_fill(st, 0, r, 1u, pat, BLT_ROP_COPY, 0u, 0u, 0u, qd_fill_min_pixels(st))) {
        st->ops_fallback++;
        return 0u;
    }
    return 1u;
}

uint32_t qd_handle_frame_rect(qd_state_t *st, const uint8_t *args)
{
    const qd_rect_t *r = *(const qd_rect_t *const *)(args + 0u);
    r = (const qd_rect_t *)qd_clean_ptr((void *)r);
    if (!r) return 0u;
    if (r->bottom <= r->top || r->right <= r->left)
        return 1u;

    uint8_t *port = 0;
    mac_get_port((void **)&port);
    port = (uint8_t *)qd_clean_ptr(port);
    if (!port) return 0u;

    if (*(const int16_t *)(port + 66u) < 0)
        return 1u;
    int16_t pv = *(const int16_t *)(port + 52u);
    int16_t ph = *(const int16_t *)(port + 54u);
    if (pv <= 0 || ph <= 0)
        return 1u;

    int16_t pn_mode = *(const int16_t *)(port + 56u);
    uint8_t rop = 0u, inv = 0u, trans = 0u;
    if (!qd_decode_pat_mode(pn_mode, &rop, &inv, &trans))
        return 0u;

    uint8_t is_cport = ((*(const uint16_t *)(port + 6u) & 0xC000u) == 0xC000u) ? 1u : 0u;
    uint8_t pat[8];
    if (!qd_port_pattern(port, is_cport, 58u, pat))
        return 0u;

    qd_rect_t edges[4];
    uint32_t count;
    int32_t w = (int32_t)r->right - (int32_t)r->left;
    int32_t h = (int32_t)r->bottom - (int32_t)r->top;
    if (h <= ((int32_t)pv << 1) || w <= ((int32_t)ph << 1)) {
        edges[0] = *r;
        count = 1u;
    } else {
        int16_t inner_top = (int16_t)(r->top + pv);
        int16_t inner_bot = (int16_t)(r->bottom - pv);
        edges[0] = (qd_rect_t){ r->top, r->left, inner_top, r->right };
        edges[1] = (qd_rect_t){ inner_bot, r->left, r->bottom, r->right };
        edges[2] = (qd_rect_t){ inner_top, r->left, inner_bot, (int16_t)(r->left + ph) };
        edges[3] = (qd_rect_t){ inner_top, (int16_t)(r->right - ph), inner_bot, r->right };
        count = 4u;
    }

    if (!qd_exec_rects_fill(st, port, edges, count, pat, rop, inv, trans, 0u,
                            qd_fill_min_pixels(st))) {
        st->ops_fallback++;
        return 0u;
    }
    return 1u;
}

static uint32_t qd_exec_axis_line(qd_state_t *st, int16_t v_arg, int16_t h_arg, uint8_t is_rel)
{
    uint8_t *port = 0;
    mac_get_port((void **)&port);
    port = (uint8_t *)qd_clean_ptr(port);
    if (!port) return 0u;

    uint8_t is_cport = 0u;
    qd_rect_t clip;
    if (!qd_port_ok(port, &is_cport, &clip))
        return 0u;

    int16_t v0 = *(const int16_t *)(port + 48u);
    int16_t h0 = *(const int16_t *)(port + 50u);
    int32_t v1_32 = is_rel ? ((int32_t)v0 + (int32_t)v_arg) : (int32_t)v_arg;
    int32_t h1_32 = is_rel ? ((int32_t)h0 + (int32_t)h_arg) : (int32_t)h_arg;
    if (v1_32 < -32768 || v1_32 > 32767 || h1_32 < -32768 || h1_32 > 32767)
        return 0u;
    int16_t v1 = (int16_t)v1_32;
    int16_t h1 = (int16_t)h1_32;

    if (h1 != h0 && v1 != v0)
        return 0u;
    if (h1 == h0 && v1 == v0)
        return 1u;

    int16_t pv = *(const int16_t *)(port + 52u);
    int16_t ph = *(const int16_t *)(port + 54u);
    if (*(const int16_t *)(port + 66u) < 0 || pv <= 0 || ph <= 0) {
        *(int16_t *)(port + 48u) = v1;
        *(int16_t *)(port + 50u) = h1;
        return 1u;
    }

    int32_t bot32 = (int32_t)((v0 > v1) ? v0 : v1) + (int32_t)pv;
    int32_t rgt32 = (int32_t)((h0 > h1) ? h0 : h1) + (int32_t)ph;
    if (bot32 > 32767 || rgt32 > 32767)
        return 0u;

    int16_t pn_mode = *(const int16_t *)(port + 56u);
    uint8_t rop = 0u, inv = 0u, trans = 0u;
    if (!qd_decode_pat_mode(pn_mode, &rop, &inv, &trans))
        return 0u;

    uint8_t pat[8];
    if (!qd_port_pattern(port, is_cport, 58u, pat))
        return 0u;

    qd_rect_t r;
    r.top    = (v0 < v1) ? v0 : v1;
    r.left   = (h0 < h1) ? h0 : h1;
    r.bottom = (int16_t)bot32;
    r.right  = (int16_t)rgt32;

    if (!qd_exec_rects_fill(st, port, &r, 1u, pat, rop, inv, trans, 0u, qd_fill_min_pixels(st))) {
        st->ops_fallback++;
        return 0u;
    }
    *(int16_t *)(port + 48u) = v1;
    *(int16_t *)(port + 50u) = h1;
    return 1u;
}

uint32_t qd_handle_line_to(qd_state_t *st, const uint8_t *args)
{
    int16_t v = *(const int16_t *)(args + 0u);
    int16_t h = *(const int16_t *)(args + 2u);
    return qd_exec_axis_line(st, v, h, 0u);
}

uint32_t qd_handle_line(qd_state_t *st, const uint8_t *args)
{
    int16_t dv = *(const int16_t *)(args + 0u);
    int16_t dh = *(const int16_t *)(args + 2u);
    return qd_exec_axis_line(st, dv, dh, 1u);
}

static int qd_port_op_color(const uint8_t *port, uint16_t *op_col_out)
{
    if (!port || ((*(const uint16_t *)(port + 6u) & 0xC000u) != 0xC000u))
        return 0;
    void **gv_h = (void **)qd_clean_ptr(*(void *const *)(port + 8u));
    if (!gv_h)
        return 0;
    const uint8_t *gv = (const uint8_t *)qd_clean_ptr(*gv_h);
    if (!gv)
        return 0;
    *op_col_out = rgb_to_rgb555((const qd_rgb_t *)(gv + 0u));
    return 1;
}

static uint8_t qd_shield_begin(qd_state_t *st, uint32_t blt_stat,
                               uint32_t phys_dst0, const qd_rect_t *dr, const qd_rect_t *dst_bounds,
                               uint32_t phys_src0, const qd_rect_t *sr, const qd_rect_t *src_bounds,
                               uint8_t has_src)
{
    uint8_t dst_on_scr = qd_is_screen_phys(phys_dst0, blt_stat) ? 1u : 0u;
    uint8_t src_on_scr = (has_src && qd_is_screen_phys(phys_src0, blt_stat)) ? 1u : 0u;
    uint8_t need_shield = ((dst_on_scr || src_on_scr) && !st->hwcur_active) ? 1u : 0u;

    st->in_blit = 1u;
    if (need_shield) {
        qd_rect_t shield_r;
        const qd_rect_t *r_use = dst_on_scr ? dr : sr;
        const qd_rect_t *b_use = dst_on_scr ? dst_bounds : src_bounds;
        shield_r.top    = (int16_t)(r_use->top - b_use->top);
        shield_r.left   = (int16_t)(r_use->left - b_use->left);
        shield_r.bottom = (int16_t)(r_use->bottom - b_use->top);
        shield_r.right  = (int16_t)(r_use->right - b_use->left);
        if (dst_on_scr && src_on_scr) {
            int16_t st2 = (int16_t)(sr->top - src_bounds->top);
            int16_t sl2 = (int16_t)(sr->left - src_bounds->left);
            int16_t sb2 = (int16_t)(sr->bottom - src_bounds->top);
            int16_t sr2 = (int16_t)(sr->right - src_bounds->left);
            if (st2 < shield_r.top) shield_r.top = st2;
            if (sl2 < shield_r.left) shield_r.left = sl2;
            if (sb2 > shield_r.bottom) shield_r.bottom = sb2;
            if (sr2 > shield_r.right) shield_r.right = sr2;
        }
        mac_shield_cursor(&shield_r, 0u);
    }
    return need_shield;
}

static int qd_exec_copy_hw(qd_state_t *st,
                           uint32_t src_base, uint16_t src_stride, const qd_rect_t *src_bounds, uint8_t src_dlog2,
                           uint32_t dst_base, uint16_t dst_stride, const qd_rect_t *dst_bounds, uint8_t dst_dlog2,
                           const qd_rect_t *sr, const qd_rect_t *dr,
                           uint8_t op, uint8_t rop, uint8_t invert_src, uint8_t trans_bg,
                           uint32_t fg, uint32_t bg, uint8_t arith, uint16_t op_color)
{
    uint32_t w = (uint32_t)(uint16_t)(dr->right - dr->left);
    uint32_t h = (uint32_t)(uint16_t)(dr->bottom - dr->top);
    if ((w * h) < QD_MIN_PIXELS || w == 0u || h == 0u || h > 1024u)
        return 0;

    uint32_t mmio = qd_slot_base(st->slot);
    uint32_t blt_stat = blt_rd32(mmio, BLT_STATUS);
    if ((blt_stat & 1u) ||
        !qd_bits_depth_safe(src_base, src_dlog2, blt_stat, mmio) ||
        !qd_bits_depth_safe(dst_base, dst_dlog2, blt_stat, mmio))
        return 0;

    uint32_t dst_bit = (uint32_t)(uint16_t)(dr->left - dst_bounds->left) << dst_dlog2;
    uint32_t src_bit = (uint32_t)(uint16_t)(sr->left - src_bounds->left) << src_dlog2;
    uint32_t dst_wb  = w << dst_dlog2;
    uint32_t src_wb  = w << src_dlog2;

    uint32_t dst_top_off = (uint32_t)(uint16_t)(dr->top - dst_bounds->top) * dst_stride;
    uint32_t src_top_off = (uint32_t)(uint16_t)(sr->top - src_bounds->top) * src_stride;

    uint32_t phys_dst0 = 0u, phys_src0 = 0u;
    if (!qd_translate_span(dst_base + dst_top_off,
                           (h - 1u) * dst_stride + ((dst_bit + dst_wb + 7u) >> 3),
                           blt_stat, st->slot, 1u, &phys_dst0))
        return 0;
    if (!qd_translate_span(src_base + src_top_off,
                           (h - 1u) * src_stride + ((src_bit + src_wb + 7u) >> 3),
                           blt_stat, st->slot, 0u, &phys_src0))
        return 0;

    uint8_t dir_up = (phys_dst0 > phys_src0) ? 1u : 0u;
    uint32_t dst_row_phys = phys_dst0 + (dir_up ? (h - 1u) * dst_stride : 0u);
    uint32_t src_row_phys = phys_src0 + (dir_up ? (h - 1u) * src_stride : 0u);

    dst_bit += (dst_row_phys & 3u) << 3;
    src_bit += (src_row_phys & 3u) << 3;

    uint32_t dst_word = (dst_row_phys & ~3u) + ((dst_bit >> 5) << 2);
    uint32_t src_word = (src_row_phys & ~3u) + ((src_bit >> 5) << 2);
    uint32_t dst_boff = dst_bit & 31u;
    uint32_t src_boff = src_bit & 31u;

    uint32_t dst_end = dst_boff + dst_wb;
    uint32_t src_end = src_boff + src_wb;
    uint32_t dst_words = (dst_end + 31u) >> 5;
    uint32_t src_words = (src_end + 31u) >> 5;
    if (dst_words == 0u || dst_words > 512u || src_words == 0u || src_words > 512u)
        return 0;

    uint32_t first_mask = 0xFFFFFFFFu >> dst_boff;
    uint32_t rem_end = dst_end & 31u;
    uint32_t last_mask = (rem_end == 0u) ? 0xFFFFFFFFu : (0xFFFFFFFFu << (32u - rem_end));
    if (dst_words == 1u)
        first_mask &= last_mask;

    uint32_t src_info = 0u;
    if (op == BLT_OP_BLIT) {
        uint32_t sh_amt = (dst_boff - src_boff) & 31u;
        uint32_t preload_2 = (dst_boff < src_boff) ? 1u : 0u;
        src_info = (preload_2 << 15) | (sh_amt << 10) | src_words;
    } else {
        uint32_t dst_pix_off = dst_boff >> dst_dlog2;
        src_info = (dst_pix_off << 16) | (src_boff << 10) | src_words;
    }

    uint8_t need_shield = qd_shield_begin(st, blt_stat, phys_dst0, dr, dst_bounds,
                                          phys_src0, sr, src_bounds, 1u);

    blt_wr32(mmio, BLT_DST_ADDR,   dst_word);
    blt_wr32(mmio, BLT_SRC_ADDR,   src_word);
    blt_wr32(mmio, BLT_STRIDE,     ((uint32_t)src_stride << 16) | (uint32_t)dst_stride);
    blt_wr32(mmio, BLT_SIZE,       (h << 16) | dst_words);
    blt_wr32(mmio, BLT_SRC_INFO,   src_info);
    blt_wr32(mmio, BLT_FIRST_MASK, first_mask);
    blt_wr32(mmio, BLT_LAST_MASK,  last_mask);
    blt_wr32(mmio, BLT_FG_COLOR,   fg);
    blt_wr32(mmio, BLT_BG_COLOR,   bg);
    if (arith != BLT_ARITH_NONE)
        blt_wr32(mmio, BLT_OP_COLOR, (uint32_t)op_color);
    blt_wr32(mmio, BLT_CMD,
             ((uint32_t)arith << 13) | ((uint32_t)trans_bg << 8) |
             BLT_CMD_DEPTH(dst_dlog2) | ((uint32_t)dir_up << 5) |
             ((uint32_t)invert_src << 4) | ((uint32_t)rop << 2) | BLT_CMD_OP(op));
    qd_wait_idle(mmio);

    if (need_shield)
        mac_show_cursor();
    st->in_blit = 0u;
    if (op == BLT_OP_BLIT)
        st->ops_blit++;
    else
        st->ops_expand++;
    if (arith != BLT_ARITH_NONE)
        st->ops_arith++;
    return 1;
}

static int qd_exec_scale_hw(qd_state_t *st,
                            uint32_t src_base, uint16_t src_stride, const qd_rect_t *src_bounds,
                            uint32_t dst_base, uint16_t dst_stride, const qd_rect_t *dst_bounds,
                            uint8_t dlog2, const qd_rect_t *sr_orig, const qd_rect_t *dr_orig,
                            const qd_rect_t *dr_clip, uint8_t arith, uint16_t op_color)
{
    uint32_t sw = (uint32_t)(uint16_t)(sr_orig->right - sr_orig->left);
    uint32_t sh = (uint32_t)(uint16_t)(sr_orig->bottom - sr_orig->top);
    uint32_t dw = (uint32_t)(uint16_t)(dr_orig->right - dr_orig->left);
    uint32_t dh = (uint32_t)(uint16_t)(dr_orig->bottom - dr_orig->top);
    uint32_t cw = (uint32_t)(uint16_t)(dr_clip->right - dr_clip->left);
    uint32_t ch = (uint32_t)(uint16_t)(dr_clip->bottom - dr_clip->top);

    if ((cw * ch) < QD_MIN_PIXELS || sw == 0u || sh == 0u || dw == 0u || dh == 0u ||
        sw > 1024u || sh > 1024u || ch > 1024u)
        return 0;
    if (sr_orig->left < src_bounds->left || sr_orig->top < src_bounds->top ||
        sr_orig->right > src_bounds->right || sr_orig->bottom > src_bounds->bottom)
        return 0;

    uint32_t mmio = qd_slot_base(st->slot);
    uint32_t blt_stat = blt_rd32(mmio, BLT_STATUS);
    if ((blt_stat & 1u) ||
        !qd_bits_depth_safe(src_base, dlog2, blt_stat, mmio) ||
        !qd_bits_depth_safe(dst_base, dlog2, blt_stat, mmio))
        return 0;

    uint32_t dst_bit = (uint32_t)(uint16_t)(dr_clip->left - dst_bounds->left) << dlog2;
    uint32_t src_bit = (uint32_t)(uint16_t)(sr_orig->left - src_bounds->left) << dlog2;
    uint32_t dst_wb  = cw << dlog2;
    uint32_t src_wb  = sw << dlog2;
    uint32_t dst_span = (ch - 1u) * dst_stride + ((dst_bit + dst_wb + 7u) >> 3);
    uint32_t src_span = (sh - 1u) * src_stride + ((src_bit + src_wb + 7u) >> 3);

    uint32_t phys_dst0 = 0u, phys_src0 = 0u;
    if (!qd_translate_span(dst_base + (uint32_t)(uint16_t)(dr_clip->top - dst_bounds->top) * dst_stride,
                           dst_span, blt_stat, st->slot, 1u, &phys_dst0) ||
        !qd_translate_span(src_base + (uint32_t)(uint16_t)(sr_orig->top - src_bounds->top) * src_stride,
                           src_span, blt_stat, st->slot, 0u, &phys_src0))
        return 0;

    if (!((phys_dst0 + dst_span) <= phys_src0 || (phys_src0 + src_span) <= phys_dst0))
        return 0;

    dst_bit += (phys_dst0 & 3u) << 3;
    src_bit += (phys_src0 & 3u) << 3;

    uint32_t dst_word = (phys_dst0 & ~3u) + ((dst_bit >> 5) << 2);
    uint32_t src_word = (phys_src0 & ~3u) + ((src_bit >> 5) << 2);
    uint32_t dst_boff = dst_bit & 31u;
    uint32_t src_boff = src_bit & 31u;

    uint32_t dst_end   = dst_boff + dst_wb;
    uint32_t dst_words = (dst_end + 31u) >> 5;
    uint32_t src_words = (src_boff + src_wb + 31u) >> 5;
    if (dst_words == 0u || dst_words > 512u || src_words == 0u || src_words > 512u)
        return 0;

    uint32_t first_mask = 0xFFFFFFFFu >> dst_boff;
    uint32_t rem_end = dst_end & 31u;
    uint32_t last_mask = (rem_end == 0u) ? 0xFFFFFFFFu : (0xFFFFFFFFu << (32u - rem_end));
    if (dst_words == 1u)
        first_mask &= last_mask;

    uint32_t dx = (sw << 16) / dw;
    uint32_t dy = (sh << 16) / dh;
    uint32_t px_off_in_w = src_boff >> dlog2;
    uint32_t x0 = (px_off_in_w << 16) + ((uint32_t)(uint16_t)(dr_clip->left - dr_orig->left) * dx);
    uint32_t y0 = (uint32_t)(uint16_t)(dr_clip->top - dr_orig->top) * dy;

    uint8_t need_shield = qd_shield_begin(st, blt_stat, phys_dst0, dr_clip, dst_bounds,
                                          phys_src0, sr_orig, src_bounds, 1u);

    blt_wr32(mmio, BLT_DST_ADDR,   dst_word);
    blt_wr32(mmio, BLT_SRC_ADDR,   src_word);
    blt_wr32(mmio, BLT_STRIDE,     ((uint32_t)src_stride << 16) | (uint32_t)dst_stride);
    blt_wr32(mmio, BLT_SIZE,       (ch << 16) | dst_words);
    blt_wr32(mmio, BLT_SRC_INFO,   src_words);
    blt_wr32(mmio, BLT_FIRST_MASK, first_mask);
    blt_wr32(mmio, BLT_LAST_MASK,  last_mask);
    blt_wr32(mmio, BLT_SCALE_DX,   dx);
    blt_wr32(mmio, BLT_SCALE_DY,   dy);
    blt_wr32(mmio, BLT_SCALE_X0,   x0);
    blt_wr32(mmio, BLT_SCALE_Y0,   y0);
    if (arith != BLT_ARITH_NONE)
        blt_wr32(mmio, BLT_OP_COLOR, (uint32_t)op_color);
    blt_wr32(mmio, BLT_CMD,
             ((uint32_t)arith << 13) | BLT_CMD_DEPTH(dlog2) |
             BLT_CMD_OP(BLT_OP_SCALE));
    qd_wait_idle(mmio);

    if (need_shield)
        mac_show_cursor();
    st->in_blit = 0u;
    st->ops_scale++;
    if (arith != BLT_ARITH_NONE)
        st->ops_arith++;
    return 1;
}

uint32_t qd_handle_scroll_rect(qd_state_t *st, const uint8_t *args)
{
    void **upd_rgn = *(void **const *)(args + 0u);
    int16_t dv = *(const int16_t *)(args + 4u);
    int16_t dh = *(const int16_t *)(args + 6u);
    const qd_rect_t *r_in = *(const qd_rect_t *const *)(args + 8u);

    upd_rgn = (void **)qd_clean_ptr(upd_rgn);
    r_in    = (const qd_rect_t *)qd_clean_ptr((void *)r_in);
    if (!r_in || !upd_rgn)
        return 0u;

    /* Pure horizontal or pure vertical scrolls only */
    if (dh != 0 && dv != 0)
        return 0u;

    uint8_t *port = 0;
    mac_get_port((void **)&port);
    port = (uint8_t *)qd_clean_ptr(port);
    uint8_t is_cport = 0u;
    qd_rect_t clip;
    if (!qd_port_ok(port, &is_cport, &clip))
        return 0u;
    if (*(const int16_t *)(port + 66u) < 0) { /* pnVis < 0: HidePen active */
        qd_rect_t empty = { 0, 0, 0, 0 };
        mac_rect_rgn(upd_rgn, &empty);
        return 1u;
    }

    qd_rect_t cr = *r_in;
    if (cr.top < clip.top) cr.top = clip.top;
    if (cr.left < clip.left) cr.left = clip.left;
    if (cr.bottom > clip.bottom) cr.bottom = clip.bottom;
    if (cr.right > clip.right) cr.right = clip.right;
    if (cr.bottom <= cr.top || cr.right <= cr.left) {
        if (upd_rgn) {
            qd_rect_t empty = { 0, 0, 0, 0 };
            mac_rect_rgn(upd_rgn, &empty);
        }
        return 1u;
    }

    if (dh == 0 && dv == 0) {
        if (upd_rgn) {
            qd_rect_t empty = { 0, 0, 0, 0 };
            mac_rect_rgn(upd_rgn, &empty);
        }
        return 1u;
    }

    uint32_t base = 0u;
    uint16_t stride = 0u;
    qd_rect_t bounds;
    uint8_t dlog2 = 0u;
    int32_t ct_seed = 0;
    if (!qd_decode_bits((const qd_bitmap_t *)(port + 2u), &base, &stride, &bounds, &dlog2, &ct_seed))
        return 0u;

    if (cr.top < bounds.top) cr.top = bounds.top;
    if (cr.left < bounds.left) cr.left = bounds.left;
    if (cr.bottom > bounds.bottom) cr.bottom = bounds.bottom;
    if (cr.right > bounds.right) cr.right = bounds.right;
    if (cr.bottom <= cr.top || cr.right <= cr.left)
        return 0u;

    uint8_t bk_pat[8];
    if (!qd_port_pattern(port, is_cport, 32u, bk_pat))
        return 0u;

    uint32_t fg_chk = 0u, bg_chk = 0u;
    if (!qd_resolve_port_colors(st, port, is_cport, dlog2, base, ct_seed, 1u, 1u, &fg_chk, &bg_chk))
        return 0u;

    /* Compute overlapping kept region (src -> dst) and exposed strip */
    qd_rect_t copy_sr = cr, copy_dr = cr, exposed = cr;
    int has_copy = 0;

    if (dv > 0) {
        if (dv < (cr.bottom - cr.top)) {
            has_copy = 1;
            copy_sr.bottom = (int16_t)(cr.bottom - dv);
            copy_dr.top    = (int16_t)(cr.top + dv);
            exposed.bottom = (int16_t)(cr.top + dv);
        }
    } else if (dv < 0) {
        int16_t adv = (int16_t)(-dv);
        if (adv < (cr.bottom - cr.top)) {
            has_copy = 1;
            copy_sr.top    = (int16_t)(cr.top + adv);
            copy_dr.bottom = (int16_t)(cr.bottom - adv);
            exposed.top    = (int16_t)(cr.bottom - adv);
        }
    } else if (dh > 0) {
        if (dh < (cr.right - cr.left)) {
            has_copy = 1;
            copy_sr.right = (int16_t)(cr.right - dh);
            copy_dr.left  = (int16_t)(cr.left + dh);
            exposed.right = (int16_t)(cr.left + dh);
        }
    } else {
        int16_t adh = (int16_t)(-dh);
        if (adh < (cr.right - cr.left)) {
            has_copy = 1;
            copy_sr.left  = (int16_t)(cr.left + adh);
            copy_dr.right = (int16_t)(cr.right - adh);
            exposed.left  = (int16_t)(cr.right - adh);
        }
    }

    if (has_copy) {
        uint32_t cw = (uint32_t)(uint16_t)(copy_dr.right - copy_dr.left);
        uint32_t ch = (uint32_t)(uint16_t)(copy_dr.bottom - copy_dr.top);
        if ((cw * ch) < QD_MIN_PIXELS) {
            st->ops_fallback++;
            return 0u;
        }
        if (!qd_exec_copy_hw(st, base, stride, &bounds, dlog2,
                             base, stride, &bounds, dlog2,
                             &copy_sr, &copy_dr,
                             BLT_OP_BLIT, BLT_ROP_COPY, 0u, 0u, 0u, 0u,
                             BLT_ARITH_NONE, 0u)) {
            st->ops_fallback++;
            return 0u;
        }
    }

    /* Update updateRgn and fill exposed strip with bkPat (any >=1 px size) */
    if (!qd_exec_rect_fill(st, &exposed, bk_pat, BLT_ROP_COPY, 0u, 0u, 0u, 1u)) {
        st->ops_fallback++;
        return has_copy ? 1u : 0u;
    }

    if (upd_rgn)
        mac_rect_rgn(upd_rgn, &exposed);
    return 1u;
}

uint32_t qd_handle_copy_bits(qd_state_t *st, const uint8_t *args)
{
    void **mask_rgn = *(void **const *)(args + 0u);
    int16_t mode = *(const int16_t *)(args + 4u);
    const qd_rect_t *dr_in = *(const qd_rect_t *const *)(args + 6u);
    const qd_rect_t *sr_in = *(const qd_rect_t *const *)(args + 10u);
    const qd_bitmap_t *dst_bm = *(const qd_bitmap_t *const *)(args + 14u);
    const qd_bitmap_t *src_bm = *(const qd_bitmap_t *const *)(args + 18u);

    if (mask_rgn != 0)
        return 0u;

    uint16_t base_mode = (uint16_t)mode & ~0x0040u; /* accept ditherCopy flag cleanly */
    uint8_t arith = BLT_ARITH_NONE;
    if (base_mode == 32u)
        arith = BLT_ARITH_BLEND;
    else if (base_mode == 33u)
        arith = BLT_ARITH_ADDPIN;
    else if (base_mode == 35u)
        arith = BLT_ARITH_SUBPIN;
    else if (base_mode >= 8u)
        return 0u;

    dr_in  = (const qd_rect_t *)qd_clean_ptr((void *)dr_in);
    sr_in  = (const qd_rect_t *)qd_clean_ptr((void *)sr_in);
    dst_bm = (const qd_bitmap_t *)qd_clean_ptr((void *)dst_bm);
    src_bm = (const qd_bitmap_t *)qd_clean_ptr((void *)src_bm);
    if (!dr_in || !sr_in || !dst_bm || !src_bm)
        return 0u;

    int16_t sw = (int16_t)(sr_in->right - sr_in->left);
    int16_t sh = (int16_t)(sr_in->bottom - sr_in->top);
    int16_t dw = (int16_t)(dr_in->right - dr_in->left);
    int16_t dh = (int16_t)(dr_in->bottom - dr_in->top);
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
        return 0u;

    uint32_t src_base = 0u, dst_base = 0u;
    uint16_t src_stride = 0u, dst_stride = 0u;
    qd_rect_t src_bounds, dst_bounds;
    uint8_t src_dlog2 = 0u, dst_dlog2 = 0u;
    int32_t src_seed = 0, dst_seed = 0;

    if (!qd_decode_bits(src_bm, &src_base, &src_stride, &src_bounds, &src_dlog2, &src_seed) ||
        !qd_decode_bits(dst_bm, &dst_base, &dst_stride, &dst_bounds, &dst_dlog2, &dst_seed))
        return 0u;

    /* Supported depth combinations: same depth (1/2/4/8/16bpp) or 1bpp->2/4/8/16bpp expand */
    if (src_dlog2 != dst_dlog2 && src_dlog2 != 0u)
        return 0u;
    if (src_dlog2 == dst_dlog2 && src_dlog2 > 0u && src_seed != dst_seed)
        return 0u;
    if (arith != BLT_ARITH_NONE && dst_dlog2 != 4u)
        return 0u;

    qd_rect_t clip_rect = *dr_in;
    uint8_t has_clip = 0u;
    uint8_t *port = 0;
    mac_get_port((void **)&port);
    port = (uint8_t *)qd_clean_ptr(port);
    if (port) {
        uint8_t is_cport = 0u;
        uint32_t p_base = 0u;
        uint16_t p_stride = 0u;
        qd_rect_t p_bounds;
        uint8_t p_dlog2 = 0u;
        int32_t p_seed = 0;
        if (qd_decode_bits((const qd_bitmap_t *)(port + 2u), &p_base, &p_stride,
                           &p_bounds, &p_dlog2, &p_seed) && p_base == dst_base) {
            if (!qd_port_ok(port, &is_cport, &clip_rect))
                return 0u;
            has_clip = 1u;
        }
    }

    uint16_t op_color = 0u;
    if (arith != BLT_ARITH_NONE && !qd_port_op_color(port, &op_color))
        return 0u;

    if (sw != dw || sh != dh) {
        if (src_dlog2 != dst_dlog2 || dst_dlog2 < 3u)
            return 0u;
        qd_rect_t dr = *dr_in;
        if (has_clip) {
            if (dr.top < clip_rect.top) dr.top = clip_rect.top;
            if (dr.left < clip_rect.left) dr.left = clip_rect.left;
            if (dr.bottom > clip_rect.bottom) dr.bottom = clip_rect.bottom;
            if (dr.right > clip_rect.right) dr.right = clip_rect.right;
        }
        if (dr.top < dst_bounds.top) dr.top = dst_bounds.top;
        if (dr.left < dst_bounds.left) dr.left = dst_bounds.left;
        if (dr.bottom > dst_bounds.bottom) dr.bottom = dst_bounds.bottom;
        if (dr.right > dst_bounds.right) dr.right = dst_bounds.right;
        if (dr.bottom <= dr.top || dr.right <= dr.left)
            return 1u;
        if (!qd_exec_scale_hw(st, src_base, src_stride, &src_bounds,
                              dst_base, dst_stride, &dst_bounds, dst_dlog2,
                              sr_in, dr_in, &dr, arith, op_color)) {
            st->ops_fallback++;
            return 0u;
        }
        return 1u;
    }

    /* 1:1 Clip against port clipRect (if destination is thePort), dst_bounds, src_bounds */
    qd_rect_t sr = *sr_in;
    qd_rect_t dr = *dr_in;

    if (has_clip) {
        if (dr.top < clip_rect.top) { sr.top += (clip_rect.top - dr.top); dr.top = clip_rect.top; }
        if (dr.left < clip_rect.left) { sr.left += (clip_rect.left - dr.left); dr.left = clip_rect.left; }
        if (dr.bottom > clip_rect.bottom) { sr.bottom -= (dr.bottom - clip_rect.bottom); dr.bottom = clip_rect.bottom; }
        if (dr.right > clip_rect.right) { sr.right -= (dr.right - clip_rect.right); dr.right = clip_rect.right; }
    }

    if (dr.top < dst_bounds.top) { sr.top += (dst_bounds.top - dr.top); dr.top = dst_bounds.top; }
    if (dr.left < dst_bounds.left) { sr.left += (dst_bounds.left - dr.left); dr.left = dst_bounds.left; }
    if (dr.bottom > dst_bounds.bottom) { sr.bottom -= (dr.bottom - dst_bounds.bottom); dr.bottom = dst_bounds.bottom; }
    if (dr.right > dst_bounds.right) { sr.right -= (dr.right - dst_bounds.right); dr.right = dst_bounds.right; }

    if (sr.top < src_bounds.top) { dr.top += (src_bounds.top - sr.top); sr.top = src_bounds.top; }
    if (sr.left < src_bounds.left) { dr.left += (src_bounds.left - sr.left); sr.left = src_bounds.left; }
    if (sr.bottom > src_bounds.bottom) { dr.bottom -= (sr.bottom - src_bounds.bottom); sr.bottom = src_bounds.bottom; }
    if (sr.right > src_bounds.right) { dr.right -= (sr.right - src_bounds.right); sr.right = src_bounds.right; }

    if (dr.bottom <= dr.top || dr.right <= dr.left)
        return 1u;

    uint16_t m = base_mode & 7u;
    uint8_t inv = (m >= 4u) ? 1u : 0u;
    uint8_t m2 = (uint8_t)(m & 3u);

    if (src_dlog2 == dst_dlog2) {
        if (dst_dlog2 > 0u && arith == BLT_ARITH_NONE && m != 0u)
            return 0u;
        if (!qd_exec_copy_hw(st, src_base, src_stride, &src_bounds, src_dlog2,
                             dst_base, dst_stride, &dst_bounds, dst_dlog2,
                             &sr, &dr, BLT_OP_BLIT, m2, inv, 0u, 0u, 0u,
                             arith, op_color)) {
            st->ops_fallback++;
            return 0u;
        }
        return 1u;
    }

    /* 1bpp -> 2/4/8/16bpp OP_EXPAND */
    if (arith == BLT_ARITH_NONE && m2 == 2u) /* srcXor/notSrcXor */
        return 0u;

    uint32_t fg = 0xFFFFFFFFu, bg = 0u;
    if (!port)
        return 0u;
    uint8_t is_cport = ((*(const uint16_t *)(port + 6u) & 0xC000u) == 0xC000u) ? 1u : 0u;
    uint8_t trans_bg = (arith != BLT_ARITH_NONE || m2 == 0u) ? 0u : 1u;
    uint8_t need_fg = (arith == BLT_ARITH_NONE && m2 == 3u) ? 0u : 1u;
    uint8_t need_bg = (!trans_bg || (arith == BLT_ARITH_NONE && m2 == 3u)) ? 1u : 0u;
    if (!qd_resolve_port_colors(st, port, is_cport, dst_dlog2, dst_base, dst_seed,
                                need_fg, need_bg, &fg, &bg))
        return 0u;

    uint32_t use_fg = (arith == BLT_ARITH_NONE && m2 == 3u) ? bg : fg;
    if (!qd_exec_copy_hw(st, src_base, src_stride, &src_bounds, src_dlog2,
                         dst_base, dst_stride, &dst_bounds, dst_dlog2,
                         &sr, &dr, BLT_OP_EXPAND, BLT_ROP_COPY, inv, trans_bg,
                         use_fg, bg, arith, op_color)) {
        st->ops_fallback++;
        return 0u;
    }
    return 1u;
}

static void qd_hwcur_upload_thecrsr(uint32_t mmio)
{
    const volatile uint16_t *data = (const volatile uint16_t *)0x0844u;
    const volatile uint16_t *mask = (const volatile uint16_t *)0x0864u;
    for (uint32_t i = 0u; i < 8u; i++) {
        uint32_t d = ((uint32_t)data[i * 2u] << 16) | data[i * 2u + 1u];
        uint32_t m = ((uint32_t)mask[i * 2u] << 16) | mask[i * 2u + 1u];
        blt_wr32(mmio, CUR_DATA0 + i * 4u, d);
        blt_wr32(mmio, CUR_MASK0 + i * 4u, m);
    }
}

static void qd_hwcur_sync_pos(qd_state_t *st, uint32_t mmio)
{
    if (*(const volatile uint8_t *)0x08CDu != 0u) /* CrsrBusy */
        return;

    uint8_t crsr_new    = *(const volatile uint8_t *)0x08CEu; /* CrsrNew */
    uint8_t crsr_couple = *(const volatile uint8_t *)0x08CFu; /* CrsrCouple */
    if (crsr_new != 0u && crsr_couple != 0u) {
        int16_t ty = *(const volatile int16_t *)0x0828u; /* MTemp.v */
        int16_t tx = *(const volatile int16_t *)0x082Au; /* MTemp.h */
        int16_t pt = *(const volatile int16_t *)0x0834u; /* CrsrPin.top */
        int16_t pl = *(const volatile int16_t *)0x0836u; /* CrsrPin.left */
        int16_t pb = *(const volatile int16_t *)0x0838u; /* CrsrPin.bottom */
        int16_t pr = *(const volatile int16_t *)0x083Au; /* CrsrPin.right */
        if (pr > pl && pb > pt) {
            if (tx < pl) tx = pl;
            else if (tx >= pr) tx = (int16_t)(pr - 1);
            if (ty < pt) ty = pt;
            else if (ty >= pb) ty = (int16_t)(pb - 1);
        }
        *(volatile int16_t *)0x0828u = ty; /* MTemp.v */
        *(volatile int16_t *)0x082Au = tx; /* MTemp.h */
        *(volatile int16_t *)0x082Cu = ty; /* RawMouse.v */
        *(volatile int16_t *)0x082Eu = tx; /* RawMouse.h */
        *(volatile int16_t *)0x0830u = ty; /* Mouse.v */
        *(volatile int16_t *)0x0832u = tx; /* Mouse.h */
    }

    int16_t my = *(const volatile int16_t *)0x0830u;
    int16_t mx = *(const volatile int16_t *)0x0832u;
    int16_t hv = *(const volatile int16_t *)0x0884u;
    int16_t hh = *(const volatile int16_t *)0x0886u;

    if (st->hw_obscured && (mx != st->last_mx || my != st->last_my)) {
        st->hw_obscured = 0u;
        *(volatile uint8_t *)0x08D2u = 0u; /* CrsrObscure */
    }
    st->last_mx = mx;
    st->last_my = my;

    int16_t cx = (int16_t)(mx - hh);
    int16_t cy = (int16_t)(my - hv);
    *(volatile int16_t *)0x083Cu = cy;                /* CrsrRect.top */
    *(volatile int16_t *)0x083Eu = cx;                /* CrsrRect.left */
    *(volatile int16_t *)0x0840u = (int16_t)(cy + 16); /* CrsrRect.bottom */
    *(volatile int16_t *)0x0842u = (int16_t)(cx + 16); /* CrsrRect.right */

    blt_wr32(mmio, CUR_POS,
             (((uint32_t)(uint16_t)cy & 0x7FFu) << 16) | ((uint32_t)(uint16_t)cx & 0x7FFu));
    blt_wr32(mmio, CUR_CTRL, (st->hw_hide_cnt == 0 && !st->hw_obscured) ? 1u : 0u);
    *(volatile uint8_t *)0x08CEu = 0u; /* CrsrNew */
}

static void qd_hwcur_apply(qd_state_t *st, uint8_t enable)
{
    if (*(volatile uint16_t *)0x0A5Au == 0u || *(volatile uint32_t *)0x08EEu == 0u)
        return;
    if (*(const volatile uint8_t *)0x08CDu != 0u) /* CrsrBusy */
        return;

    uint32_t mmio = qd_slot_base(st->slot);
    uint32_t jcrsr_addr = (uint32_t)(uintptr_t)&st->jcrsr_stub[0];

    if (enable && !st->hwcur_active) {
        int16_t crs_state = *(volatile int16_t *)0x08D0u;
        if (crs_state >= 0 && st->orig_trap[QD_TRAP_HIDE_CURSOR] != 0u)
            mac_call_void_trap(st->orig_trap[QD_TRAP_HIDE_CURSOR]);

        st->hw_hide_cnt    = (crs_state < 0) ? (int16_t)(-crs_state) : 0;
        st->hw_shield_cnt  = 0;
        st->hw_obscured    = *(volatile uint8_t *)0x08D2u;
        st->last_mx        = *(const volatile int16_t *)0x0832u;
        st->last_my        = *(const volatile int16_t *)0x0830u;
        *(volatile int16_t *)0x08D0u = (int16_t)(-st->hw_hide_cnt);

        st->orig_jcrsrtask = *(volatile uint32_t *)0x08EEu;
        if (st->orig_jcrsrtask == jcrsr_addr)
            st->orig_jcrsrtask = 0u;

        qd_hwcur_upload_thecrsr(mmio);
        qd_hwcur_sync_pos(st, mmio);
        st->hwcur_active = 1u;
        *(volatile uint32_t *)0x08EEu = jcrsr_addr;
    } else if (!enable && st->hwcur_active) {
        blt_wr32(mmio, CUR_CTRL, 0u);
        st->hwcur_active = 0u;
        if (st->orig_jcrsrtask != 0u && *(volatile uint32_t *)0x08EEu == jcrsr_addr)
            *(volatile uint32_t *)0x08EEu = st->orig_jcrsrtask;

        *(volatile int16_t *)0x08D0u = (int16_t)(-(st->hw_hide_cnt + st->hw_shield_cnt));
        if (st->hw_hide_cnt == 0 && st->hw_shield_cnt == 0 &&
            st->orig_trap[QD_TRAP_SHOW_CURSOR] != 0u) {
            *(volatile int16_t *)0x08D0u = -1;
            mac_call_void_trap(st->orig_trap[QD_TRAP_SHOW_CURSOR]);
        }
    }
}

void qd_jcrsrtask_poll(qd_state_t *st)
{
    if (!st || st->magic != PMQD_MAGIC || !st->hwcur_active)
        return;
    if (*(const volatile uint8_t *)0x08CEu == 0u || *(const volatile uint8_t *)0x08CDu != 0u)
        return;
    qd_hwcur_sync_pos(st, qd_slot_base(st->slot));
}

uint32_t qd_cur_init(qd_state_t *st, const uint8_t *args)
{
    static const uint16_t arrow_data[16] = {
        0x0000u, 0x4000u, 0x6000u, 0x7000u, 0x7800u, 0x7C00u, 0x7E00u, 0x7F00u,
        0x7F80u, 0x7C00u, 0x6C00u, 0x4600u, 0x0600u, 0x0300u, 0x0300u, 0x0000u
    };
    static const uint16_t arrow_mask[16] = {
        0xC000u, 0xE000u, 0xF000u, 0xF800u, 0xFC00u, 0xFE00u, 0xFF00u, 0xFF80u,
        0xFFC0u, 0xFFE0u, 0xFE00u, 0xEF00u, 0xCF00u, 0x8780u, 0x0780u, 0x0300u
    };
    (void)args;
    volatile uint16_t *dst_d = (volatile uint16_t *)0x0844u;
    volatile uint16_t *dst_m = (volatile uint16_t *)0x0864u;
    for (uint32_t i = 0u; i < 16u; i++) {
        dst_d[i] = arrow_data[i];
        dst_m[i] = arrow_mask[i];
    }
    *(volatile int16_t *)0x0884u = 1;
    *(volatile int16_t *)0x0886u = 1;
    st->hw_hide_cnt    = 0;
    st->hw_shield_cnt  = 0;
    st->hw_obscured    = 0u;
    *(volatile int16_t *)0x08D0u = 0;
    *(volatile uint8_t *)0x08D2u = 0u;

    uint32_t mmio = qd_slot_base(st->slot);
    qd_hwcur_upload_thecrsr(mmio);
    qd_hwcur_sync_pos(st, mmio);
    return 1u;
}

uint32_t qd_cur_set(qd_state_t *st, const uint8_t *args)
{
    const uint8_t *crsr = (const uint8_t *)qd_clean_ptr(*(void *const *)args);
    if (!crsr)
        return 1u;
    volatile uint8_t *dst = (volatile uint8_t *)0x0844u;
    for (uint32_t i = 0u; i < 68u; i++)
        dst[i] = crsr[i];

    uint32_t mmio = qd_slot_base(st->slot);
    qd_hwcur_upload_thecrsr(mmio);
    qd_hwcur_sync_pos(st, mmio);
    return 1u;
}

uint32_t qd_cur_hide(qd_state_t *st, const uint8_t *args)
{
    (void)args;
    st->hw_hide_cnt++;
    *(volatile int16_t *)0x08D0u = (int16_t)(-(st->hw_hide_cnt + st->hw_shield_cnt));
    blt_wr32(qd_slot_base(st->slot), CUR_CTRL, 0u);
    return 1u;
}

uint32_t qd_cur_show(qd_state_t *st, const uint8_t *args)
{
    (void)args;
    if (st->hw_shield_cnt > 0)
        st->hw_shield_cnt--;
    else if (st->hw_hide_cnt > 0)
        st->hw_hide_cnt--;
    *(volatile int16_t *)0x08D0u = (int16_t)(-(st->hw_hide_cnt + st->hw_shield_cnt));
    if (st->hw_hide_cnt == 0 && !st->hw_obscured)
        blt_wr32(qd_slot_base(st->slot), CUR_CTRL, 1u);
    return 1u;
}

uint32_t qd_cur_shield(qd_state_t *st, const uint8_t *args)
{
    (void)args;
    st->hw_shield_cnt++;
    *(volatile int16_t *)0x08D0u = (int16_t)(-(st->hw_hide_cnt + st->hw_shield_cnt));
    return 1u;
}

uint32_t qd_cur_obscure(qd_state_t *st, const uint8_t *args)
{
    (void)args;
    st->hw_obscured = 1u;
    *(volatile uint8_t *)0x08D2u = 1u;
    blt_wr32(qd_slot_base(st->slot), CUR_CTRL, 0u);
    return 1u;
}

static void qd_write_stub(uint16_t stub[6], const qd_state_t *st, const void *tramp)
{
    stub[0] = 0x2F3Cu; /* move.l #imm32, -(sp) */
    stub[1] = (uint16_t)((uint32_t)(uintptr_t)st >> 16);
    stub[2] = (uint16_t)((uint32_t)(uintptr_t)st & 0xFFFFu);
    stub[3] = 0x4EF9u; /* jmp abs.l */
    stub[4] = (uint16_t)((uint32_t)(uintptr_t)tramp >> 16);
    stub[5] = (uint16_t)((uint32_t)(uintptr_t)tramp & 0xFFFFu);
}

static void qd_init_stubs(qd_state_t *st, const void *const *tramp_addrs, void *jcrsr_fn)
{
    for (uint32_t i = 0u; i < QD_TRAP_COUNT; i++)
        qd_write_stub(st->stub_code[i], st, tramp_addrs[i]);
    qd_write_stub(st->jcrsr_stub, st, jcrsr_fn);
}

static void qd_ensure_traps(qd_state_t *st)
{
    static const uint16_t trap_nums[QD_TRAP_COUNT] = {
        0x00A3u, /* _EraseRect */
        0x00A2u, /* _PaintRect */
        0x00A4u, /* _InvertRect */
        0x00A5u, /* _FillRect */
        0x00EFu, /* _ScrollRect */
        0x00ECu, /* _CopyBits */
        0x0050u, /* _InitCursor */
        0x0051u, /* _SetCursor */
        0x0052u, /* _HideCursor */
        0x0053u, /* _ShowCursor */
        0x0055u, /* _ShieldCursor */
        0x0056u, /* _ObscureCursor */
        0x00A1u, /* _FrameRect */
        0x0091u, /* _LineTo */
        0x0092u  /* _Line */
    };

    /* Wait until System resource file is open (CurMap @ $0A5A != 0) */
    if (*(volatile uint16_t *)0x0A5Au == 0u)
        return;

    for (uint32_t i = 0u; i < QD_TRAP_COUNT; i++) {
        uint32_t stub_addr = (uint32_t)(uintptr_t)&st->stub_code[i][0];
        uint32_t cur = mac_get_tool_trap(trap_nums[i]);
        if (cur != stub_addr) {
            st->orig_trap[i] = cur;
            mac_set_tool_trap(stub_addr, trap_nums[i]);
        }
    }
    st->traps_installed = 1u;

    if (st->hwcur_enabled) {
        if (!st->hwcur_active) {
            qd_hwcur_apply(st, 1u);
        } else {
            uint32_t jcrsr_addr = (uint32_t)(uintptr_t)&st->jcrsr_stub[0];
            uint32_t cur_j = *(volatile uint32_t *)0x08EEu;
            if (cur_j != 0u && cur_j != jcrsr_addr) {
                st->orig_jcrsrtask = cur_j;
                *(volatile uint32_t *)0x08EEu = jcrsr_addr;
            }
        }
    }
}

void qd_vbl_poll(qd_state_t *st)
{
    if (!st || st->magic != PMQD_MAGIC)
        return;
    qd_ensure_traps(st);
}

int16_t qd_driver_open(uint8_t *pb, uint8_t *dce, void *vbl_fn, void *jcrsr_fn,
                       void *t_erase, void *t_paint, void *t_invert,
                       void *t_fill, void *t_scroll, void *t_copy,
                       void *t_cur_init, void *t_cur_set, void *t_cur_hide,
                       void *t_cur_show, void *t_cur_shield, void *t_cur_obscure,
                       void *t_frame, void *t_line_to, void *t_line)
{
    (void)pb;
    if (!dce)
        return ERR_OPEN;

    /* AuxDCE.dCtlSlot is at byte offset 40 */
    uint8_t slot = dce[40];
    uint32_t mmio = qd_slot_base(slot);
    if (blt_rd32(mmio, BLT_ID) != PMQD_MAGIC)
        return ERR_OPEN;

    /* Reuse existing state if already opened */
    qd_state_t *prev = (qd_state_t *)qd_clean_ptr(*(void **)(dce + 16u)); /* dCtlStorage */
    if (prev && prev->magic == PMQD_MAGIC)
        return ERR_NO_ERR;

    qd_state_t *st = (qd_state_t *)mac_new_ptr_sys_clear(sizeof(qd_state_t));
    if (!st)
        return ERR_OPEN;

    st->magic         = PMQD_MAGIC;
    st->mmio_base     = mmio;
    st->slot          = slot;
    st->in_blit       = 0u;
    st->enabled       = (qd_pram_read((uint8_t)((slot << 4) + 7u)) == 0x51u) ? 0u : 1u;
    st->hwcur_enabled = (qd_pram_read((uint8_t)((slot << 4) + 8u)) == 0x51u) ? 0u : 1u;

    *(uint32_t *)(dce + 16u) = (uint32_t)(uintptr_t)st;

    const void *tramps[QD_TRAP_COUNT] = {
        t_erase, t_paint, t_invert, t_fill, t_scroll, t_copy,
        t_cur_init, t_cur_set, t_cur_hide, t_cur_show, t_cur_shield, t_cur_obscure,
        t_frame, t_line_to, t_line
    };
    qd_init_stubs(st, tramps, jcrsr_fn);
    qd_ensure_traps(st);

    /* Populate VBLTask: +4 qType=1 (vType), +6 vblAddr, +10 vblCount=60, +12 vblPhase=0, +14 st */
    *(int16_t  *)(st->vbl_task + 4u)  = 1;
    *(uint32_t *)(st->vbl_task + 6u)  = (uint32_t)(uintptr_t)vbl_fn;
    *(int16_t  *)(st->vbl_task + 10u) = 60;
    *(int16_t  *)(st->vbl_task + 12u) = 0;
    *(uint32_t *)(st->vbl_task + 14u) = (uint32_t)(uintptr_t)st;
    if (mac_vinstall(st->vbl_task) == 0)
        st->vbl_installed = 1u;

    return ERR_NO_ERR;
}

typedef struct __attribute__((packed)) {
    uint32_t srcAddr;
    uint32_t dstAddr;
    uint16_t srcStride;
    uint16_t dstStride;
    uint16_t width;
    uint16_t height;
} qd_yuv_req_t;

static int qd_exec_yuv2rgb_hw(qd_state_t *st, const qd_yuv_req_t *req)
{
    if (!req || (req->width & 1u) != 0u || req->width < 2u || req->width > 1024u ||
        req->height == 0u || req->height > 1024u ||
        (req->srcStride & 3u) != 0u || (req->dstStride & 3u) != 0u ||
        req->srcStride < (uint16_t)(req->width << 1) ||
        req->dstStride < (uint16_t)(req->width << 1))
        return 0;

    uint32_t mmio = qd_slot_base(st->slot);
    uint32_t blt_stat = blt_rd32(mmio, BLT_STATUS);
    if (blt_stat & 1u)
        return 0;

    uint32_t src_span = (uint32_t)(req->height - 1u) * req->srcStride + ((uint32_t)req->width << 1);
    uint32_t dst_span = (uint32_t)(req->height - 1u) * req->dstStride + ((uint32_t)req->width << 1);
    uint32_t phys_src0 = 0u, phys_dst0 = 0u;
    if (!qd_translate_span(qd_norm_vram_addr(req->srcAddr), src_span, blt_stat, st->slot, 0u, &phys_src0) ||
        !qd_translate_span(qd_norm_vram_addr(req->dstAddr), dst_span, blt_stat, st->slot, 1u, &phys_dst0))
        return 0;
    if ((phys_src0 & 3u) != 0u || (phys_dst0 & 3u) != 0u)
        return 0;
    if (!((phys_dst0 + dst_span) <= phys_src0 || (phys_src0 + src_span) <= phys_dst0))
        return 0;

    uint32_t words = (uint32_t)req->width >> 1;
    qd_rect_t yr = { 0, 0, (int16_t)req->height, (int16_t)req->width };
    uint8_t need_shield = qd_shield_begin(st, blt_stat, phys_dst0, &yr, &yr,
                                          phys_src0, &yr, &yr, 1u);

    blt_wr32(mmio, BLT_DST_ADDR,   phys_dst0);
    blt_wr32(mmio, BLT_SRC_ADDR,   phys_src0);
    blt_wr32(mmio, BLT_STRIDE,     ((uint32_t)req->srcStride << 16) | (uint32_t)req->dstStride);
    blt_wr32(mmio, BLT_SIZE,       ((uint32_t)req->height << 16) | words);
    blt_wr32(mmio, BLT_SRC_INFO,   words);
    blt_wr32(mmio, BLT_FIRST_MASK, 0xFFFFFFFFu);
    blt_wr32(mmio, BLT_LAST_MASK,  0xFFFFFFFFu);
    blt_wr32(mmio, BLT_CMD,        BLT_CMD_DEPTH(4u) | BLT_CMD_OP(BLT_OP_YUV2RGB));
    qd_wait_idle(mmio);

    if (need_shield)
        mac_show_cursor();
    st->in_blit = 0u;
    st->ops_yuv++;
    return 1;
}

int16_t qd_driver_ctl(uint8_t *pb, uint8_t *dce)
{
    uint16_t cs_code = *(const uint16_t *)(pb + 26u);
    qd_state_t *st = dce ? (qd_state_t *)(uintptr_t)*(const uint32_t *)(dce + 16u) : 0;
    if (!st || st->magic != PMQD_MAGIC)
        return ERR_CONTROL;

    if (cs_code == PANOMAC_CS_QD_SET) {
        const uint8_t *p = pb + 28u;
        st->enabled = p[0] ? 1u : 0u;
        if (st->enabled)
            qd_ensure_traps(st);
        qd_pram_write((uint8_t)((st->slot << 4) + 7u), st->enabled ? 0x00u : 0x51u);
        return ERR_NO_ERR;
    }
    if (cs_code == PANOMAC_CS_QD_HWCUR_SET) {
        const uint8_t *p = pb + 28u;
        st->hwcur_enabled = p[0] ? 1u : 0u;
        qd_pram_write((uint8_t)((st->slot << 4) + 8u), st->hwcur_enabled ? 0x00u : 0x51u);
        qd_ensure_traps(st);
        qd_hwcur_apply(st, st->hwcur_enabled);
        return ERR_NO_ERR;
    }
    if (cs_code == PANOMAC_CS_QD_YUV2RGB) {
        const qd_yuv_req_t *req = (const qd_yuv_req_t *)(pb + 28u);
        return qd_exec_yuv2rgb_hw(st, req) ? ERR_NO_ERR : ERR_CONTROL;
    }
    return ERR_CONTROL;
}

int16_t qd_driver_status(uint8_t *pb, uint8_t *dce)
{
    uint16_t cs_code = *(const uint16_t *)(pb + 26u);
    qd_state_t *st = dce ? (qd_state_t *)(uintptr_t)*(const uint32_t *)(dce + 16u) : 0;
    if (!st || st->magic != PMQD_MAGIC)
        return ERR_STATUS;

    if (cs_code == PANOMAC_CS_QD_GET) {
        uint8_t *p = pb + 28u;
        *(uint32_t *)(p + 0u)  = PMQD_MAGIC;
        p[4] = st->enabled;
        p[5] = st->slot;
        p[6] = st->traps_installed;
        p[7] = st->hwcur_active;
        *(uint32_t *)(p + 8u)  = st->ops_fill;
        *(uint32_t *)(p + 12u) = st->ops_blit;
        *(uint32_t *)(p + 16u) = st->ops_expand;
        return ERR_NO_ERR;
    }
    if (cs_code == PANOMAC_CS_QD_HWCUR_GET) {
        uint8_t *p = pb + 28u;
        *(uint32_t *)(p + 0u) = PMQD_MAGIC;
        p[4] = st->hwcur_enabled;
        p[5] = st->hwcur_active;
        p[6] = 0u;
        p[7] = 0u;
        return ERR_NO_ERR;
    }
    return ERR_STATUS;
}

int16_t qd_driver_close(uint8_t *pb, uint8_t *dce)
{
    (void)pb;
    qd_state_t *st = dce ? (qd_state_t *)(uintptr_t)*(const uint32_t *)(dce + 16u) : 0;
    if (st && st->magic == PMQD_MAGIC) {
        st->enabled = 0u;
        if (st->hwcur_active)
            qd_hwcur_apply(st, 0u);
        if (st->vbl_installed) {
            mac_vremove(st->vbl_task);
            st->vbl_installed = 0u;
        }
    }
    return ERR_NO_ERR;
}
