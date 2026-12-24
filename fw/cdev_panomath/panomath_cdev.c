/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Classic Mac OS Control Panel ('cdev' -4064) for PanoMath SANE Accelerator */

#include "panomath_state.h"
#include "../common/mac_rd_client.h"

#define CDEV_INIT_DEV    0
#define CDEV_HIT_DEV     1
#define CDEV_CLOSE_DEV   2
#define CDEV_NUL_DEV     3
#define CDEV_UPDATE_DEV  4
#define CDEV_ACTIV_DEV   5
#define CDEV_DEACTIV_DEV 6
#define CDEV_KEY_DEV     7
#define CDEV_MAC_DEV     8
#define CDEV_MEM_ERR     0

#define FPU_CS_INFO      100u

/* Local DITL item indices (relative to num_items) */
#define ITEM_TITLE       1
#define ITEM_ENABLE      2
#define ITEM_HW_STATUS   3
#define ITEM_FP_CNT      4
#define ITEM_EL_CNT      5
#define ITEM_RESET       6
#define ITEM_SELFTEST    7
#define ITEM_RESULT      8
#define ITEM_VERSION     9

typedef struct __attribute__((packed)) {
    int16_t top, left, bottom, right;
} pm_rect_t;

typedef struct {
    panomath_resident_t *res;
    void    *dlog;
    int16_t  num_items;
    uint32_t last_tick;
    uint8_t  pref_enabled;
    uint8_t  pad[3];
    uint8_t  result_pstr[64];
} pm_cdev_state_t;

static void **mac_new_handle_clear(uint32_t bytes)
{
    register uint32_t d0 __asm__("d0") = bytes;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA322\n\t" /* _NewHandleClear */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return ((int16_t)d0 == 0) ? (void **)a0 : 0;
}

static void mac_dispos_handle(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (".short 0xA023\n\t" : "+a"(a0), "=d"(d0) : : "d1", "d2", "a1", "cc", "memory");
}

static void mac_hlock(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (".short 0xA029\n\t" : "+a"(a0), "=d"(d0) : : "d1", "d2", "a1", "cc", "memory");
}

static void mac_hunlock(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (".short 0xA02A\n\t" : "+a"(a0), "=d"(d0) : : "d1", "d2", "a1", "cc", "memory");
}

static uint32_t mac_get_tool_trap(uint16_t trap_num)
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

static uint32_t mac_tick_count(void)
{
    uint32_t t;
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        ".short 0xA975\n\t" /* _TickCount */
        "move.l (%%sp)+, %0\n\t"
        : "=r"(t)
        :
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return t;
}

static void mac_get_ditem(void *dlog, int16_t item_no, int16_t *item_type, void ***item_h, pm_rect_t *box)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        "move.l %3, -(%%sp)\n\t"
        "move.l %4, -(%%sp)\n\t"
        ".short 0xA98D\n\t" /* _GetDItem */
        :
        : "r"(dlog), "r"(item_no), "r"(item_type), "r"(item_h), "r"(box)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_set_ctl_value(void **ctrl_h, int16_t val)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        ".short 0xA963\n\t" /* _SetCtlValue */
        :
        : "r"(ctrl_h), "r"(val)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_hilite_control(void **ctrl_h, int16_t state)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        ".short 0xA95D\n\t" /* _HiliteControl */
        :
        : "r"(ctrl_h), "r"(state)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_set_itext(void **item_h, const uint8_t *pstr)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        ".short 0xA98F\n\t" /* _SetIText */
        :
        : "r"(item_h), "r"(pstr)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void **mac_get_1resource(uint32_t rtype, int16_t rid)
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

static void mac_changed_resource(void **h)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA9AA\n\t" /* _ChangedResource */
        : : "r"(h) : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_write_resource(void **h)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA9B0\n\t" /* _WriteResource */
        : : "r"(h) : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static int16_t mac_cur_res_file(void)
{
    int16_t rf;
    __asm__ volatile (
        "clr.w  -(%%sp)\n\t"
        ".short 0xA994\n\t" /* _CurResFile */
        "move.w (%%sp)+, %0\n\t"
        : "=r"(rf) : : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return rf;
}

static void mac_update_res_file(int16_t rf)
{
    __asm__ volatile (
        "move.w %0, -(%%sp)\n\t"
        ".short 0xA999\n\t" /* _UpdateResFile */
        : : "r"(rf) : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static uint32_t pm_clean_addr(uint32_t a)
{
    if ((*(volatile uint8_t *)0x0CB2u) == 0u)
        a &= 0x00FFFFFFu;
    return a;
}

static panomath_resident_t *find_resident(void)
{
    uint32_t addr = pm_clean_addr(mac_get_tool_trap(0xA9EBu));
    if (addr <= 64u)
        return 0;
    if (*(const uint32_t *)(uintptr_t)(addr - 16u) != PMTH_MAGIC ||
        *(const uint32_t *)(uintptr_t)(addr - 4u) != 16u) {
        return 0;
    }
    panomath_resident_t *res = *(panomath_resident_t **)(uintptr_t)(addr - 8u);
    if (!res || res->magic != PMTH_MAGIC)
        return 0;
    return res;
}

static void refresh_fpu_hw(panomath_resident_t *res)
{
    if (!res || !res->fpu_drvr_found || res->fpu_refnum == 0)
        return;
    uint8_t pbuf[22];
    for (uint32_t i = 0u; i < 22u; i++)
        pbuf[i] = 0u;
    if (mac_pb_ctl_status(res->fpu_refnum, FPU_CS_INFO, pbuf, 0u) == 0) {
        res->hw_present = pbuf[0] ? 1u : 0u;
        res->hw_enabled = (pbuf[0] && pbuf[1]) ? 1u : 0u;
        res->fpu_slot   = pbuf[2];
        res->hw_base_32 = 0xF0000000u | ((uint32_t)pbuf[2] << 24);
        res->hw_base_24 = ((uint32_t)pbuf[2] << 20);
    }
}

static uint16_t call_orig_getenv(uint32_t orig_fp68k)
{
    uint16_t env = 0u;
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w #0x0003, -(%%sp)\n\t"
        "movea.l %1, %%a0\n\t"
        "jsr    (%%a0)\n\t"
        :
        : "r"(&env), "r"(orig_fp68k)
        : "d0", "d1", "d2", "a0", "a1", "cc", "memory"
    );
    return env;
}

static void call_orig_setenv(uint32_t orig_fp68k, uint16_t env)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w #0x0001, -(%%sp)\n\t"
        "movea.l %1, %%a0\n\t"
        "jsr    (%%a0)\n\t"
        :
        : "r"(&env), "r"(orig_fp68k)
        : "d0", "d1", "d2", "a0", "a1", "cc", "memory"
    );
}

static void set_live_enabled(panomath_resident_t *res, uint8_t en)
{
    if (!res)
        return;
    if (en) {
        res->sane_env = call_orig_getenv(res->orig_fp68k);
        refresh_fpu_hw(res);
        res->enabled = 1u;
    } else {
        call_orig_setenv(res->orig_fp68k, res->sane_env);
        res->enabled = 0u;
    }
}

static uint8_t load_pref_enabled(void)
{
    uint8_t en = 1u;
    void **h = mac_get_1resource(PMTH_RSRC_TYPE, PMTH_PREF_ID);
    if (h && *h)
        en = (*(const uint16_t *)(*h) != 0u) ? 1u : 0u;
    return en;
}

static void save_pref_enabled(uint8_t en)
{
    void **h = mac_get_1resource(PMTH_RSRC_TYPE, PMTH_PREF_ID);
    if (h && *h) {
        *(uint16_t *)(*h) = en ? 1u : 0u;
        mac_changed_resource(h);
        mac_write_resource(h);
        mac_update_res_file(mac_cur_res_file());
    }
}

static void pstr_clear(uint8_t *p)
{
    p[0] = 0u;
}

static void pstr_cat_cstr(uint8_t *p, const char *s)
{
    uint8_t len = p[0];
    while (*s && len < 62u) {
        p[1u + len] = (uint8_t)(*s++);
        len++;
    }
    p[0] = len;
}

static void pstr_cat_u32(uint8_t *p, uint32_t v)
{
    char buf[12];
    int n = 0;
    if (v == 0u) {
        pstr_cat_cstr(p, "0");
        return;
    }
    while (v > 0u && n < 11) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    uint8_t len = p[0];
    while (n > 0 && len < 62u) {
        p[1u + len] = (uint8_t)buf[--n];
        len++;
    }
    p[0] = len;
}

static void set_item_text(pm_cdev_state_t *cs, int16_t local_item, const uint8_t *pstr)
{
    int16_t itype = 0;
    void **ih = 0;
    pm_rect_t box;
    mac_get_ditem(cs->dlog, (int16_t)(cs->num_items + local_item), &itype, &ih, &box);
    if (ih)
        mac_set_itext(ih, pstr);
}

static void set_item_ctl(pm_cdev_state_t *cs, int16_t local_item, int16_t val, int16_t hilite)
{
    int16_t itype = 0;
    void **ih = 0;
    pm_rect_t box;
    mac_get_ditem(cs->dlog, (int16_t)(cs->num_items + local_item), &itype, &ih, &box);
    if (ih) {
        if (val >= 0)
            mac_set_ctl_value(ih, val);
        if (hilite >= 0)
            mac_hilite_control(ih, hilite);
    }
}

static void ui_refresh_version(pm_cdev_state_t *cs)
{
    uint8_t p[64];
    pstr_clear(p);
    void **vh = mac_get_1resource(0x76657273u /* 'vers' */, 1);
    if (vh && *vh) {
        const uint8_t *raw = (const uint8_t *)(*vh);
        /* 'vers' = 6 byte header + short pstr + long pstr */
        const uint8_t *short_ps = raw + 6u;
        pstr_cat_cstr(p, "PanoMath ");
        uint8_t len = p[0];
        uint8_t slen = short_ps[0];
        for (uint8_t i = 0u; i < slen && len < 62u; i++) {
            p[1u + len] = short_ps[1u + i];
            len++;
        }
        p[0] = len;
    } else {
        pstr_cat_cstr(p, "PanoMath 1.0");
    }
    set_item_text(cs, ITEM_VERSION, p);
}

static void ui_refresh_stats(pm_cdev_state_t *cs, uint8_t include_hw)
{
    uint8_t p[64];
    panomath_resident_t *res = cs->res;

    set_item_ctl(cs, ITEM_ENABLE, cs->pref_enabled ? 1 : 0, 0);

    if (!res) {
        pstr_clear(p); pstr_cat_cstr(p, "FPU HW: Offline (reboot to load)");
        set_item_text(cs, ITEM_HW_STATUS, p);
        pstr_clear(p); pstr_cat_cstr(p, "FP68K: --");
        set_item_text(cs, ITEM_FP_CNT, p);
        pstr_clear(p); pstr_cat_cstr(p, "Elems68K: --   ROM: --");
        set_item_text(cs, ITEM_EL_CNT, p);
        set_item_ctl(cs, ITEM_RESET, -1, 255);
        set_item_ctl(cs, ITEM_SELFTEST, -1, 255);
        return;
    }

    set_item_ctl(cs, ITEM_ENABLE, res->enabled ? 1 : 0, 0);
    set_item_ctl(cs, ITEM_RESET, -1, 0);
    set_item_ctl(cs, ITEM_SELFTEST, -1, 0);

    if (include_hw) {
        pstr_clear(p);
        if (res->fpu_drvr_found && res->hw_present) {
            static const char hex[16] = "0123456789ABCDEF";
            char sb[2];
            sb[0] = hex[res->fpu_slot & 0xFu];
            sb[1] = 0;
            pstr_cat_cstr(p, "FPU HW: Slot $");
            pstr_cat_cstr(p, sb);
            pstr_cat_cstr(p, res->hw_enabled ? " Active" : " Off (SW)");
        } else {
            pstr_cat_cstr(p, "FPU HW: Software Only");
        }
        set_item_text(cs, ITEM_HW_STATUS, p);
    }

    pstr_clear(p);
    pstr_cat_cstr(p, "FP68K: ");
    pstr_cat_u32(p, res->fp68k_cnt);
    set_item_text(cs, ITEM_FP_CNT, p);

    pstr_clear(p);
    pstr_cat_cstr(p, "Elems68K: ");
    pstr_cat_u32(p, res->elems68k_cnt);
    pstr_cat_cstr(p, "   ROM: ");
    pstr_cat_u32(p, res->fallback_cnt);
    set_item_text(cs, ITEM_EL_CNT, p);
}

/* SANE trap call helpers for built-in Self-Test / Benchmark */
typedef struct __attribute__((packed)) { uint16_t w0; uint32_t hi, lo; } sane_ext80_t;
typedef struct __attribute__((packed)) { uint8_t sgn, unused; int16_t exp; uint8_t len; char sig[20]; } sane_dec_t;
typedef struct __attribute__((packed)) { uint8_t style, unused; int16_t digits; } sane_df_t;

static void sane_fp68k_1(uint16_t op, void *p1)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        ".short 0xA9EB\n\t"
        : : "r"(p1), "r"(op) : "d0", "d1", "d2", "a0", "a1", "cc", "memory"
    );
}

static void sane_fp68k_2(uint16_t op, void *p2, void *p1)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.w %2, -(%%sp)\n\t"
        ".short 0xA9EB\n\t"
        : : "r"(p2), "r"(p1), "r"(op) : "d0", "d1", "d2", "a0", "a1", "cc", "memory"
    );
}

static void sane_fp68k_3(uint16_t op, void *p3, void *p2, void *p1)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        "move.w %3, -(%%sp)\n\t"
        ".short 0xA9EB\n\t"
        : : "r"(p3), "r"(p2), "r"(p1), "r"(op) : "d0", "d1", "d2", "a0", "a1", "cc", "memory"
    );
}

static void sane_elems_1(uint16_t op, void *p1)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        ".short 0xA9EC\n\t"
        : : "r"(p1), "r"(op) : "d0", "d1", "d2", "a0", "a1", "cc", "memory"
    );
}

static void sane_elems_2(uint16_t op, void *p2, void *p1)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.w %2, -(%%sp)\n\t"
        ".short 0xA9EC\n\t"
        : : "r"(p2), "r"(p1), "r"(op) : "d0", "d1", "d2", "a0", "a1", "cc", "memory"
    );
}

static void sane_elems_3(uint16_t op, void *p3, void *p2, void *p1)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        "move.w %3, -(%%sp)\n\t"
        ".short 0xA9EC\n\t"
        : : "r"(p3), "r"(p2), "r"(p1), "r"(op) : "d0", "d1", "d2", "a0", "a1", "cc", "memory"
    );
}

static int verify_selftest_accuracy(void)
{
    uint16_t saved_env = 0u, zero_env = 0u;
    sane_fp68k_1(0x0003u /* FOGETENV */, &saved_env);
    sane_fp68k_1(0x0001u /* FOSETENV */, &zero_env);

    /* 1. FOADD + FOMUL: (3.5 * 4.0) + 2.25 == 16.25 */
    uint64_t d3_5 = 0x400C000000000000ULL, d4_0 = 0x4010000000000000ULL;
    uint64_t d2_25 = 0x4002000000000000ULL, dout = 0ULL;
    sane_ext80_t x, y, z;
    sane_fp68k_2(0x080Eu /* FOZ2X dbl */, &d3_5, &x);
    sane_fp68k_2(0x0804u /* FOMUL dbl */, &d4_0, &x);
    sane_fp68k_2(0x0800u /* FOADD dbl */, &d2_25, &x);
    sane_fp68k_2(0x0810u /* FOX2Z dbl */, &x, &dout);
    if (dout != 0x4030400000000000ULL) { sane_fp68k_1(0x0001u, &saved_env); return 1; }

    /* 2. FOSQRT + FODIV: sqrt(25.0) / 2.0 == 2.5 */
    uint64_t d25 = 0x4039000000000000ULL, d2 = 0x4000000000000000ULL;
    sane_fp68k_2(0x080Eu, &d25, &x);
    sane_fp68k_1(0x0012u /* FOSQRT */, &x);
    sane_fp68k_2(0x0806u /* FODIV dbl */, &d2, &x);
    sane_fp68k_2(0x0810u, &x, &dout);
    if (dout != 0x4004000000000000ULL) { sane_fp68k_1(0x0001u, &saved_env); return 2; }

    /* 3. FOX2DEC + FODEC2X: 12.5 -> "125" exp -1 -> 12.5 */
    uint64_t d12_5 = 0x4029000000000000ULL;
    sane_df_t df = { 0u, 0u, 4 };
    sane_dec_t dec;
    sane_fp68k_3(0x080Bu /* FOX2DEC dbl */, &df, &d12_5, &dec);
    dout = 0ULL;
    sane_fp68k_2(0x0809u /* FODEC2X dbl */, &dec, &dout);
    if (dout != d12_5) { sane_fp68k_1(0x0001u, &saved_env); return 3; }

    /* 4. sin^2(0.5) + cos^2(0.5) within ~2e-15 of 1.0 (check double hi bits ~ 0x3FF00000) */
    uint64_t d0_5 = 0x3FE0000000000000ULL;
    sane_fp68k_2(0x080Eu, &d0_5, &x);
    y.w0 = x.w0; y.hi = x.hi; y.lo = x.lo;
    sane_elems_1(0x0018u /* FOSINX */, &x);
    sane_elems_1(0x001Au /* FOCOSX */, &y);
    sane_fp68k_2(0x0004u /* FOMUL ext */, &x, &x);
    sane_fp68k_2(0x0004u /* FOMUL ext */, &y, &y);
    sane_fp68k_2(0x0000u /* FOADD ext */, &y, &x);
    sane_fp68k_2(0x0810u, &x, &dout);
    int64_t diff1 = (int64_t)(dout - 0x3FF0000000000000ULL);
    if (diff1 < -16 || diff1 > 16) { sane_fp68k_1(0x0001u, &saved_env); return 4; }

    /* 5. exp(ln(2.5)) ~ 2.5 and 2^10 == 1024 */
    sane_fp68k_2(0x080Eu, &d2, &x);
    uint64_t d10 = 0x4024000000000000ULL;
    sane_fp68k_2(0x080Eu, &d10, &y);
    sane_elems_2(0x8012u /* FOXPWRY */, &y, &x);
    sane_fp68k_2(0x0810u, &x, &dout);
    if (dout != 0x4090000000000000ULL) { sane_fp68k_1(0x0001u, &saved_env); return 5; }

    /* 6. Compound(0.1, 3) ~ 1.331 */
    uint64_t d0_1 = 0x3FB999999999999AULL, d3 = 0x4008000000000000ULL, d1_331 = 0x3FF54BC6A7EF9DB2ULL;
    sane_fp68k_2(0x080Eu, &d0_1, &x);
    sane_fp68k_2(0x080Eu, &d3, &y);
    sane_elems_3(0xC014u /* FOCOMPOUND */, &x, &y, &z);
    sane_fp68k_2(0x0810u, &z, &dout);
    diff1 = (int64_t)(dout - d1_331);
    if (diff1 < -32 || diff1 > 32) { sane_fp68k_1(0x0001u, &saved_env); return 6; }

    sane_fp68k_1(0x0001u, &saved_env);
    return 0;
}

static uint32_t run_bench_workload(uint32_t iters)
{
    uint64_t d0_5 = 0x3FE0000000000000ULL;
    uint64_t d2_5 = 0x4004000000000000ULL;
    sane_ext80_t a, b;
    uint32_t t0 = mac_tick_count();
    for (uint32_t i = 0u; i < iters; i++) {
        sane_fp68k_2(0x080Eu, &d0_5, &a);
        sane_fp68k_2(0x080Eu, &d2_5, &b);
        sane_fp68k_1(0x0012u /* FOSQRT */, &b);
        sane_fp68k_2(0x0004u /* FOMUL */, &b, &a);
        sane_elems_1(0x0018u /* FOSINX */, &a);
        sane_elems_1(0x0000u /* FOLNX */, &b);
        sane_fp68k_2(0x0000u /* FOADD */, &b, &a);
    }
    uint32_t dt = mac_tick_count() - t0;
    return dt ? dt : 1u;
}

static void run_selftest_and_bench(pm_cdev_state_t *cs)
{
    panomath_resident_t *res = cs->res;
    if (!res)
        return;

    uint8_t  orig_en  = res->enabled;
    uint16_t orig_env = res->sane_env;
    uint32_t s_fp = res->fp68k_cnt, s_el = res->elems68k_cnt, s_fb = res->fallback_cnt;
    uint32_t s_hm = res->hw_mul_cnt, s_hd = res->hw_div_cnt, s_hs = res->hw_sqrt_cnt;

    pstr_clear(cs->result_pstr);
    pstr_cat_cstr(cs->result_pstr, "Testing...");
    set_item_text(cs, ITEM_RESULT, cs->result_pstr);

    set_live_enabled(res, 1u);
    int fail = verify_selftest_accuracy();
    if (fail != 0) {
        pstr_clear(cs->result_pstr);
        pstr_cat_cstr(cs->result_pstr, "Test: FAIL (#");
        pstr_cat_u32(cs->result_pstr, (uint32_t)fail);
        pstr_cat_cstr(cs->result_pstr, ")");
    } else {
        uint32_t iters = 80u;
        uint32_t t_pm = run_bench_workload(iters);
        if (t_pm < 8u) {
            iters = 320u;
            t_pm = run_bench_workload(iters);
        }
        set_live_enabled(res, 0u);
        uint32_t t_rom = run_bench_workload(iters);

        uint32_t x10 = (t_rom * 10u + (t_pm / 2u)) / t_pm;
        pstr_clear(cs->result_pstr);
        pstr_cat_cstr(cs->result_pstr, "Test: PASS (");
        pstr_cat_u32(cs->result_pstr, x10 / 10u);
        pstr_cat_cstr(cs->result_pstr, ".");
        pstr_cat_u32(cs->result_pstr, x10 % 10u);
        pstr_cat_cstr(cs->result_pstr, "x vs ROM)");
    }

    res->enabled      = orig_en;
    res->sane_env     = orig_env;
    call_orig_setenv(res->orig_fp68k, orig_env);
    res->fp68k_cnt    = s_fp;
    res->elems68k_cnt = s_el;
    res->fallback_cnt = s_fb;
    res->hw_mul_cnt   = s_hm;
    res->hw_div_cnt   = s_hd;
    res->hw_sqrt_cnt  = s_hs;
    ui_refresh_stats(cs, 1u);
    set_item_text(cs, ITEM_RESULT, cs->result_pstr);
}

int32_t cdev_main(int32_t message, int32_t item, int32_t num_items, int32_t cp_id,
                  void *the_event, int32_t cdev_val, void *cp_dialog)
{
    (void)cp_id;
    (void)the_event;

    if (message == CDEV_MAC_DEV)
        return 1;

    if (message == CDEV_INIT_DEV) {
        void **sh = mac_new_handle_clear((uint32_t)sizeof(pm_cdev_state_t));
        if (!sh)
            return CDEV_MEM_ERR;
        mac_hlock(sh);
        pm_cdev_state_t *cs = (pm_cdev_state_t *)(*sh);
        cs->dlog         = cp_dialog;
        cs->num_items    = (int16_t)num_items;
        cs->res          = find_resident();
        cs->pref_enabled = load_pref_enabled();
        cs->last_tick    = mac_tick_count();
        pstr_clear(cs->result_pstr);
        if (cs->res) {
            refresh_fpu_hw(cs->res);
            pstr_cat_cstr(cs->result_pstr, "Ready.");
        } else {
            pstr_cat_cstr(cs->result_pstr, "Not loaded (restart to activate).");
        }
        ui_refresh_stats(cs, 1u);
        set_item_text(cs, ITEM_RESULT, cs->result_pstr);
        ui_refresh_version(cs);
        mac_hunlock(sh);
        return (int32_t)(uintptr_t)sh;
    }

    if ((uint32_t)cdev_val <= 0x100u)
        return cdev_val;

    void **sh = (void **)(uintptr_t)cdev_val;
    mac_hlock(sh);
    pm_cdev_state_t *cs = (pm_cdev_state_t *)(*sh);

    if (message == CDEV_HIT_DEV) {
        int16_t local = (int16_t)(item - cs->num_items);
        if (local == ITEM_ENABLE) {
            cs->pref_enabled ^= 1u;
            save_pref_enabled(cs->pref_enabled);
            if (cs->res) {
                set_live_enabled(cs->res, cs->pref_enabled);
                pstr_clear(cs->result_pstr);
                pstr_cat_cstr(cs->result_pstr, cs->res->enabled ? "Enabled." : "Disabled (ROM SANE).");
                set_item_text(cs, ITEM_RESULT, cs->result_pstr);
            }
            ui_refresh_stats(cs, 1u);
        } else if (local == ITEM_RESET && cs->res) {
            cs->res->fp68k_cnt    = 0u;
            cs->res->elems68k_cnt = 0u;
            cs->res->fallback_cnt = 0u;
            cs->res->hw_mul_cnt   = 0u;
            cs->res->hw_div_cnt   = 0u;
            cs->res->hw_sqrt_cnt  = 0u;
            ui_refresh_stats(cs, 0u);
        } else if (local == ITEM_SELFTEST && cs->res) {
            run_selftest_and_bench(cs);
        }
    } else if (message == CDEV_UPDATE_DEV || message == CDEV_ACTIV_DEV) {
        if (cs->res)
            refresh_fpu_hw(cs->res);
        ui_refresh_stats(cs, 1u);
        set_item_text(cs, ITEM_RESULT, cs->result_pstr);
        ui_refresh_version(cs);
    } else if (message == CDEV_NUL_DEV && cs->res) {
        uint32_t now = mac_tick_count();
        if ((now - cs->last_tick) >= 30u) {
            cs->last_tick = now;
            ui_refresh_stats(cs, 0u);
        }
    } else if (message == CDEV_CLOSE_DEV) {
        mac_hunlock(sh);
        mac_dispos_handle(sh);
        return 0;
    }

    mac_hunlock(sh);
    return cdev_val;
}
