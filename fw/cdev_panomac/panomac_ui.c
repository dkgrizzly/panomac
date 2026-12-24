/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared PanoMac Display, PRAM & RAM Disk UI for 'cdev' and Standalone App */

#include "panomac_ui.h"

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

static void set_hint_cstr(const pcd_state_t *st, const char *s)
{
    set_item_cstr(st->dlog, (int16_t)(st->num_items + ITEM_HINT), s);
}

static void set_ditem_enabled(void *dlog, int16_t item_no, uint8_t is_ctrl, uint8_t enabled)
{
    int16_t itype = 0;
    void **ih = 0;
    mac_rect_t box;
    mac_get_ditem(dlog, item_no, &itype, &ih, &box);
    if (is_ctrl && ih)
        mac_hilite_control(ih, enabled ? 0 : 255);
    int16_t new_type = enabled ? (int16_t)(itype & ~0x80) : (int16_t)(itype | 0x80);
    mac_set_ditem(dlog, item_no, new_type, ih, &box);
}

static int16_t mode_to_row(uint8_t mode)
{
    switch (mode) {
    case 2u:  return 1;
    case 12u: return 2;
    case 10u: return 3;
    case 11u: return 4;
    default:  return 0;
    }
}

static uint8_t row_to_mode(int16_t row)
{
    switch (row) {
    case 1:  return 2u;
    case 2:  return 12u;
    case 3:  return 10u;
    case 4:  return 11u;
    default: return 6u;
    }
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
    } else if (st->active_sense == 12u) {
        set_status_cstr(st, "Active: 512x384 (Slot C 2x)");
    } else if (st->active_sense == 10u) {
        set_status_cstr(st, "Active: 640x480 (Slot C)");
    } else if (st->active_sense == 11u) {
        set_status_cstr(st, "Active: 800x600 (Slot C)");
    } else {
        set_status_cstr(st, "Active: 640x480 (RBV)");
    }
}

static void refresh_ramdisk_ui(pcd_state_t *st)
{
    if (!st->detected) {
        set_item_cstr(st->dlog, (int16_t)(st->num_items + ITEM_RD_STATUS), "");
        set_ditem_enabled(st->dlog, (int16_t)(st->num_items + ITEM_RD_MOUNT), 1u, 0u);
        set_ditem_enabled(st->dlog, (int16_t)(st->num_items + ITEM_RD_ERASE), 1u, 0u);
        set_ditem_enabled(st->dlog, (int16_t)(st->num_items + ITEM_RD_RELOAD), 1u, 0u);
        return;
    }

    for (uint32_t i = 0u; i < sizeof(st->rd); i++)
        ((uint8_t *)&st->rd)[i] = 0u;
    if (mac_rd_query_info(st->ref_num, &st->rd) != 0) {
        set_item_cstr(st->dlog, (int16_t)(st->num_items + ITEM_RD_STATUS), "RAM Disk: Unavailable");
        set_ditem_enabled(st->dlog, (int16_t)(st->num_items + ITEM_RD_MOUNT), 1u, 0u);
        set_ditem_enabled(st->dlog, (int16_t)(st->num_items + ITEM_RD_ERASE), 1u, 0u);
        set_ditem_enabled(st->dlog, (int16_t)(st->num_items + ITEM_RD_RELOAD), 1u, 0u);
        return;
    }

    uint8_t mounted   = (st->rd.flags & RD_FLG_MOUNTED) != 0u;
    uint8_t is_boot   = (st->rd.flags & RD_FLG_IS_BOOT) != 0u;
    uint8_t has_flash = (st->rd.flags & RD_FLG_FLASH_HAS_IMG) != 0u;

    if (is_boot)
        set_item_cstr(st->dlog, (int16_t)(st->num_items + ITEM_RD_STATUS), "RAM Disk: Startup Volume");
    else if (mounted)
        set_item_cstr(st->dlog, (int16_t)(st->num_items + ITEM_RD_STATUS), "RAM Disk: Mounted");
    else if (st->rd.blocks > 0u)
        set_item_cstr(st->dlog, (int16_t)(st->num_items + ITEM_RD_STATUS), "RAM Disk: Unmounted (Prefilled)");
    else
        set_item_cstr(st->dlog, (int16_t)(st->num_items + ITEM_RD_STATUS), "RAM Disk: Uninitialized (4 MB)");

    set_ditem_enabled(st->dlog, (int16_t)(st->num_items + ITEM_RD_MOUNT),  1u, mounted ? 0u : 1u);
    set_ditem_enabled(st->dlog, (int16_t)(st->num_items + ITEM_RD_ERASE),  1u, is_boot ? 0u : 1u);
    set_ditem_enabled(st->dlog, (int16_t)(st->num_items + ITEM_RD_RELOAD), 1u, (!has_flash || is_boot) ? 0u : 1u);
}

static int query_driver_cfg(int16_t ref_num, uint8_t *active, uint8_t *saved,
                            uint8_t *dirty, uint8_t *flash_ok,
                            uint8_t *dbg_avail, uint8_t *dbg_enabled)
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
    if (dbg_avail)
        *dbg_avail = (p[13] == 0xFFu) ? 0u : 1u;
    if (dbg_enabled)
        *dbg_enabled = (p[13] == 0xFFu) ? 0u : (p[13] ? 1u : 0u);
    return 0;
}

static int query_qd_cfg(int16_t qd_ref, uint8_t *qd_enabled, uint8_t *hwcur_enabled)
{
    uint8_t p[22];
    for (uint32_t i = 0u; i < 22u; i++)
        p[i] = 0u;
    if (mac_pb_ctl_status(qd_ref, PANOMAC_CS_QD_GET, p, 0u) != 0)
        return -1;
    if (*(uint32_t *)p != PMQD_MAGIC)
        return -1;
    if (qd_enabled)
        *qd_enabled = p[4] ? 1u : 0u;
    if (hwcur_enabled) {
        for (uint32_t i = 0u; i < 22u; i++)
            p[i] = 0u;
        if (mac_pb_ctl_status(qd_ref, PANOMAC_CS_QD_HWCUR_GET, p, 0u) == 0 &&
            *(uint32_t *)p == PMQD_MAGIC)
            *hwcur_enabled = p[4] ? 1u : 0u;
        else
            *hwcur_enabled = 0u;
    }
    return 0;
}

static void refresh_qd_ui(const pcd_state_t *st)
{
    int16_t itype = 0;
    void **ih = 0;
    mac_rect_t box;
    int16_t item_qd = (int16_t)(st->num_items + ITEM_QD_ACCEL);
    mac_get_ditem(st->dlog, item_qd, &itype, &ih, &box);
    if (ih)
        mac_set_ctl_value(ih, st->qd_enabled ? 1 : 0);
    set_ditem_enabled(st->dlog, item_qd, 1u, (st->detected && st->qd_detected) ? 1u : 0u);

    int16_t item_hc = (int16_t)(st->num_items + ITEM_HW_CURSOR);
    ih = 0;
    mac_get_ditem(st->dlog, item_hc, &itype, &ih, &box);
    if (ih)
        mac_set_ctl_value(ih, st->hwcur_enabled ? 1 : 0);
    set_ditem_enabled(st->dlog, item_hc, 1u, (st->detected && st->qd_detected) ? 1u : 0u);
}

static void refresh_dbg_ui(const pcd_state_t *st)
{
    int16_t itype = 0;
    void **ih = 0;
    mac_rect_t box;
    int16_t item_no = (int16_t)(st->num_items + ITEM_UART_DBG);
    mac_get_ditem(st->dlog, item_no, &itype, &ih, &box);
    if (ih)
        mac_set_ctl_value(ih, st->dbg_enabled ? 1 : 0);
    set_ditem_enabled(st->dlog, item_no, 1u, (st->detected && st->dbg_avail) ? 1u : 0u);
}

void pm_ui_init(pcd_state_t *st, void *dlog, int16_t num_items)
{
    static const uint8_t drv_name[10] = {
        9, '.', 'P', 'a', 'n', 'o', 'U', 'S', 'B', '9'
    };
    static const uint8_t qd_name[8] = {
        7, '.', 'P', 'a', 'n', 'o', 'Q', 'D'
    };

    st->ref_num      = 0;
    st->qd_ref_num   = 0;
    st->num_items    = num_items;
    st->dlog         = dlog;
    st->list_h       = 0;
    st->detected      = 0u;
    st->qd_detected   = 0u;
    st->qd_enabled    = 0u;
    st->hwcur_enabled = 0u;
    st->dbg_avail     = 0u;
    st->dbg_enabled   = 0u;
    st->active_sense  = 6u;
    st->saved_sense   = 6u;
    st->pram_dirty    = 0u;
    st->flash_ok      = 0u;
    st->sel_row       = -1;

    int16_t ref = 0;
    if (mac_pb_open(drv_name, &ref) == 0 &&
        query_driver_cfg(ref, &st->active_sense, &st->saved_sense,
                         &st->pram_dirty, &st->flash_ok,
                         &st->dbg_avail, &st->dbg_enabled) == 0) {
        st->ref_num  = ref;
        st->detected = 1u;
        st->sel_row  = mode_to_row(st->saved_sense);
    }

    int16_t qd_ref = 0;
    if (st->detected && mac_pb_open(qd_name, &qd_ref) == 0 &&
        query_qd_cfg(qd_ref, &st->qd_enabled, &st->hwcur_enabled) == 0) {
        st->qd_ref_num  = qd_ref;
        st->qd_detected = 1u;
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
        static const char r0[] = "640 x 480 (RBV 8-bit)";
        static const char r1[] = "512 x 384 (RBV 2x)";
        static const char r2[] = "512 x 384 (Slot C 2x 16-bit)";
        static const char r3[] = "640 x 480 (Slot C 16-bit)";
        static const char r4[] = "800 x 600 (Slot C 16-bit)";
        (void)mac_ladd_row(5, 0, st->list_h);
        mac_lset_cell(r0, (int16_t)(sizeof(r0) - 1u), 0x00000000u, st->list_h);
        mac_lset_cell(r1, (int16_t)(sizeof(r1) - 1u), 0x00010000u, st->list_h);
        mac_lset_cell(r2, (int16_t)(sizeof(r2) - 1u), 0x00020000u, st->list_h);
        mac_lset_cell(r3, (int16_t)(sizeof(r3) - 1u), 0x00030000u, st->list_h);
        mac_lset_cell(r4, (int16_t)(sizeof(r4) - 1u), 0x00040000u, st->list_h);
        if (st->detected) {
            mac_lset_select(1u, ((uint32_t)(uint16_t)st->sel_row) << 16, st->list_h);
        } else {
            mac_lactivate(0u, st->list_h);
        }
    }

    if (!st->detected) {
        set_ditem_enabled(dlog, (int16_t)(num_items + ITEM_LISTBOX), 0u, 0u);
        set_ditem_enabled(dlog, (int16_t)(num_items + ITEM_SAVE_PRAM), 1u, 0u);
        set_ditem_enabled(dlog, (int16_t)(num_items + ITEM_RESTART), 1u, 0u);
        set_hint_cstr(st, "");
    }

    update_idle_status(st);
    refresh_ramdisk_ui(st);
    refresh_qd_ui(st);
    refresh_dbg_ui(st);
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
        while (mac_lget_select(1u, &cell, st->list_h)) {
            int16_t r = (int16_t)(cell >> 16);
            if (r != st->sel_row) {
                new_row = r;
                break;
            }
            cell += 0x00010000u;
        }
        if (new_row < 0 || new_row > 4)
            new_row = 0;
        for (int16_t r = 0; r < 5; r++)
            mac_lset_select((r == new_row) ? 1u : 0u, ((uint32_t)(uint16_t)r) << 16, st->list_h);

        if (new_row != st->sel_row) {
            uint8_t want_sense = row_to_mode(new_row);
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
    } else if (local_item == ITEM_QD_ACCEL && st->qd_detected) {
        uint8_t want = st->qd_enabled ? 0u : 1u;
        uint8_t p[22];
        for (uint32_t i = 0u; i < 22u; i++)
            p[i] = 0u;
        p[0] = want;
        if (mac_pb_ctl_status(st->qd_ref_num, PANOMAC_CS_QD_SET, p, 1u) == 0) {
            st->qd_enabled = want;
            st->pram_dirty = (mac_pb_ctl_status(st->ref_num, PANOMAC_CS_SAVE_PRAM, 0, 1u) == 0) ? 0u : 1u;
            refresh_qd_ui(st);
            update_idle_status(st);
            set_hint_cstr(st, want ? "QuickDraw accel ON." : "QuickDraw accel OFF.");
        } else {
            set_hint_cstr(st, "QD accel update failed!");
        }
    } else if (local_item == ITEM_HW_CURSOR && st->qd_detected) {
        uint8_t want = st->hwcur_enabled ? 0u : 1u;
        uint8_t p[22];
        for (uint32_t i = 0u; i < 22u; i++)
            p[i] = 0u;
        p[0] = want;
        if (mac_pb_ctl_status(st->qd_ref_num, PANOMAC_CS_QD_HWCUR_SET, p, 1u) == 0) {
            st->hwcur_enabled = want;
            st->pram_dirty = (mac_pb_ctl_status(st->ref_num, PANOMAC_CS_SAVE_PRAM, 0, 1u) == 0) ? 0u : 1u;
            refresh_qd_ui(st);
            update_idle_status(st);
            set_hint_cstr(st, want ? "Hardware cursor ON." : "Hardware cursor OFF.");
        } else {
            set_hint_cstr(st, "HW cursor update failed!");
        }
    } else if (local_item == ITEM_UART_DBG && st->dbg_avail) {
        uint8_t want = st->dbg_enabled ? 0u : 1u;
        uint8_t p[22];
        for (uint32_t i = 0u; i < 22u; i++)
            p[i] = 0u;
        p[0] = want;
        if (mac_pb_ctl_status(st->ref_num, PANOMAC_CS_SET_DBG, p, 1u) == 0) {
            st->dbg_enabled = want;
            st->pram_dirty  = (mac_pb_ctl_status(st->ref_num, PANOMAC_CS_SAVE_PRAM, 0, 1u) == 0) ? 0u : 1u;
            refresh_dbg_ui(st);
            update_idle_status(st);
            set_hint_cstr(st, want ? "UART debug ON." : "UART debug OFF.");
        } else {
            set_hint_cstr(st, "UART debug update failed!");
        }
    } else if (local_item == ITEM_RD_MOUNT) {
        int16_t rc = mac_rd_mount_or_format(st->ref_num, 0u, 0u);
        set_hint_cstr(st, (rc == 0) ? "RAM Disk mounted." : "Mount failed!");
        refresh_ramdisk_ui(st);
    } else if (local_item == ITEM_RD_ERASE || local_item == ITEM_RD_RELOAD) {
        (void)mac_rd_query_info(st->ref_num, &st->rd);
        if ((st->rd.flags & RD_FLG_IS_BOOT) != 0u) {
            set_hint_cstr(st, "Cannot modify Startup Volume.");
            mac_set_port(save_port);
            return;
        }
        if ((st->rd.flags & RD_FLG_MOUNTED) != 0u && st->rd.drv_num > 0) {
            if (mac_unmount_vol(st->rd.drv_num) != 0) {
                set_hint_cstr(st, "Drag RAM Disk to Trash first.");
                mac_set_port(save_port);
                return;
            }
        }
        if (local_item == ITEM_RD_ERASE) {
            int16_t rc = mac_rd_mount_or_format(st->ref_num, 8192u, 1u);
            set_hint_cstr(st, (rc == 0) ? "RAM Disk formatted (4 MB)." : "Erase failed!");
        } else {
            int16_t rc = mac_pb_ctl_status(st->ref_num, PANOMAC_CS_RD_RELOAD, 0, 1u);
            if (rc == 0) {
                (void)mac_rd_query_info(st->ref_num, &st->rd);
                if (st->rd.drv_num > 0)
                    rc = mac_mount_vol(st->rd.drv_num);
            }
            set_hint_cstr(st, (rc == 0) ? "Reloaded from SPI flash." : "Reload failed!");
        }
        refresh_ramdisk_ui(st);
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
