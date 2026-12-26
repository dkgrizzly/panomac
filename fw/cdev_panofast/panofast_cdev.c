/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Classic Mac OS Control Panel ('cdev' -4064) for PanoFast I/O Accelerator */

#include "panofast_state.h"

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

/* Local DITL item indices (relative to num_items) */
#define ITEM_TITLE       1
#define ITEM_BM_EN       2
#define ITEM_WNE_EN      3
#define ITEM_STATUS      4
#define ITEM_BM_CNT      5
#define ITEM_WNE_CNT     6
#define ITEM_RESET       7
#define ITEM_SELFTEST    8
#define ITEM_RESULT      9
#define ITEM_VERSION     10

typedef struct __attribute__((packed)) {
    int16_t top, left, bottom, right;
} pf_rect_t;

typedef struct {
    panofast_resident_t *res;
    void    *dlog;
    int16_t  num_items;
    uint32_t last_tick;
    uint8_t  pref_bm;
    uint8_t  pref_wne;
    uint8_t  pad[2];
    uint8_t  result_pstr[64];
} pf_cdev_state_t;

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

static void *mac_new_ptr(uint32_t bytes)
{
    register uint32_t d0 __asm__("d0") = bytes;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (".short 0xA11E\n\t" /* _NewPtr */ : "=a"(a0), "+d"(d0) : : "d1", "d2", "a1", "cc", "memory");
    return ((int16_t)d0 == 0) ? (void *)a0 : 0;
}

static void mac_dispos_ptr(void *p)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)p;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (".short 0xA01F\n\t" /* _DisposPtr */ : "+a"(a0), "=d"(d0) : : "d1", "d2", "a1", "cc", "memory");
}

static int32_t mac_get_handle_size(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register int32_t  d0 __asm__("d0");
    __asm__ volatile (".short 0xA025\n\t" : "+a"(a0), "=d"(d0) : : "d1", "d2", "a1", "cc", "memory");
    return d0;
}

static uint32_t mac_get_os_trap(uint16_t trap_num)
{
    register uint32_t d0 __asm__("d0") = trap_num;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA346\n\t" /* _GetOSTrapAddress */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return a0;
}

static void mac_block_move(const void *src, void *dst, uint32_t bytes)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)src;
    register uint32_t a1 __asm__("a1") = (uint32_t)(uintptr_t)dst;
    register uint32_t d0 __asm__("d0") = bytes;
    __asm__ volatile (
        ".short 0xA02E\n\t" /* _BlockMove */
        : "+a"(a0), "+a"(a1), "+d"(d0)
        :
        : "d1", "d2", "cc", "memory"
    );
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

static inline uint32_t pf_time_us(void)
{
    uint32_t base = (*(volatile uint8_t *)0x0CB2u) ? 0x50FF0000u : 0x00FF0000u;
    return *(volatile uint32_t *)(uintptr_t)(base + 0x1Cu);
}

static void mac_get_ditem(void *dlog, int16_t item_no, int16_t *item_type, void ***item_h, pf_rect_t *box)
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

static void pstr_clear(uint8_t *p)
{
    p[0] = 0u;
}

static void pstr_cat_ch(uint8_t *p, uint8_t ch)
{
    if (p[0] < 62u) {
        p[0]++;
        p[p[0]] = ch;
    }
}

static void pstr_cat_cstr(uint8_t *p, const char *s)
{
    while (*s)
        pstr_cat_ch(p, (uint8_t)*s++);
}

static void pstr_cat_u32(uint8_t *p, uint32_t v)
{
    char buf[12];
    int i = 0;
    if (v == 0u) {
        pstr_cat_ch(p, '0');
        return;
    }
    while (v > 0u && i < 12) {
        buf[i++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (i > 0)
        pstr_cat_ch(p, (uint8_t)buf[--i]);
}

static void set_item_text(pf_cdev_state_t *cs, int16_t local_item, const uint8_t *pstr)
{
    int16_t itype = 0;
    void **ih = 0;
    pf_rect_t box;
    mac_get_ditem(cs->dlog, (int16_t)(cs->num_items + local_item), &itype, &ih, &box);
    if (ih)
        mac_set_itext(ih, pstr);
}

static void set_item_ctl(pf_cdev_state_t *cs, int16_t local_item, int16_t val, int16_t hilite)
{
    int16_t itype = 0;
    void **ih = 0;
    pf_rect_t box;
    mac_get_ditem(cs->dlog, (int16_t)(cs->num_items + local_item), &itype, &ih, &box);
    if (ih) {
        mac_set_ctl_value(ih, val);
        mac_hilite_control(ih, hilite);
    }
}

static panofast_resident_t *find_resident(void)
{
    uint32_t addr = mac_get_os_trap(0xA02Eu);
    if ((*(volatile uint8_t *)0x0CB2u) == 0u)
        addr &= 0x00FFFFFFu;
    if (addr <= 64u)
        return 0;
    if (*(const uint32_t *)(uintptr_t)(addr - 32u) != PNFS_MAGIC ||
        *(const uint32_t *)(uintptr_t)(addr - 28u) != 32u) {
        return 0;
    }
    panofast_resident_t *res = *(panofast_resident_t **)(uintptr_t)(addr - 24u);
    if (!res || res->magic != PNFS_MAGIC)
        return 0;
    return res;
}

static void load_prefs(uint8_t *bm_en, uint8_t *wne_en)
{
    *bm_en = 1u;
    *wne_en = 1u;
    void **h = mac_get_1resource(PNFS_RSRC_TYPE, PNFS_PREF_ID);
    if (h) {
        if (mac_get_handle_size(h) >= 2) {
            const uint8_t *pb = (const uint8_t *)(*h);
            *bm_en  = pb[0] ? 1u : 0u;
            *wne_en = pb[1] ? 1u : 0u;
        }
    }
}

static void save_prefs(uint8_t bm_en, uint8_t wne_en)
{
    void **h = mac_get_1resource(PNFS_RSRC_TYPE, PNFS_PREF_ID);
    if (h && mac_get_handle_size(h) >= 2) {
        uint8_t *pb = (uint8_t *)(*h);
        pb[0] = bm_en ? 1u : 0u;
        pb[1] = wne_en ? 1u : 0u;
        mac_changed_resource(h);
        mac_write_resource(h);
        mac_update_res_file(mac_cur_res_file());
    }
}

static void ui_refresh_version(pf_cdev_state_t *cs)
{
    uint8_t pstr[64];
    pstr_clear(pstr);
    void **vh = mac_get_1resource(0x76657273u /* 'vers' */, 1);
    if (vh) {
        int32_t sz = mac_get_handle_size(vh);
        if (sz > 8) {
            const uint8_t *vp = (const uint8_t *)(*vh);
            uint8_t slen = vp[6];
            if (7 + slen < sz) {
                const uint8_t *lstr = vp + 7 + slen;
                uint8_t llen = lstr[0];
                if (llen > 60u)
                    llen = 60u;
                for (uint8_t i = 0u; i < llen; i++)
                    pstr_cat_ch(pstr, lstr[1u + i]);
            }
        }
    }
    if (pstr[0] == 0u)
        pstr_cat_cstr(pstr, "PanoFast 1.0");
    set_item_text(cs, ITEM_VERSION, pstr);
}

static void ui_refresh_stats(pf_cdev_state_t *cs, uint8_t full)
{
    uint8_t pstr[64];
    if (full) {
        int16_t hilite = cs->res ? 0 : 255;
        set_item_ctl(cs, ITEM_BM_EN,  cs->res ? (cs->res->enabled ? 1 : 0) : (cs->pref_bm ? 1 : 0), 0);
        set_item_ctl(cs, ITEM_WNE_EN, cs->res ? (cs->res->wne_opt ? 1 : 0) : (cs->pref_wne ? 1 : 0), 0);
        set_item_ctl(cs, ITEM_RESET,    0, hilite);
        set_item_ctl(cs, ITEM_SELFTEST, 0, hilite);

        pstr_clear(pstr);
        if (cs->res)
            pstr_cat_cstr(pstr, "Status: Active (PanoMac)");
        else
            pstr_cat_cstr(pstr, "Status: Not loaded (restart)");
        set_item_text(cs, ITEM_STATUS, pstr);
    }

    pstr_clear(pstr);
    pstr_cat_cstr(pstr, "BlockMove: ");
    pstr_cat_u32(pstr, cs->res ? cs->res->bm_calls : 0u);
    set_item_text(cs, ITEM_BM_CNT, pstr);

    pstr_clear(pstr);
    pstr_cat_cstr(pstr, "WNE Saved: ");
    pstr_cat_u32(pstr, cs->res ? cs->res->wne_fast : 0u);
    set_item_text(cs, ITEM_WNE_CNT, pstr);
}

static void fill_pat(uint8_t *p, uint32_t n, uint8_t seed)
{
    uint8_t v = seed;
    for (uint32_t i = 0u; i < n; i++) {
        p[i] = v;
        v = (uint8_t)(v + 37u);
    }
}

static int verify_blockmove_correctness(uint8_t *a, uint8_t *b)
{
    /* 1. Disjoint odd/even aligned copy */
    fill_pat(a, 512u, 0x13u);
    fill_pat(b, 512u, 0xA5u);
    mac_block_move(a + 1u, b + 3u, 411u);
    for (uint32_t i = 0u; i < 411u; i++) {
        if (b[3u + i] != a[1u + i])
            return 1;
    }

    /* 2. Forward overlap (dst > src) */
    fill_pat(a, 512u, 0x5Bu);
    fill_pat(b, 512u, 0x5Bu);
    mac_block_move(a + 16u, a + 19u, 257u);
    for (uint32_t i = 0u; i < 257u; i++) {
        if (a[19u + i] != b[16u + i])
            return 2;
    }

    /* 3. Backward overlap (dst < src) */
    fill_pat(a, 512u, 0x91u);
    fill_pat(b, 512u, 0x91u);
    mac_block_move(a + 37u, a + 12u, 301u);
    for (uint32_t i = 0u; i < 301u; i++) {
        if (a[12u + i] != b[37u + i])
            return 3;
    }

    /* 4. Disjoint opposite-parity copy (TG68K unaligned movem safety) */
    fill_pat(a, 512u, 0x3Du);
    fill_pat(b, 512u, 0xC2u);
    mac_block_move(a + 0u, b + 1u, 411u);
    for (uint32_t i = 0u; i < 411u; i++) {
        if (b[1u + i] != a[i])
            return 4;
    }
    return 0;
}

static void run_selftest_and_bench(pf_cdev_state_t *cs)
{
    panofast_resident_t *res = cs->res;
    if (!res)
        return;

    const uint32_t buf_sz = 65536u;
    uint8_t *src = (uint8_t *)mac_new_ptr(buf_sz);
    uint8_t *dst = (uint8_t *)mac_new_ptr(buf_sz);
    if (!src || !dst) {
        if (src) mac_dispos_ptr(src);
        if (dst) mac_dispos_ptr(dst);
        pstr_clear(cs->result_pstr);
        pstr_cat_cstr(cs->result_pstr, "Test: Low memory");
        set_item_text(cs, ITEM_RESULT, cs->result_pstr);
        return;
    }

    uint8_t  orig_en  = res->enabled;
    uint32_t orig_cnt = res->bm_calls;

    pstr_clear(cs->result_pstr);
    pstr_cat_cstr(cs->result_pstr, "Testing...");
    set_item_text(cs, ITEM_RESULT, cs->result_pstr);

    res->enabled = 1u;
    int fail = verify_blockmove_correctness(src, dst);
    if (fail != 0) {
        pstr_clear(cs->result_pstr);
        pstr_cat_cstr(cs->result_pstr, "Test: FAIL (#");
        pstr_cat_u32(cs->result_pstr, (uint32_t)fail);
        pstr_cat_cstr(cs->result_pstr, ")");
    } else {
        uint32_t t0 = pf_time_us();
        for (uint32_t i = 0u; i < 8u; i++)
            mac_block_move(src, dst, buf_sz);
        uint32_t t_fast = pf_time_us() - t0;

        res->enabled = 0u;
        t0 = pf_time_us();
        for (uint32_t i = 0u; i < 8u; i++)
            mac_block_move(src, dst, buf_sz);
        uint32_t t_rom = pf_time_us() - t0;

        if (t_fast == 0u)
            t_fast = 1u;
        uint32_t x10 = (t_rom * 10u + (t_fast / 2u)) / t_fast;
        pstr_clear(cs->result_pstr);
        pstr_cat_cstr(cs->result_pstr, "Test: PASS (");
        pstr_cat_u32(cs->result_pstr, x10 / 10u);
        pstr_cat_ch(cs->result_pstr, '.');
        pstr_cat_u32(cs->result_pstr, x10 % 10u);
        pstr_cat_cstr(cs->result_pstr, "x vs ROM)");
    }

    res->enabled  = orig_en;
    res->bm_calls = orig_cnt;
    mac_dispos_ptr(dst);
    mac_dispos_ptr(src);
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
        void **sh = mac_new_handle_clear((uint32_t)sizeof(pf_cdev_state_t));
        if (!sh)
            return CDEV_MEM_ERR;
        mac_hlock(sh);
        pf_cdev_state_t *cs = (pf_cdev_state_t *)(*sh);
        cs->dlog      = cp_dialog;
        cs->num_items = (int16_t)num_items;
        cs->res       = find_resident();
        load_prefs(&cs->pref_bm, &cs->pref_wne);
        cs->last_tick = mac_tick_count();
        pstr_clear(cs->result_pstr);
        pstr_cat_cstr(cs->result_pstr, cs->res ? "Ready." : "Restart to activate PanoFast.");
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
    pf_cdev_state_t *cs = (pf_cdev_state_t *)(*sh);

    if (message == CDEV_HIT_DEV) {
        int16_t local = (int16_t)(item - cs->num_items);
        if (local == ITEM_BM_EN) {
            cs->pref_bm ^= 1u;
            if (cs->res)
                cs->res->enabled = cs->pref_bm;
            save_prefs(cs->pref_bm, cs->pref_wne);
            pstr_clear(cs->result_pstr);
            pstr_cat_cstr(cs->result_pstr, cs->pref_bm ? "Fast _BlockMove ON." : "ROM _BlockMove.");
            set_item_text(cs, ITEM_RESULT, cs->result_pstr);
            ui_refresh_stats(cs, 1u);
        } else if (local == ITEM_WNE_EN) {
            cs->pref_wne ^= 1u;
            if (cs->res)
                cs->res->wne_opt = cs->pref_wne;
            save_prefs(cs->pref_bm, cs->pref_wne);
            pstr_clear(cs->result_pstr);
            pstr_cat_cstr(cs->result_pstr, cs->pref_wne ? "Copy WNE coalescing ON." : "Copy WNE coalescing OFF.");
            set_item_text(cs, ITEM_RESULT, cs->result_pstr);
            ui_refresh_stats(cs, 1u);
        } else if (local == ITEM_RESET && cs->res) {
            cs->res->bm_calls = 0u;
            cs->res->wne_fast = 0u;
            ui_refresh_stats(cs, 0u);
        } else if (local == ITEM_SELFTEST && cs->res) {
            run_selftest_and_bench(cs);
        }
    } else if (message == CDEV_UPDATE_DEV || message == CDEV_ACTIV_DEV) {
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
