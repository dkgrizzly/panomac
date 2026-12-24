/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $C Apple NuBus Video Driver (.Display_Video_Pano) */

#include <stdint.h>

#define ERR_NO_ERR   0
#define ERR_CONTROL  (-17)
#define ERR_STATUS   (-18)
#define ERR_OPEN     (-23)

#define PMVD_MAGIC   0x504D5644u /* 'PMVD' */
#define PMV1_MAGIC   0x504D5631u /* 'PMV1' */

/* Slot $C Video MMIO Offsets (relative to slot base) */
#define VID_CTRL     0x100u
#define VID_STAT     0x104u
#define VID_CLUT_IDX 0x108u
#define VID_CLUT_RGB 0x10Cu

#define MODE_1BPP    0x80u
#define MODE_16BPP   0x84u
#define MODE_COUNT   5u

typedef struct __attribute__((packed)) {
    int16_t  gVersion;
    int16_t  gType;
    int16_t  gFormulaSize;
    int16_t  gChanCnt;
    int16_t  gDataCnt;
    int16_t  gDataWidth;
    uint8_t  gData[3][256];
} vid_gamma_t;

typedef struct __attribute__((packed)) {
    int16_t  value;
    uint16_t red;
    uint16_t green;
    uint16_t blue;
} vid_colorspec_t;

typedef struct {
    uint32_t    magic;          /* +0:  0x504D5644 'PMVD' */
    uint32_t    mmio_base;      /* +4:  Slot base during Open */
    uint8_t     res_mode;       /* +8:  0=640x480, 1=800x600, 2=512x384 */
    uint8_t     cur_mode;       /* +9:  0x80..0x84 */
    uint8_t     slot;           /* +10: Dynamic NuBus slot ($9..$E) */
    uint8_t     gray_mode;      /* +11: 0=color, 1=luminance gray */
    uint8_t     irq_enabled;    /* +12: 1=VBL IRQ enabled */
    uint8_t     sq_installed;   /* +13: 1=_SIntInstall active */
    uint8_t     pad[2];         /* +14..15 */
    uint8_t     sq_elem[16];    /* +16..31: Apple SlotIntQElement */
    uint8_t     clut[256][3];   /* Raw R,G,B entries */
    vid_gamma_t gamma_tbl;      /* Active GammaTbl (for cscGetGamma / HW LUT) */
} vid_state_t;

_Static_assert(__builtin_offsetof(vid_state_t, slot) == 10u, "vid_state_t slot offset");

static inline uint8_t vid_mmu32(void)
{
    return (*(volatile uint8_t *)0x0CB2u) != 0u;
}

static inline uint32_t vid_slot_base(uint8_t slot)
{
    return vid_mmu32() ? (0xF0000000u | ((uint32_t)slot << 24))
                       : ((uint32_t)slot << 20);
}

static inline uint32_t vid_sys_base(void)
{
    return vid_mmu32() ? 0x50FF0000u : 0x00FF0000u;
}

static inline void *vid_clean_ptr(void *p)
{
    uintptr_t a = (uintptr_t)p;
    if (!vid_mmu32())
        a &= 0x00FFFFFFu;
    return (void *)a;
}

static inline uint32_t vid_rd32(uint32_t base, uint32_t off)
{
    return *(volatile uint32_t *)(uintptr_t)(base + off);
}

static inline void vid_wr32(uint32_t base, uint32_t off, uint32_t v)
{
    *(volatile uint32_t *)(uintptr_t)(base + off) = v;
}

static inline void **mac_new_handle_sys_clear(uint32_t bytes)
{
    register uint32_t d0 __asm__("d0") = bytes;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA722\n\t" /* _NewHandleSysClear */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return ((int16_t)d0 == 0) ? (void **)a0 : 0;
}

static inline void mac_hlock(void **h)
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

static inline void mac_dispos_handle(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA023\n\t" /* _DisposHandle */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline int16_t mac_sint_install(void *sq_elem, uint8_t slot)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)sq_elem;
    register uint32_t d0 __asm__("d0") = (uint32_t)slot;
    __asm__ volatile (
        ".short 0xA075\n\t" /* _SIntInstall */
        : "+a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return (int16_t)d0;
}

static inline void mac_sint_remove(void *sq_elem, uint8_t slot)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)sq_elem;
    register uint32_t d0 __asm__("d0") = (uint32_t)slot;
    __asm__ volatile (
        ".short 0xA076\n\t" /* _SIntRemove */
        : "+a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static vid_state_t *vid_state_from_dce(const uint8_t *dce)
{
    dce = (const uint8_t *)vid_clean_ptr((void *)dce);
    if (!dce)
        return 0;
    void **h = (void **)vid_clean_ptr(*(void *const *)(dce + 20u));
    if (!h)
        return 0;
    vid_state_t *st = (vid_state_t *)vid_clean_ptr(*h);
    if (!st || st->magic != PMVD_MAGIC)
        return 0;
    return st;
}

static uint32_t vid_vram_base(const vid_state_t *st)
{
    return 0xF0000000u | ((uint32_t)st->slot << 24) | 0x8000u;
}

static uint32_t vid_mode_nentries(uint8_t mode)
{
    if (mode >= MODE_16BPP)
        return 0u;
    return 1u << (1u << (mode - MODE_1BPP));
}

static void vid_reset_gamma(vid_state_t *st)
{
    st->gamma_tbl.gVersion     = 0;
    st->gamma_tbl.gType        = 0;
    st->gamma_tbl.gFormulaSize = 0;
    st->gamma_tbl.gChanCnt     = 3;
    st->gamma_tbl.gDataCnt     = 256;
    st->gamma_tbl.gDataWidth   = 8;
    for (uint32_t i = 0u; i < 256u; i++) {
        st->gamma_tbl.gData[0][i] = (uint8_t)i;
        st->gamma_tbl.gData[1][i] = (uint8_t)i;
        st->gamma_tbl.gData[2][i] = (uint8_t)i;
    }
}

static void vid_write_hw_clut_range(vid_state_t *st, uint32_t start, uint32_t count)
{
    if (st->cur_mode >= MODE_16BPP || count == 0u || start >= 256u)
        return;
    if (start + count > 256u)
        count = 256u - start;

    uint32_t mmio = vid_slot_base(st->slot);
    vid_wr32(mmio, VID_CLUT_IDX, start);
    for (uint32_t i = 0u; i < count; i++) {
        uint32_t idx = start + i;
        uint8_t r = st->clut[idx][0];
        uint8_t g = st->clut[idx][1];
        uint8_t b = st->clut[idx][2];
        if (st->gray_mode) {
            uint8_t y = (uint8_t)((77u * r + 151u * g + 28u * b) >> 8);
            r = y; g = y; b = y;
        }
        r = st->gamma_tbl.gData[0][r];
        g = st->gamma_tbl.gData[1][g];
        b = st->gamma_tbl.gData[2][b];
        vid_wr32(mmio, VID_CLUT_RGB, ((uint32_t)r << 16) | ((uint32_t)g << 8) | b);
    }
}

static void vid_load_default_clut(vid_state_t *st)
{
    if (st->cur_mode >= MODE_16BPP)
        return;
    uint32_t n = vid_mode_nentries(st->cur_mode);
    for (uint32_t i = 0u; i < n; i++) {
        uint8_t v = (uint8_t)(255u - ((i * 255u) / (n - 1u)));
        st->clut[i][0] = v;
        st->clut[i][1] = v;
        st->clut[i][2] = v;
    }
    vid_write_hw_clut_range(st, 0u, n);
}

static void vid_apply_ctrl(const vid_state_t *st)
{
    uint32_t mmio = vid_slot_base(st->slot);
    uint32_t depth = (uint32_t)(st->cur_mode - MODE_1BPP);
    vid_wr32(mmio, VID_CTRL, ((uint32_t)(st->irq_enabled ? 1u : 0u) << 4) | depth);
}

static uint8_t vid_srsrc_id(uint8_t res_mode)
{
    if (res_mode == 2u)
        return 0x83u;
    return res_mode ? 0x81u : 0x80u;
}

static void vid_gray_page(const vid_state_t *st)
{
    static const uint16_t rb512[MODE_COUNT] = { 64u, 128u, 256u, 512u, 1024u };
    static const uint16_t rb640[MODE_COUNT] = { 80u, 160u, 320u, 640u, 1280u };
    static const uint16_t rb800[MODE_COUNT] = { 112u, 208u, 400u, 800u, 1600u };
    static const uint32_t pat_even[MODE_COUNT] = {
        0x55555555u, 0x33333333u, 0x0F0F0F0Fu, 0x00FF00FFu, 0x7FFF0000u
    };
    static const uint32_t pat_odd[MODE_COUNT] = {
        0xAAAAAAAAu, 0xCCCCCCCCu, 0xF0F0F0F0u, 0xFF00FF00u, 0x00007FFFu
    };

    uint32_t d = (uint32_t)(st->cur_mode - MODE_1BPP);
    uint32_t rows = (st->res_mode == 2u) ? 384u : (st->res_mode ? 600u : 480u);
    uint32_t rb = (st->res_mode == 2u) ? rb512[d] : (st->res_mode ? rb800[d] : rb640[d]);
    uint32_t words_per_row = rb >> 2;
    uint32_t pe = pat_even[d];
    uint32_t po = pat_odd[d];
    volatile uint32_t *vram = (volatile uint32_t *)(uintptr_t)(vid_slot_base(st->slot) + 0x8000u);

    for (uint32_t y = 0u; y < rows; y++) {
        uint32_t pat = (y & 1u) ? po : pe;
        for (uint32_t x = 0u; x < words_per_row; x++)
            *vram++ = pat;
    }
}

uint32_t vid_isr_handler(vid_state_t *st)
{
    if (!st || st->magic != PMVD_MAGIC)
        return 0u;
    uint32_t mmio = vid_slot_base(st->slot);
    if ((vid_rd32(mmio, VID_STAT) & 1u) == 0u)
        return 0u;
    vid_wr32(mmio, VID_STAT, 1u); /* W1C VBL IRQ */
    return 1u;
}

int16_t vid_driver_open(uint8_t *pb, uint8_t *dce, void *isr_fn)
{
    (void)pb;
    dce = (uint8_t *)vid_clean_ptr(dce);
    if (!dce)
        return ERR_OPEN;

    vid_state_t *prev = vid_state_from_dce(dce);
    if (prev)
        return ERR_NO_ERR;

    uint8_t slot = dce[40];
    uint32_t mmio = vid_slot_base(slot);
    uint32_t ctrl = vid_rd32(mmio, VID_CTRL);
    if ((ctrl & (1u << 8)) == 0u) /* Slot $C video not active */
        return ERR_OPEN;

    void **h = mac_new_handle_sys_clear(sizeof(vid_state_t));
    if (!h)
        return ERR_OPEN;
    mac_hlock(h);
    vid_state_t *st = (vid_state_t *)vid_clean_ptr(*h);
    if (!st) {
        mac_dispos_handle(h);
        return ERR_OPEN;
    }

    st->magic       = PMVD_MAGIC;
    st->mmio_base   = mmio;
    st->res_mode    = ((ctrl >> 10) & 1u) ? 2u : (uint8_t)((ctrl >> 9) & 1u);
    st->cur_mode    = MODE_1BPP;
    st->slot        = slot;
    st->gray_mode   = 0u;
    st->irq_enabled = 0u;

    vid_reset_gamma(st);
    vid_load_default_clut(st);
    vid_apply_ctrl(st);
    vid_wr32(mmio, VID_STAT, 1u);

    /* Install SlotIntQElement before enabling VBL IRQ in VID_CTRL */
    /* SlotIntQElement: +4 sqType=6, +6 sqPrio=0, +8 sqAddr, +12 sqParm */
    *(int16_t  *)(st->sq_elem + 4u)  = 6;
    *(int16_t  *)(st->sq_elem + 6u)  = 0;
    *(uint32_t *)(st->sq_elem + 8u)  = (uint32_t)(uintptr_t)isr_fn;
    *(uint32_t *)(st->sq_elem + 12u) = (uint32_t)(uintptr_t)st;
    if (mac_sint_install(st->sq_elem, slot) != 0) {
        mac_dispos_handle(h);
        return ERR_OPEN;
    }
    st->sq_installed = 1u;
    st->irq_enabled  = 1u;
    vid_wr32(mmio, VID_STAT, 1u);
    vid_apply_ctrl(st);

    *(uint32_t *)(dce + 20u) = (uint32_t)(uintptr_t)h;
    *(volatile uint32_t *)(uintptr_t)(vid_sys_base() + 0x0Cu) = PMV1_MAGIC;
    return ERR_NO_ERR;
}

int16_t vid_driver_ctl(uint8_t *pb, uint8_t *dce)
{
    vid_state_t *st = vid_state_from_dce(dce);
    pb = (uint8_t *)vid_clean_ptr(pb);
    if (!st || !pb)
        return ERR_CONTROL;

    uint16_t cs = *(const uint16_t *)(pb + 26u);
    if (cs == 1u) /* cscKillIO */
        return ERR_NO_ERR;

    uint8_t *cp = (uint8_t *)vid_clean_ptr(*(void *const *)(pb + 28u));
    if (!cp)
        return ERR_CONTROL;

    switch (cs) {
    case 0u: /* cscReset */
        st->cur_mode = MODE_1BPP;
        vid_apply_ctrl(st);
        vid_load_default_clut(st);
        *(uint16_t *)(cp + 0u) = MODE_1BPP;
        *(int16_t  *)(cp + 6u) = 0;
        *(uint32_t *)(cp + 8u) = vid_vram_base(st);
        return ERR_NO_ERR;

    case 2u: { /* cscSetMode */
        uint16_t mode = *(const uint16_t *)(cp + 0u);
        int16_t  page = *(const int16_t  *)(cp + 6u);
        if (mode < MODE_1BPP || mode > MODE_16BPP || page != 0)
            return ERR_CONTROL;
        st->cur_mode = (uint8_t)mode;
        vid_apply_ctrl(st);
        vid_load_default_clut(st);
        *(uint32_t *)(cp + 8u) = vid_vram_base(st);
        return ERR_NO_ERR;
    }

    case 3u: { /* cscSetEntries */
        if (st->cur_mode >= MODE_16BPP)
            return ERR_CONTROL;
        const vid_colorspec_t *tbl = (const vid_colorspec_t *)vid_clean_ptr(*(void *const *)(cp + 0u));
        int16_t start = *(const int16_t *)(cp + 4u);
        int16_t count = *(const int16_t *)(cp + 6u);
        uint32_t n = vid_mode_nentries(st->cur_mode);
        if (!tbl || count < 0 || (uint32_t)count >= n)
            return ERR_CONTROL;

        if (start >= 0) {
            uint32_t s = (uint32_t)start;
            uint32_t c = (uint32_t)count + 1u;
            if (s + c > n)
                return ERR_CONTROL;
            for (uint32_t i = 0u; i < c; i++) {
                st->clut[s + i][0] = (uint8_t)(tbl[i].red >> 8);
                st->clut[s + i][1] = (uint8_t)(tbl[i].green >> 8);
                st->clut[s + i][2] = (uint8_t)(tbl[i].blue >> 8);
            }
            vid_write_hw_clut_range(st, s, c);
        } else {
            for (int16_t i = 0; i <= count; i++) {
                uint16_t idx = (uint16_t)tbl[i].value;
                if ((uint32_t)idx < n) {
                    st->clut[idx][0] = (uint8_t)(tbl[i].red >> 8);
                    st->clut[idx][1] = (uint8_t)(tbl[i].green >> 8);
                    st->clut[idx][2] = (uint8_t)(tbl[i].blue >> 8);
                    vid_write_hw_clut_range(st, idx, 1u);
                }
            }
        }
        return ERR_NO_ERR;
    }

    case 4u: { /* cscSetGamma */
        const uint8_t *gt = (const uint8_t *)vid_clean_ptr(*(void *const *)(cp + 0u));
        if (!gt) {
            vid_reset_gamma(st);
        } else {
            int16_t fsz  = *(const int16_t *)(gt + 4u);
            int16_t chan = *(const int16_t *)(gt + 6u);
            int16_t cnt  = *(const int16_t *)(gt + 8u);
            int16_t wid  = *(const int16_t *)(gt + 10u);
            const uint8_t *gd = gt + 12u + (uint16_t)fsz;
            if (cnt != 256 || wid != 8 || (chan != 1 && chan != 3))
                return ERR_CONTROL;
            st->gamma_tbl.gVersion     = *(const int16_t *)(gt + 0u);
            st->gamma_tbl.gType        = *(const int16_t *)(gt + 2u);
            st->gamma_tbl.gFormulaSize = 0;
            st->gamma_tbl.gChanCnt     = 3;
            st->gamma_tbl.gDataCnt     = 256;
            st->gamma_tbl.gDataWidth   = 8;
            for (uint32_t i = 0u; i < 256u; i++) {
                st->gamma_tbl.gData[0][i] = gd[i];
                st->gamma_tbl.gData[1][i] = gd[(chan == 3) ? (256u + i) : i];
                st->gamma_tbl.gData[2][i] = gd[(chan == 3) ? (512u + i) : i];
            }
        }
        vid_write_hw_clut_range(st, 0u, vid_mode_nentries(st->cur_mode));
        return ERR_NO_ERR;
    }

    case 5u: { /* cscGrayPage */
        int16_t page = *(const int16_t *)(cp + 6u);
        if (page != 0)
            return ERR_CONTROL;
        vid_gray_page(st);
        return ERR_NO_ERR;
    }

    case 6u: /* cscSetGray */
        st->gray_mode = (cp[0] != 0u) ? 1u : 0u;
        vid_write_hw_clut_range(st, 0u, vid_mode_nentries(st->cur_mode));
        return ERR_NO_ERR;

    case 7u: { /* cscSetInterrupt (Apple convention: 0=enable, nonzero=disable) */
        st->irq_enabled = (cp[0] == 0u) ? 1u : 0u;
        vid_wr32(vid_slot_base(st->slot), VID_STAT, 1u);
        vid_apply_ctrl(st);
        return ERR_NO_ERR;
    }

    case 8u: /* cscDirectSetEntries */
        return ERR_CONTROL;

    case 9u: { /* cscSetDefaultMode */
        uint8_t def_m = cp[0];
        return (def_m == 0x80u || def_m == 0x81u || def_m == 0x83u) ? ERR_NO_ERR : ERR_CONTROL;
    }

    default:
        return ERR_CONTROL;
    }
}

int16_t vid_driver_status(uint8_t *pb, uint8_t *dce)
{
    vid_state_t *st = vid_state_from_dce(dce);
    pb = (uint8_t *)vid_clean_ptr(pb);
    if (!st || !pb)
        return ERR_STATUS;

    uint16_t cs = *(const uint16_t *)(pb + 26u);
    uint8_t *cp = (uint8_t *)vid_clean_ptr(*(void *const *)(pb + 28u));
    if (!cp)
        return ERR_STATUS;

    switch (cs) {
    case 2u: /* cscGetMode */
        *(uint16_t *)(cp + 0u) = (uint16_t)st->cur_mode;
        *(int16_t  *)(cp + 6u) = 0;
        *(uint32_t *)(cp + 8u) = vid_vram_base(st);
        return ERR_NO_ERR;

    case 3u: { /* cscGetEntries */
        if (st->cur_mode >= MODE_16BPP)
            return ERR_STATUS;
        vid_colorspec_t *tbl = (vid_colorspec_t *)vid_clean_ptr(*(void *const *)(cp + 0u));
        int16_t start = *(const int16_t *)(cp + 4u);
        int16_t count = *(const int16_t *)(cp + 6u);
        uint32_t n = vid_mode_nentries(st->cur_mode);
        if (!tbl || count < 0 || (uint32_t)count >= n)
            return ERR_STATUS;
        for (int16_t i = 0; i <= count; i++) {
            uint16_t idx = (start >= 0) ? (uint16_t)(start + i) : (uint16_t)tbl[i].value;
            if (start >= 0)
                tbl[i].value = (int16_t)idx;
            if ((uint32_t)idx < n) {
                tbl[i].red   = (uint16_t)st->clut[idx][0] * 0x0101u;
                tbl[i].green = (uint16_t)st->clut[idx][1] * 0x0101u;
                tbl[i].blue  = (uint16_t)st->clut[idx][2] * 0x0101u;
            }
        }
        return ERR_NO_ERR;
    }

    case 4u: { /* cscGetPages */
        uint16_t mode = *(const uint16_t *)(cp + 0u);
        if (mode < MODE_1BPP || mode > MODE_16BPP)
            return ERR_STATUS;
        *(int16_t *)(cp + 6u) = 1;
        return ERR_NO_ERR;
    }

    case 5u: { /* cscGetPageBase */
        uint16_t mode = *(const uint16_t *)(cp + 0u);
        int16_t  page = *(const int16_t  *)(cp + 6u);
        if (mode < MODE_1BPP || mode > MODE_16BPP || page != 0)
            return ERR_STATUS;
        *(uint32_t *)(cp + 8u) = vid_vram_base(st);
        return ERR_NO_ERR;
    }

    case 6u: /* cscGetGray */
        cp[0] = st->gray_mode;
        return ERR_NO_ERR;

    case 7u: /* cscGetInterrupt (Apple convention: 0=enabled, 1=disabled) */
        cp[0] = st->irq_enabled ? 0u : 1u;
        return ERR_NO_ERR;

    case 8u: /* cscGetGamma */
        *(uint32_t *)(cp + 0u) = (uint32_t)(uintptr_t)&st->gamma_tbl;
        return ERR_NO_ERR;

    case 9u: /* cscGetDefaultMode */
        cp[0] = vid_srsrc_id(st->res_mode);
        return ERR_NO_ERR;

    case 10u: /* cscGetCurMode (VDSwitchInfoRec) */
        *(uint16_t *)(cp + 0u)  = (uint16_t)st->cur_mode;
        *(uint32_t *)(cp + 2u)  = vid_srsrc_id(st->res_mode);
        *(int16_t  *)(cp + 6u)  = 0;
        *(uint32_t *)(cp + 8u)  = vid_vram_base(st);
        *(uint32_t *)(cp + 12u) = 0u;
        return ERR_NO_ERR;

    case 12u: /* cscGetConnection (VDDisplayConnectInfoRec) */
        *(int16_t  *)(cp + 0u)  = 6; /* kGenericRGBConnect / fixed display */
        cp[2]                   = 0u;
        cp[3]                   = 0u;
        *(uint32_t *)(cp + 4u)  = 3u; /* kAllModesValid | kAllModesSafe */
        *(uint32_t *)(cp + 8u)  = 0u;
        *(uint32_t *)(cp + 12u) = 0u;
        return ERR_NO_ERR;

    default:
        return ERR_STATUS;
    }
}

int16_t vid_driver_close(uint8_t *pb, uint8_t *dce)
{
    (void)pb;
    dce = (uint8_t *)vid_clean_ptr(dce);
    vid_state_t *st = vid_state_from_dce(dce);
    if (st) {
        uint32_t mmio = vid_slot_base(st->slot);
        st->irq_enabled = 0u;
        vid_apply_ctrl(st);
        vid_wr32(mmio, VID_STAT, 1u);
        if (st->sq_installed) {
            mac_sint_remove(st->sq_elem, st->slot);
            st->sq_installed = 0u;
        }
        st->magic = 0u;
        void **h = (void **)vid_clean_ptr(*(void *const *)(dce + 20u));
        if (h) {
            *(uint32_t *)(dce + 20u) = 0u;
            mac_dispos_handle(h);
        }
    }
    return ERR_NO_ERR;
}
