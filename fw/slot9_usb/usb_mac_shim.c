/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Macintosh OS Device Manager, VBL, Mouse, and Keyboard/ADB Shim for Slot $9 */

#include "usb9_state.h"
#include "usb_hid.h"

#define USB9_STATE_MAGIC   0x504D3956u /* 'PM9V' */
#define PM91_MAGIC         0x504D3931u /* 'PM91' */
#define PM9O_MAGIC         0x504D394Fu /* 'PM9O' */
#define ISP_SCRATCH_OFF    0x0308u
#define SYS_SCRATCH_OFF    0x000Cu

#define MAC_SYS_EVT_BUF    (*(volatile uint32_t *)0x0146u)
#define MAC_TICKS          (*(volatile uint32_t *)0x016Au)
#define MAC_MB_TICKS       (*(volatile uint32_t *)0x016Eu)
#define MAC_MB_STATE       (*(volatile uint8_t  *)0x0172u)
#define MAC_KEY_MAP        ((volatile uint8_t   *)0x0174u)
#define MAC_KEY_LAST       (*(volatile uint16_t *)0x0184u)
#define MAC_KEY_TIME       (*(volatile uint32_t *)0x0186u)
#define MAC_KEY_REP_TIME   (*(volatile uint32_t *)0x018Au)
#define MAC_KEY_THRESH     (*(volatile int16_t  *)0x018Eu)
#define MAC_KEY_REP_THRESH (*(volatile int16_t  *)0x0190u)

#define MAC_MTEMP_V        (*(volatile int16_t  *)0x0828u)
#define MAC_MTEMP_H        (*(volatile int16_t  *)0x082Au)
#define MAC_RAW_MOUSE_V    (*(volatile int16_t  *)0x082Cu)
#define MAC_RAW_MOUSE_H    (*(volatile int16_t  *)0x082Eu)
#define MAC_CRSR_PIN_TOP   (*(volatile int16_t  *)0x0834u)
#define MAC_CRSR_PIN_LEFT  (*(volatile int16_t  *)0x0836u)
#define MAC_CRSR_PIN_BOT   (*(volatile int16_t  *)0x0838u)
#define MAC_CRSR_PIN_RIGHT (*(volatile int16_t  *)0x083Au)
#define MAC_CRSR_NEW       (*(volatile uint8_t  *)0x08CEu)
#define MAC_CRSR_COUPLE    (*(volatile uint8_t  *)0x08CFu)

#define EVT_MOUSE_DOWN     1u
#define EVT_MOUSE_UP       2u
#define EVT_KEY_DOWN       3u
#define EVT_KEY_UP         4u
#define EVT_AUTO_KEY       5u

static inline void **mac_new_handle_sys_clear(uint32_t bytes)
{
    register uint32_t d0 __asm__("d0") = bytes;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA722\n\t"
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    if ((int16_t)d0 != 0)
        return 0;
    return (void **)a0;
}

static inline void mac_hlock(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA029\n\t"
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_dispos_handle(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA023\n\t"
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_vinstall(usb9_vbl_task_t *vbl)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)vbl;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA033\n\t"
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_vremove(usb9_vbl_task_t *vbl)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)vbl;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA034\n\t"
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_post_event(uint16_t evt_code, uint32_t evt_msg)
{
    if (MAC_SYS_EVT_BUF == 0u)
        return;
    register uint32_t d0 __asm__("d0") = evt_msg;
    register uint32_t a0 __asm__("a0") = (uint32_t)evt_code;
    __asm__ volatile (
        ".short 0xA02F\n\t"
        : "+d"(d0), "+a"(a0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static void get_screen_bounds(int16_t *min_x, int16_t *min_y, int16_t *max_x, int16_t *max_y)
{
    int16_t t = MAC_CRSR_PIN_TOP;
    int16_t l = MAC_CRSR_PIN_LEFT;
    int16_t b = MAC_CRSR_PIN_BOT;
    int16_t r = MAC_CRSR_PIN_RIGHT;
    if (r > l + 64 && b > t + 64) {
        *min_x = l;
        *min_y = t;
        *max_x = (int16_t)(r - 1);
        *max_y = (int16_t)(b - 1);
    } else {
        *min_x = 0;
        *min_y = 0;
        *max_x = 639;
        *max_y = 479;
    }
}

static void attach_hid_endpoints(usb9_state_t *st)
{
    st->hid_ctx_count = 0u;
    usb_int_in_clear_slots(st);

    int16_t lx, ty, rx, by;
    get_screen_bounds(&lx, &ty, &rx, &by);
    uint16_t sw = (uint16_t)(rx - lx + 1);
    uint16_t sh = (uint16_t)(by - ty + 1);

    for (uint8_t d = 0u; d < USB_MAX_DEVS; d++) {
        usb_device_t *dev = &st->bus.devs[d];
        if (dev->addr == 0u || !dev->has_hid)
            continue;
        for (uint8_t e = 0u; e < dev->hid_ep_count && st->hid_ctx_count < USB9_MAX_HID_CTXS; e++) {
            usb_hid_ep_t *ep = &dev->hid_eps[e];
            hid_device_caps_t caps;
            uint8_t have_caps = 0u;

            if (ep->subclass == 1u && (ep->proto == 1u || ep->proto == 2u)) {
                (void)usb_ctrl_xfer(st, dev, 0x21u, 0x0Bu, 0u, ep->iface, 0, 0u); /* SET_PROTOCOL(Boot) */
                (void)usb_ctrl_xfer(st, dev, 0x21u, 0x0Au, 0u, ep->iface, 0, 0u); /* SET_IDLE(0) */
                if (ep->proto == 1u)
                    hid_init_boot_keyboard(&caps);
                else
                    hid_init_boot_mouse(&caps);
                have_caps = 1u;
            } else if (ep->rdesc_len > 0u) {
                uint8_t rdesc[256];
                uint16_t rlen = (ep->rdesc_len > (uint16_t)sizeof(rdesc)) ? (uint16_t)sizeof(rdesc) : ep->rdesc_len;
                int rc = usb_ctrl_xfer(st, dev, 0x81u, 0x06u, 0x2200u, ep->iface, rdesc, rlen);
                if (rc > 0 && hid_parse_report_descriptor(rdesc, (uint16_t)rc, &caps) == 0)
                    have_caps = 1u;
                (void)usb_ctrl_xfer(st, dev, 0x21u, 0x0Au, 0u, ep->iface, 0, 0u);
            }
            if (!have_caps)
                continue;

            uint8_t slot = st->hid_ctx_count;
            usb9_hid_ctx_t *ctx = &st->hid_ctxs[slot];
            ctx->active  = 1u;
            ctx->dev_idx = d;
            ctx->ep_idx  = e;
            ctx->slot    = slot;
            hid_input_state_init(&ctx->hid, &caps, sw, sh);

            if (usb_int_in_arm_slot(st, dev, e, slot) == 0)
                st->hid_ctx_count++;
            else
                ctx->active = 0u;
        }
    }
}

static void handle_mouse_event(usb9_state_t *st, const usb_hid_mac_evt_t *ev)
{
    int16_t min_x, min_y, max_x, max_y;
    get_screen_bounds(&min_x, &min_y, &max_x, &max_y);

    if (ev->has_motion) {
        int32_t x = ev->is_abs ? (int32_t)ev->dx : ((int32_t)MAC_RAW_MOUSE_H + (int32_t)ev->dx);
        int32_t y = ev->is_abs ? (int32_t)ev->dy : ((int32_t)MAC_RAW_MOUSE_V + (int32_t)ev->dy);
        if (x < min_x) x = min_x;
        if (x > max_x) x = max_x;
        if (y < min_y) y = min_y;
        if (y > max_y) y = max_y;

        MAC_MTEMP_H     = (int16_t)x;
        MAC_MTEMP_V     = (int16_t)y;
        MAC_RAW_MOUSE_H = (int16_t)x;
        MAC_RAW_MOUSE_V = (int16_t)y;
        MAC_CRSR_NEW    = MAC_CRSR_COUPLE ? MAC_CRSR_COUPLE : 0xFFu;
    }

    if (ev->has_buttons) {
        uint8_t btn_down = (ev->buttons & 1u) ? 1u : 0u;
        if (btn_down != st->mouse_btn_down) {
            st->mouse_btn_down = btn_down;
            MAC_MB_STATE = btn_down ? 0x00u : 0x80u;
            MAC_MB_TICKS = MAC_TICKS;
            mac_post_event(btn_down ? EVT_MOUSE_DOWN : EVT_MOUSE_UP, 0u);
        }
    }
}

static void handle_key_event(usb9_state_t *st, const usb_hid_mac_evt_t *ev)
{
    uint8_t vk = ev->mac_vk;
    if (vk < 128u) {
        uint8_t byte_idx = (uint8_t)(vk >> 3);
        uint8_t bit_mask = (uint8_t)(1u << (vk & 7u));
        if (ev->down)
            MAC_KEY_MAP[byte_idx] |= bit_mask;
        else
            MAC_KEY_MAP[byte_idx] &= (uint8_t)~bit_mask;
    }

    if (ev->is_mod)
        return;

    uint32_t msg = (((uint32_t)vk & 0x7Fu) << 8) | (uint32_t)ev->ascii;
    if (ev->down) {
        uint32_t now = MAC_TICKS;
        int16_t thresh = MAC_KEY_THRESH;
        if (thresh <= 0)
            thresh = 24;
        MAC_KEY_LAST         = (uint16_t)msg;
        MAC_KEY_TIME         = now;
        MAC_KEY_REP_TIME     = now;
        st->held_usage       = ev->usage;
        st->held_vk          = vk;
        st->held_ascii       = ev->ascii;
        st->held_valid       = 1u;
        st->next_repeat_tick = now + (uint32_t)thresh;
        mac_post_event(EVT_KEY_DOWN, msg);
    } else {
        if (st->held_valid && st->held_usage == ev->usage)
            st->held_valid = 0u;
        mac_post_event(EVT_KEY_UP, msg);
    }
}

int16_t usb9_driver_open(void *dce_ptr, void *vbl_fn)
{
    uint8_t *dce = (uint8_t *)dce_ptr;
    void **h = *(void ***)((uint8_t *)dce + 20u);
    if (!h) {
        h = mac_new_handle_sys_clear((uint32_t)sizeof(usb9_state_t));
        if (!h)
            return -108; /* memFullErr */
        mac_hlock(h);
        *(void ***)((uint8_t *)dce + 20u) = h;
    } else {
        mac_hlock(h);
    }

    usb9_state_t *st = (usb9_state_t *)(*h);
    if (!st)
        return -108;

    volatile uint32_t *hc_scratch  = (volatile uint32_t *)(usb9_usb_base() + ISP_SCRATCH_OFF);
    volatile uint32_t *sys_scratch = (volatile uint32_t *)(usb9_sys_base() + SYS_SCRATCH_OFF);

    if (*hc_scratch != PM91_MAGIC && !st->open_ok) {
        *sys_scratch = 0xBAD90002u;
        return -1;
    }

    st->magic          = USB9_STATE_MAGIC;
    st->mouse_btn_down = 0u;
    MAC_MB_STATE       = 0x80u;

    int rc = usb_isp1760_init(st);
    if (rc >= 0) {
        st->usb_ready = 1u;
        attach_hid_endpoints(st);
    }

    /* Confirm NuBus ISP_SCRATCH write/readback & publish 'PM9O' for diagnostics */
    *hc_scratch = PM9O_MAGIC;
    if (*hc_scratch != PM9O_MAGIC) {
        *sys_scratch = 0xBAD90002u;
        return -1;
    }
    *sys_scratch = PM9O_MAGIC;
    st->open_ok  = 1u;

    /* Install 60 Hz VBL polling task if not already installed */
    if (st->vbl.vblAddr != (uint32_t)vbl_fn) {
        st->vbl.qLink    = 0u;
        st->vbl.qType    = 1; /* vType */
        st->vbl.vblAddr  = (uint32_t)vbl_fn;
        st->vbl.vblCount = 1;
        st->vbl.vblPhase = 0;
        st->vbl.st       = st;
        mac_vinstall(&st->vbl);
    }

    return 0;
}

void usb9_vbl_poll(usb9_state_t *st)
{
    if (!st || st->magic != USB9_STATE_MAGIC || st->in_poll)
        return;

    st->in_poll = 1u;
    st->poll_count++;

    if (st->usb_ready) {
        for (uint8_t i = 0u; i < st->hid_ctx_count && i < USB9_MAX_HID_CTXS; i++) {
            usb9_hid_ctx_t *ctx = &st->hid_ctxs[i];
            if (!ctx->active || ctx->dev_idx >= USB_MAX_DEVS)
                continue;
            usb_device_t *dev = &st->bus.devs[ctx->dev_idx];
            if (dev->addr == 0u)
                continue;

            int rlen = usb_int_in_poll_slot(st, dev, ctx->ep_idx, ctx->slot,
                                            st->rx_buf, (uint16_t)sizeof(st->rx_buf));
            if (rlen > 0) {
                usb_hid_mac_evt_t evts[16];
                uint32_t n = usb_hid_decode_report(&ctx->hid, st->rx_buf, (uint16_t)rlen, evts, 16u);
                for (uint32_t k = 0u; k < n; k++) {
                    if (evts[k].type == USB_HID_EVT_MOUSE)
                        handle_mouse_event(st, &evts[k]);
                    else if (evts[k].type == USB_HID_EVT_KEY)
                        handle_key_event(st, &evts[k]);
                }
            }
        }

        if (st->held_valid) {
            uint32_t now = MAC_TICKS;
            if ((int32_t)(now - st->next_repeat_tick) >= 0) {
                int16_t rep = MAC_KEY_REP_THRESH;
                if (rep <= 0)
                    rep = 6;
                st->next_repeat_tick = now + (uint32_t)rep;
                MAC_KEY_REP_TIME = now;
                mac_post_event(EVT_AUTO_KEY, (((uint32_t)st->held_vk & 0x7Fu) << 8) | st->held_ascii);
            }
        }

        if (++st->hotplug_div >= 30u) {
            st->hotplug_div = 0u;
            if (usb_poll_hotplug(st) > 0)
                attach_hid_endpoints(st);
        }
    }

    st->in_poll = 0u;
}

int16_t usb9_driver_prime(void *pb, void *dce)
{
    (void)pb;
    (void)dce;
    return 0;
}

int16_t usb9_driver_ctl(void *pb, void *dce)
{
    (void)pb;
    (void)dce;
    return 0;
}

int16_t usb9_driver_status(void *pb, void *dce)
{
    (void)pb;
    (void)dce;
    return 0;
}

int16_t usb9_driver_close(void *dce_ptr)
{
    uint8_t *dce = (uint8_t *)dce_ptr;
    void **h = *(void ***)((uint8_t *)dce + 20u);
    if (h) {
        usb9_state_t *st = (usb9_state_t *)(*h);
        if (st && st->magic == USB9_STATE_MAGIC && st->vbl.vblAddr) {
            mac_vremove(&st->vbl);
            usb_int_in_clear_slots(st);
        }
        mac_dispos_handle(h);
        *(void ***)((uint8_t *)dce + 20u) = 0;
    }
    return 0;
}
