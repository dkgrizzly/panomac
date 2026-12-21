/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared PanoMac Display & PRAM UI implementation for 'cdev' and Standalone App */

#include "panomac_ui.h"

static int16_t mac_pb_open(const uint8_t *pname, int16_t *ref_out)
{
    uint8_t pb[52];
    for (uint32_t i = 0u; i < 52u; i++)
        pb[i] = 0u;
    *(const uint8_t **)(pb + 18u) = pname;
    pb[27] = 0u; /* fsCurPerm */
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)pb;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA000\n\t" /* _Open */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    if ((int16_t)d0 == 0 && ref_out)
        *ref_out = *(int16_t *)(pb + 24u);
    return (int16_t)d0;
}

static int16_t mac_pb_ctl_status(int16_t ref_num, uint16_t cs, uint8_t *param22, uint8_t is_ctl)
{
    uint8_t pb[52];
    for (uint32_t i = 0u; i < 52u; i++)
        pb[i] = 0u;
    *(int16_t *)(pb + 24u)  = ref_num;
    *(uint16_t *)(pb + 26u) = cs;
    if (param22) {
        for (uint32_t i = 0u; i < 22u; i++)
            pb[28u + i] = param22[i];
    }
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)pb;
    register uint32_t d0 __asm__("d0");
    if (is_ctl) {
        __asm__ volatile (
            ".short 0xA004\n\t" /* _Control */
            : "+a"(a0), "=d"(d0)
            :
            : "d1", "d2", "a1", "cc", "memory"
        );
    } else {
        __asm__ volatile (
            ".short 0xA005\n\t" /* _Status */
            : "+a"(a0), "=d"(d0)
            :
            : "d1", "d2", "a1", "cc", "memory"
        );
    }
    if (param22) {
        for (uint32_t i = 0u; i < 22u; i++)
            param22[i] = pb[28u + i];
    }
    return (int16_t)d0;
}

static void mac_get_port(void **port_out)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA874\n\t" /* _GetPort */
        :
        : "r"(port_out)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_set_port(void *port)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA873\n\t" /* _SetPort */
        :
        : "r"(port)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_global_to_local(mac_point_t *pt)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA871\n\t" /* _GlobalToLocal */
        :
        : "r"(pt)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_pen_normal(void)
{
    __asm__ volatile (".short 0xA89E\n\t" : : : "d0", "d1", "d2", "a0", "a1", "memory");
}

static void mac_frame_rect(const mac_rect_t *r)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA8A1\n\t" /* _FrameRect */
        :
        : "r"(r)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_get_ditem(void *dlog, int16_t item_no, int16_t *item_type, void ***item_h, mac_rect_t *box)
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

static void mac_set_ditem(void *dlog, int16_t item_no, int16_t item_type, void **item_h, const mac_rect_t *box)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        "move.w %2, -(%%sp)\n\t"
        "move.l %3, -(%%sp)\n\t"
        "move.l %4, -(%%sp)\n\t"
        ".short 0xA98E\n\t" /* _SetDItem */
        :
        : "r"(dlog), "r"(item_no), "r"(item_type), "r"(item_h), "r"(box)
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

static void **mac_lnew(const mac_rect_t *rview, const mac_rect_t *bounds,
                       uint32_t csize, void *win, uint8_t draw_it, uint8_t scroll_v)
{
    void **res;
    uint16_t b_draw = draw_it ? 0x0100u : 0x0000u;
    uint16_t b_vscr = scroll_v ? 0x0100u : 0x0000u;
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        "move.l %3, -(%%sp)\n\t"
        "clr.w  -(%%sp)\n\t"         /* theProc = 0 */
        "move.l %4, -(%%sp)\n\t"
        "move.w %5, -(%%sp)\n\t"     /* drawIt */
        "clr.w  -(%%sp)\n\t"         /* hasGrow = false */
        "clr.w  -(%%sp)\n\t"         /* scrollHoriz = false */
        "move.w %6, -(%%sp)\n\t"     /* scrollVert */
        "move.w #0x0044, -(%%sp)\n\t"
        ".short 0xA9E7\n\t"          /* _Pack0 LNew */
        "move.l (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(rview), "r"(bounds), "r"(csize), "r"(win), "r"(b_draw), "r"(b_vscr)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return res;
}

static void mac_ldispose(void **list_h)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w #0x0028, -(%%sp)\n\t"
        ".short 0xA9E7\n\t" /* _Pack0 LDispose */
        :
        : "r"(list_h)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static int16_t mac_ladd_row(int16_t count, int16_t row_num, void **list_h)
{
    int16_t res;
    __asm__ volatile (
        "clr.w  -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        "move.w %2, -(%%sp)\n\t"
        "move.l %3, -(%%sp)\n\t"
        "move.w #0x0008, -(%%sp)\n\t"
        ".short 0xA9E7\n\t" /* _Pack0 LAddRow */
        "move.w (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(count), "r"(row_num), "r"(list_h)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return res;
}

static void mac_lset_cell(const void *data, int16_t len, uint32_t cell, void **list_h)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        "move.l %3, -(%%sp)\n\t"
        "move.w #0x0058, -(%%sp)\n\t"
        ".short 0xA9E7\n\t" /* _Pack0 LSetCell */
        :
        : "r"(data), "r"(len), "r"(cell), "r"(list_h)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_lset_select(uint8_t set_it, uint32_t cell, void **list_h)
{
    uint16_t b = set_it ? 0x0100u : 0x0000u;
    __asm__ volatile (
        "move.w %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        "move.w #0x005C, -(%%sp)\n\t"
        ".short 0xA9E7\n\t" /* _Pack0 LSetSelect */
        :
        : "r"(b), "r"(cell), "r"(list_h)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static uint8_t mac_lget_select(uint8_t next, uint32_t *cell, void **list_h)
{
    uint16_t b = next ? 0x0100u : 0x0000u;
    uint16_t res;
    __asm__ volatile (
        "clr.w  -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        "move.l %3, -(%%sp)\n\t"
        "move.w #0x003C, -(%%sp)\n\t"
        ".short 0xA9E7\n\t" /* _Pack0 LGetSelect */
        "move.w (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(b), "r"(cell), "r"(list_h)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return ((res >> 8) != 0u) ? 1u : 0u;
}

static void mac_lclick(uint32_t pt, int16_t mods, void **list_h)
{
    __asm__ volatile (
        "clr.w  -(%%sp)\n\t"
        "move.l %0, -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        "move.w #0x0018, -(%%sp)\n\t"
        ".short 0xA9E7\n\t" /* _Pack0 LClick */
        "addq.l #2, %%sp\n\t"
        :
        : "r"(pt), "r"(mods), "r"(list_h)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_lupdate(void *rgn_h, void **list_h)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.w #0x0064, -(%%sp)\n\t"
        ".short 0xA9E7\n\t" /* _Pack0 LUpdate */
        :
        : "r"(rgn_h), "r"(list_h)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_lactivate(uint8_t act, void **list_h)
{
    uint16_t b = act ? 0x0100u : 0x0000u;
    __asm__ volatile (
        "move.w %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.w #0x0000, -(%%sp)\n\t"
        ".short 0xA9E7\n\t" /* _Pack0 LActivate */
        :
        : "r"(b), "r"(list_h)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static inline void mac_shutdown(uint16_t selector)
{
    __asm__ volatile (
        "move.w %0, -(%%sp)\n\t"
        ".short 0xA895\n\t" /* _ShutDown */
        :
        : "r"(selector)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void set_item_cstr(void *dlog, int16_t item_no, const char *s)
{
    uint8_t p[64];
    uint32_t n = 0u;
    while (s[n] != '\0' && n < 63u) {
        p[n + 1u] = (uint8_t)s[n];
        n++;
    }
    p[0] = (uint8_t)n;

    int16_t itype = 0;
    void **ih = 0;
    mac_rect_t box;
    mac_get_ditem(dlog, item_no, &itype, &ih, &box);
    if (ih)
        mac_set_itext(ih, p);
}

static void set_status_cstr(const pcd_state_t *st, const char *s)
{
    set_item_cstr(st->dlog, (int16_t)(st->num_items + ITEM_STATUS), s);
}

static void disable_ditem(void *dlog, int16_t item_no, uint8_t is_ctrl)
{
    int16_t itype = 0;
    void **ih = 0;
    mac_rect_t box;
    mac_get_ditem(dlog, item_no, &itype, &ih, &box);
    if (is_ctrl && ih)
        mac_hilite_control(ih, 255);
    mac_set_ditem(dlog, item_no, (int16_t)(itype | 0x80), ih, &box);
}

static void update_idle_status(const pcd_state_t *st)
{
    if (!st->detected) {
        set_status_cstr(st, "PanoMac not detected.");
        return;
    }
    if (!st->flash_ok) {
        set_status_cstr(st, "No 4MB SPI flash found.");
        return;
    }
    if (st->saved_sense != st->active_sense) {
        set_status_cstr(st, "Saved! Click Restart Now.");
    } else if (st->pram_dirty) {
        set_status_cstr(st, "PRAM has unsaved changes.");
    } else if (st->active_sense == 2u) {
        set_status_cstr(st, "Active: 512x384 (2x)");
    } else {
        set_status_cstr(st, "Active: 640x480");
    }
}

static int query_driver_cfg(int16_t ref_num, uint8_t *active, uint8_t *saved,
                            uint8_t *dirty, uint8_t *flash_ok)
{
    uint8_t p[22];
    for (uint32_t i = 0u; i < 22u; i++)
        p[i] = 0u;
    if (mac_pb_ctl_status(ref_num, PANOMAC_CS_GET_CFG, p, 0u) != 0)
        return -1;
    if (*(uint32_t *)p != PMCF_MAGIC)
        return -1;
    if (active)   *active   = p[4];
    if (saved)    *saved    = p[5];
    if (dirty)    *dirty    = p[6];
    if (flash_ok) *flash_ok = p[7];
    return 0;
}

void pm_ui_init(pcd_state_t *st, void *dlog, int16_t num_items)
{
    static const uint8_t drv_name[10] = {
        9, '.', 'P', 'a', 'n', 'o', 'U', 'S', 'B', '9'
    };

    st->ref_num      = 0;
    st->num_items    = num_items;
    st->dlog         = dlog;
    st->list_h       = 0;
    st->detected     = 0u;
    st->active_sense = 6u;
    st->saved_sense  = 6u;
    st->pram_dirty   = 0u;
    st->flash_ok     = 0u;
    st->sel_row      = -1;

    int16_t ref = 0;
    if (mac_pb_open(drv_name, &ref) == 0 &&
        query_driver_cfg(ref, &st->active_sense, &st->saved_sense,
                         &st->pram_dirty, &st->flash_ok) == 0) {
        st->ref_num  = ref;
        st->detected = 1u;
        st->sel_row  = (st->saved_sense == 2u) ? 1 : 0;
    }

    int16_t itype = 0;
    void **ih = 0;
    mac_rect_t box;
    mac_get_ditem(dlog, (int16_t)(num_items + ITEM_LISTBOX), &itype, &ih, &box);

    mac_rect_t rview;
    rview.top    = (int16_t)(box.top + 1);
    rview.left   = (int16_t)(box.left + 1);
    rview.bottom = (int16_t)(box.bottom - 1);
    rview.right  = (int16_t)(box.right - 16);

    mac_rect_t bounds = { 0, 0, 0, 1 };
    int16_t cell_w = (int16_t)(rview.right - rview.left);
    uint32_t csize = (16u << 16) | (uint16_t)cell_w;

    void *save_port = 0;
    mac_get_port(&save_port);
    mac_set_port(dlog);

    st->list_h = mac_lnew(&rview, &bounds, csize, dlog, 1u, 1u);
    if (st->list_h) {
        static const char r0[] = "640 x 480 (13\" RGB)";
        static const char r1[] = "512 x 384 (12\" RGB, 2x)";
        (void)mac_ladd_row(2, 0, st->list_h);
        mac_lset_cell(r0, (int16_t)(sizeof(r0) - 1u), 0x00000000u, st->list_h);
        mac_lset_cell(r1, (int16_t)(sizeof(r1) - 1u), 0x00010000u, st->list_h);
        if (st->detected) {
            mac_lset_select(1u, ((uint32_t)(uint16_t)st->sel_row) << 16, st->list_h);
        } else {
            mac_lactivate(0u, st->list_h);
        }
    }

    if (!st->detected) {
        disable_ditem(dlog, (int16_t)(num_items + ITEM_LISTBOX), 0u);
        disable_ditem(dlog, (int16_t)(num_items + ITEM_SAVE_PRAM), 1u);
        disable_ditem(dlog, (int16_t)(num_items + ITEM_RESTART), 1u);
        set_item_cstr(dlog, (int16_t)(num_items + ITEM_HINT), "");
    }

    update_idle_status(st);
    mac_set_port(save_port);
}

void pm_ui_hit(pcd_state_t *st, int16_t local_item, const void *the_event)
{
    if (!st->detected)
        return;

    void *save_port = 0;
    mac_get_port(&save_port);
    mac_set_port(st->dlog);

    if (local_item == ITEM_LISTBOX && st->list_h && the_event) {
        const uint8_t *ev = (const uint8_t *)the_event;
        mac_point_t pt = *(const mac_point_t *)(ev + 10u);
        int16_t mods   = *(const int16_t *)(ev + 14u);
        mac_global_to_local(&pt);
        uint32_t pt32 = ((uint32_t)(uint16_t)pt.v << 16) | (uint16_t)pt.h;
        mac_lclick(pt32, mods, st->list_h);

        uint32_t cell = 0u;
        int16_t new_row = st->sel_row;
        if (mac_lget_select(1u, &cell, st->list_h)) {
            int16_t r0 = (int16_t)(cell >> 16);
            uint32_t c2 = 0x00010000u;
            if (r0 == 0 && mac_lget_select(0u, &c2, st->list_h)) {
                new_row = (st->sel_row == 0) ? 1 : 0;
            } else {
                new_row = (r0 == 1) ? 1 : 0;
            }
        }
        for (int16_t r = 0; r < 2; r++)
            mac_lset_select((r == new_row) ? 1u : 0u, ((uint32_t)(uint16_t)r) << 16, st->list_h);

        if (new_row != st->sel_row) {
            uint8_t want_sense = (new_row == 1) ? 2u : 6u;
            uint8_t p[22];
            for (uint32_t i = 0u; i < 22u; i++)
                p[i] = 0u;
            p[0] = want_sense;
            st->sel_row = new_row;
            if (mac_pb_ctl_status(st->ref_num, PANOMAC_CS_SET_SENSE, p, 1u) == 0) {
                st->saved_sense = want_sense;
                st->pram_dirty  = 0u;
                update_idle_status(st);
            } else {
                set_status_cstr(st, "SPI flash write error!");
            }
        }
    } else if (local_item == ITEM_SAVE_PRAM) {
        if (mac_pb_ctl_status(st->ref_num, PANOMAC_CS_SAVE_PRAM, 0, 1u) == 0) {
            st->pram_dirty = 0u;
            set_status_cstr(st, "PRAM saved to SPI flash.");
        } else {
            set_status_cstr(st, "Flash save failed!");
        }
    } else if (local_item == ITEM_RESTART) {
        mac_set_port(save_port);
        mac_shutdown(SD_RESTART);
        return;
    }

    mac_set_port(save_port);
}

void pm_ui_update(pcd_state_t *st)
{
    void *save_port = 0;
    mac_get_port(&save_port);
    mac_set_port(st->dlog);

    int16_t itype = 0;
    void **ih = 0;
    mac_rect_t box;
    mac_get_ditem(st->dlog, (int16_t)(st->num_items + ITEM_LISTBOX), &itype, &ih, &box);
    mac_pen_normal();
    mac_frame_rect(&box);
    if (st->list_h) {
        void *vis_rgn = *(void **)((uint8_t *)st->dlog + 24u);
        mac_lupdate(vis_rgn, st->list_h);
    }

    mac_set_port(save_port);
}

void pm_ui_activate(pcd_state_t *st, uint8_t active)
{
    if (!st->list_h)
        return;
    void *save_port = 0;
    mac_get_port(&save_port);
    mac_set_port(st->dlog);
    mac_lactivate((active && st->detected) ? 1u : 0u, st->list_h);
    mac_set_port(save_port);
}

void pm_ui_close(pcd_state_t *st)
{
    if (st->list_h) {
        mac_ldispose(st->list_h);
        st->list_h = 0;
    }
}
