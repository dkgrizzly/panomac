/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Standalone System 7+ Classic Mac OS Application ('APPL') for PanoMac */

#include "panomac_ui.h"

#define DLOG_PANOMAC    128
#define ALRT_ABOUT      129
#define MBAR_MAIN       128
#define MENU_APPLE      128
#define MENU_FILE       129

#define EVT_MOUSEDOWN   1
#define EVT_KEYDOWN     3
#define EVT_AUTOKEY     5
#define EVT_UPDATE      6
#define EVT_ACTIVATE    8

#define IN_MENUBAR      1
#define IN_SYSWINDOW    2
#define IN_CONTENT      3
#define IN_DRAG         4
#define IN_GOAWAY       6

typedef struct __attribute__((packed)) {
    int16_t     what;
    uint32_t    message;
    uint32_t    when;
    mac_point_t where;
    int16_t     modifiers;
} mac_event_t;

static inline void mac_init_graf(void *qd_port)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA86E\n\t" /* _InitGraf */
        :
        : "r"(qd_port)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static inline void mac_init_fonts(void)   { __asm__ volatile (".short 0xA8FE\n\t" : : : "d0", "d1", "d2", "a0", "a1", "memory"); }
static inline void mac_init_windows(void) { __asm__ volatile (".short 0xA912\n\t" : : : "d0", "d1", "d2", "a0", "a1", "memory"); }
static inline void mac_init_menus(void)   { __asm__ volatile (".short 0xA930\n\t" : : : "d0", "d1", "d2", "a0", "a1", "memory"); }
static inline void mac_te_init(void)      { __asm__ volatile (".short 0xA9CC\n\t" : : : "d0", "d1", "d2", "a0", "a1", "memory"); }
static inline void mac_init_cursor(void)  { __asm__ volatile (".short 0xA850\n\t" : : : "d0", "d1", "d2", "a0", "a1", "memory"); }
static inline void mac_draw_menubar(void) { __asm__ volatile (".short 0xA937\n\t" : : : "d0", "d1", "d2", "a0", "a1", "memory"); }
static inline void mac_system_task(void)  { __asm__ volatile (".short 0xA9B4\n\t" : : : "d0", "d1", "d2", "a0", "a1", "memory"); }

static inline void mac_init_dialogs(void)
{
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        ".short 0xA97B\n\t" /* _InitDialogs */
        :
        :
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static inline void mac_flush_events(uint32_t mask_stop)
{
    register uint32_t d0 __asm__("d0") = mask_stop;
    __asm__ volatile (
        ".short 0xA032\n\t" /* _FlushEvents */
        : "+d"(d0)
        :
        : "d1", "d2", "a0", "a1", "cc", "memory"
    );
}

static void **mac_get_new_mbar(int16_t mbar_id)
{
    void **res;
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        ".short 0xA9C0\n\t" /* _GetNewMBar */
        "move.l (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(mbar_id)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return res;
}

static void mac_set_menubar(void **mlist)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA93C\n\t" /* _SetMenuBar */
        :
        : "r"(mlist)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void **mac_get_mhandle(int16_t menu_id)
{
    void **res;
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        ".short 0xA949\n\t" /* _GetMHandle */
        "move.l (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(menu_id)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return res;
}

static void mac_add_res_menu(void **menu_h, uint32_t rtype)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        ".short 0xA94D\n\t" /* _AddResMenu */
        :
        : "r"(menu_h), "r"(rtype)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void *mac_get_new_dialog(int16_t id)
{
    void *res;
    uint32_t behind = 0xFFFFFFFFu;
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        "clr.l  -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        ".short 0xA97C\n\t" /* _GetNewDialog */
        "move.l (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(id), "r"(behind)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return res;
}

static void mac_dispos_dialog(void *dlog)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA983\n\t" /* _DisposDialog */
        :
        : "r"(dlog)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static uint8_t mac_get_next_event(int16_t mask, mac_event_t *ev)
{
    uint16_t res;
    __asm__ volatile (
        "clr.w  -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        ".short 0xA970\n\t" /* _GetNextEvent */
        "move.w (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(mask), "r"(ev)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return ((res >> 8) != 0u) ? 1u : 0u;
}

static int16_t mac_find_window(uint32_t pt32, void **win_out)
{
    int16_t res;
    __asm__ volatile (
        "clr.w  -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        ".short 0xA92C\n\t" /* _FindWindow */
        "move.w (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(pt32), "r"(win_out)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return res;
}

static void *mac_front_window(void)
{
    void *win;
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        ".short 0xA924\n\t" /* _FrontWindow */
        "move.l (%%sp)+, %0\n\t"
        : "=r"(win)
        :
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return win;
}

static void mac_select_window(void *win)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA91F\n\t" /* _SelectWindow */
        :
        : "r"(win)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_drag_window(void *win, uint32_t pt32, const mac_rect_t *bounds)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        ".short 0xA925\n\t" /* _DragWindow */
        :
        : "r"(win), "r"(pt32), "r"(bounds)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static uint8_t mac_track_goaway(void *win, uint32_t pt32)
{
    uint16_t res;
    __asm__ volatile (
        "clr.w  -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        ".short 0xA91E\n\t" /* _TrackGoAway */
        "move.w (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(win), "r"(pt32)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return ((res >> 8) != 0u) ? 1u : 0u;
}

static uint32_t mac_menu_select(uint32_t pt32)
{
    uint32_t res;
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        ".short 0xA93D\n\t" /* _MenuSelect */
        "move.l (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(pt32)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return res;
}

static uint32_t mac_menu_key(int16_t ch)
{
    uint32_t res;
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        ".short 0xA93E\n\t" /* _MenuKey */
        "move.l (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(ch)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return res;
}

static void mac_hilite_menu(int16_t menu_id)
{
    __asm__ volatile (
        "move.w %0, -(%%sp)\n\t"
        ".short 0xA938\n\t" /* _HiliteMenu */
        :
        : "r"(menu_id)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_get_item(void **menu_h, int16_t item, uint8_t *pstr)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        ".short 0xA946\n\t" /* _GetItem */
        :
        : "r"(menu_h), "r"(item), "r"(pstr)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_open_desk_acc(const uint8_t *pstr)
{
    __asm__ volatile (
        "clr.w  -(%%sp)\n\t"
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA9B6\n\t" /* _OpenDeskAcc */
        "addq.l #2, %%sp\n\t"
        :
        : "r"(pstr)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_alert(int16_t alert_id)
{
    __asm__ volatile (
        "clr.w  -(%%sp)\n\t"
        "move.w %0, -(%%sp)\n\t"
        "clr.l  -(%%sp)\n\t"
        ".short 0xA985\n\t" /* _Alert */
        "addq.l #2, %%sp\n\t"
        :
        : "r"(alert_id)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_system_click(const mac_event_t *ev, void *win)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        ".short 0xA9B3\n\t" /* _SystemClick */
        :
        : "r"(ev), "r"(win)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static uint8_t mac_dialog_select(const mac_event_t *ev, void **dlog_out, int16_t *item_out)
{
    uint16_t res;
    __asm__ volatile (
        "clr.w  -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.l %2, -(%%sp)\n\t"
        "move.l %3, -(%%sp)\n\t"
        ".short 0xA980\n\t" /* _DialogSelect */
        "move.w (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(ev), "r"(dlog_out), "r"(item_out)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return ((res >> 8) != 0u) ? 1u : 0u;
}

static void mac_begin_update(void *win)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA922\n\t" /* _BeginUpdate */
        :
        : "r"(win)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_draw_dialog(void *dlog)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA981\n\t" /* _DrawDialog */
        :
        : "r"(dlog)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void mac_end_update(void *win)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA923\n\t" /* _EndUpdate */
        :
        : "r"(win)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static uint8_t handle_menu_cmd(uint32_t choice)
{
    int16_t menu_id   = (int16_t)(choice >> 16);
    int16_t menu_item = (int16_t)(choice & 0xFFFFu);
    uint8_t done = 0u;

    if (menu_id == MENU_APPLE) {
        if (menu_item == 1) {
            mac_alert(ALRT_ABOUT);
        } else if (menu_item >= 2) {
            void **mh = mac_get_mhandle(MENU_APPLE);
            if (mh) {
                uint8_t name[256];
                name[0] = 0u;
                mac_get_item(mh, menu_item, name);
                mac_open_desk_acc(name);
            }
        }
    } else if (menu_id == MENU_FILE) {
        if (menu_item == 1 || menu_item == 3)
            done = 1u;
    }

    mac_hilite_menu(0);
    return done;
}

void app_main(void *qd_port)
{
    mac_init_graf(qd_port);
    mac_init_fonts();
    mac_init_windows();
    mac_init_menus();
    mac_te_init();
    mac_init_dialogs();
    mac_init_cursor();
    mac_flush_events(0x0000FFFFu);

    void **mbar = mac_get_new_mbar(MBAR_MAIN);
    if (mbar) {
        mac_set_menubar(mbar);
        mac_dispos_handle(mbar);
        void **apple_m = mac_get_mhandle(MENU_APPLE);
        if (apple_m)
            mac_add_res_menu(apple_m, 0x44525652u); /* 'DRVR' */
        mac_draw_menubar();
    }

    void *dlog = mac_get_new_dialog(DLOG_PANOMAC);
    if (!dlog)
        return;

    pcd_state_t st;
    pm_ui_init(&st, dlog, 0);

    mac_rect_t drag_bounds = { 24, 4, 2000, 2000 };
    uint8_t done = 0u;

    while (!done) {
        mac_event_t ev;
        mac_system_task();
        if (!mac_get_next_event(-1, &ev))
            continue;

        if (ev.what == EVT_MOUSEDOWN) {
            void *win = 0;
            uint32_t pt32 = ((uint32_t)(uint16_t)ev.where.v << 16) | (uint16_t)ev.where.h;
            int16_t part = mac_find_window(pt32, &win);
            if (part == IN_MENUBAR) {
                done = handle_menu_cmd(mac_menu_select(pt32));
            } else if (part == IN_SYSWINDOW) {
                mac_system_click(&ev, win);
            } else if (part == IN_DRAG) {
                mac_drag_window(win, pt32, &drag_bounds);
            } else if (part == IN_GOAWAY) {
                if (mac_track_goaway(win, pt32))
                    done = 1u;
            } else if (part == IN_CONTENT) {
                if (win != mac_front_window()) {
                    mac_select_window(win);
                } else if (win == dlog) {
                    void *hit_dlog = 0;
                    int16_t hit_item = 0;
                    if (mac_dialog_select(&ev, &hit_dlog, &hit_item) && hit_dlog == dlog)
                        pm_ui_hit(&st, hit_item, &ev);
                }
            }
        } else if (ev.what == EVT_KEYDOWN || ev.what == EVT_AUTOKEY) {
            if (ev.modifiers & 0x0100) {
                int16_t ch = (int16_t)(ev.message & 0xFFu);
                done = handle_menu_cmd(mac_menu_key(ch));
            }
        } else if (ev.what == EVT_UPDATE) {
            if ((void *)(uintptr_t)ev.message == dlog) {
                mac_begin_update(dlog);
                mac_draw_dialog(dlog);
                pm_ui_update(&st);
                mac_end_update(dlog);
            }
        } else if (ev.what == EVT_ACTIVATE) {
            if ((void *)(uintptr_t)ev.message == dlog)
                pm_ui_activate(&st, (ev.modifiers & 1) ? 1u : 0u);
        }
    }

    pm_ui_close(&st);
    mac_dispos_dialog(dlog);
}
