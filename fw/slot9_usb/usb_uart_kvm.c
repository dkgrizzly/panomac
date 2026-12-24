/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Framed Binary UART RX KVM Injector (Mouse/Keyboard/Ctrl) for Slot $9 */

#include "usb_hid.h"

#define UART_KVM_SYNC       0xA5u
#define UART_KVM_PKT_ABS    0x01u
#define UART_KVM_PKT_REL    0x02u
#define UART_KVM_PKT_KEY    0x03u
#define UART_KVM_PKT_CTRL   0x04u

#define UART_KVM_CTRL_REL   0x00u
#define UART_KVM_CTRL_PWR   0x01u
#define UART_KVM_CTRL_CMDOP 0x02u

#ifdef HOST_UNIT_TEST
extern void     usb9_inject_mouse_evt(usb9_state_t *st, const usb_hid_mac_evt_t *ev);
extern void     usb9_inject_key_evt(usb9_state_t *st, const usb_hid_mac_evt_t *ev);
extern uint8_t *usb9_host_keymap_ptr(void);
extern int      usb9_host_uart_pop(uint8_t *out);
static inline volatile uint8_t *kvm_keymap(void)
{
    return (volatile uint8_t *)usb9_host_keymap_ptr();
}
#else
extern void usb9_inject_mouse_evt(usb9_state_t *st, const usb_hid_mac_evt_t *ev);
extern void usb9_inject_key_evt(usb9_state_t *st, const usb_hid_mac_evt_t *ev);
static inline volatile uint8_t *kvm_keymap(void)
{
    return (volatile uint8_t *)0x0174u;
}
#endif

static void set_vk_bit(uint8_t vk, uint8_t down)
{
    if (vk >= 128u)
        return;
    volatile uint8_t *km = kvm_keymap();
    uint8_t byte_idx = (uint8_t)(vk >> 3);
    uint8_t bit_mask = (uint8_t)(1u << (vk & 7u));
    if (down)
        km[byte_idx] |= bit_mask;
    else
        km[byte_idx] &= (uint8_t)~bit_mask;
}

static void sync_cmd_opt_hold(usb9_state_t *st)
{
    uint8_t cmd_on = (st->kvm.cmd_opt_hold || ((st->kvm.mods & 0x88u) != 0u)) ? 1u : 0u;
    uint8_t opt_on = (st->kvm.cmd_opt_hold || ((st->kvm.mods & 0x44u) != 0u)) ? 1u : 0u;
    set_vk_bit(0x37u, cmd_on); /* Command */
    set_vk_bit(0x3Au, opt_on); /* Option */
}

static void held_add(usb9_uart_kvm_t *kvm, uint8_t usage)
{
    for (uint8_t i = 0u; i < kvm->held_cnt; i++) {
        if (kvm->held_usages[i] == usage)
            return;
    }
    if (kvm->held_cnt < 8u)
        kvm->held_usages[kvm->held_cnt++] = usage;
}

static void held_remove(usb9_uart_kvm_t *kvm, uint8_t usage)
{
    for (uint8_t i = 0u; i < kvm->held_cnt; i++) {
        if (kvm->held_usages[i] == usage) {
            for (uint8_t j = i; (uint8_t)(j + 1u) < kvm->held_cnt; j++)
                kvm->held_usages[j] = kvm->held_usages[j + 1u];
            kvm->held_cnt--;
            return;
        }
    }
}

static void release_all_inputs(usb9_state_t *st)
{
    st->kvm.cmd_opt_hold = 0u;

    if (st->mouse_btn_down) {
        usb_hid_mac_evt_t me;
        me.type        = USB_HID_EVT_MOUSE;
        me.down        = 0u;
        me.usage       = 0u;
        me.mac_vk      = 0xFFu;
        me.ascii       = 0u;
        me.mods        = 0u;
        me.is_mod      = 0u;
        me.buttons     = 0u;
        me.has_motion  = 0u;
        me.has_buttons = 1u;
        me.is_abs      = 0u;
        me.dx          = 0;
        me.dy          = 0;
        me.wheel_v     = 0;
        usb9_inject_mouse_evt(st, &me);
    }

    for (uint8_t i = 0u; i < st->kvm.held_cnt; i++) {
        uint8_t u  = st->kvm.held_usages[i];
        uint8_t vk = usb_hid_usage_to_mac_vk(u);
        if (vk == 0xFFu)
            continue;
        usb_hid_mac_evt_t ke;
        ke.type        = USB_HID_EVT_KEY;
        ke.down        = 0u;
        ke.usage       = u;
        ke.mac_vk      = vk;
        ke.ascii       = 0u;
        ke.mods        = 0u;
        ke.is_mod      = 0u;
        ke.buttons     = 0u;
        ke.has_motion  = 0u;
        ke.has_buttons = 0u;
        ke.is_abs      = 0u;
        ke.dx          = 0;
        ke.dy          = 0;
        ke.wheel_v     = 0;
        usb9_inject_key_evt(st, &ke);
    }
    st->kvm.held_cnt = 0u;
    st->kvm.mods     = 0u;

    for (uint8_t u = 0xE0u; u <= 0xE3u; u++) {
        usb_hid_mac_evt_t me;
        me.type        = USB_HID_EVT_KEY;
        me.down        = 0u;
        me.usage       = u;
        me.mac_vk      = usb_hid_usage_to_mac_vk(u);
        me.ascii       = 0u;
        me.mods        = 0u;
        me.is_mod      = 1u;
        me.buttons     = 0u;
        me.has_motion  = 0u;
        me.has_buttons = 0u;
        me.is_abs      = 0u;
        me.dx          = 0;
        me.dy          = 0;
        me.wheel_v     = 0;
        usb9_inject_key_evt(st, &me);
    }
    sync_cmd_opt_hold(st);
}

static void dispatch_packet(usb9_state_t *st, const uint8_t pkt[7], uint8_t mouse_only)
{
    uint8_t type = pkt[1];
    uint8_t d0   = pkt[2];
    uint8_t d1   = pkt[3];
    uint8_t d2   = pkt[4];
    uint8_t d3   = pkt[5];

    if (type == UART_KVM_PKT_ABS) {
        usb_hid_mac_evt_t ev;
        ev.type        = USB_HID_EVT_MOUSE;
        ev.down        = 0u;
        ev.usage       = 0u;
        ev.mac_vk      = 0xFFu;
        ev.ascii       = 0u;
        ev.mods        = 0u;
        ev.is_mod      = 0u;
        ev.buttons     = (uint8_t)((d2 >> 7) & 1u);
        ev.has_motion  = 1u;
        ev.has_buttons = 1u;
        ev.is_abs      = 1u;
        ev.dx          = (int16_t)(((uint16_t)d0 << 8) | (uint16_t)d1);
        ev.dy          = (int16_t)(((uint16_t)(d2 & 0x7Fu) << 8) | (uint16_t)d3);
        ev.wheel_v     = 0;
        usb9_inject_mouse_evt(st, &ev);
        return;
    }

    if (type == UART_KVM_PKT_REL) {
        usb_hid_mac_evt_t ev;
        ev.type        = USB_HID_EVT_MOUSE;
        ev.down        = 0u;
        ev.usage       = 0u;
        ev.mac_vk      = 0xFFu;
        ev.ascii       = 0u;
        ev.mods        = 0u;
        ev.is_mod      = 0u;
        ev.buttons     = (uint8_t)(d2 & 1u);
        ev.has_motion  = (d0 != 0u || d1 != 0u) ? 1u : 0u;
        ev.has_buttons = 1u;
        ev.is_abs      = 0u;
        ev.dx          = (int16_t)(int8_t)d0;
        ev.dy          = (int16_t)(int8_t)d1;
        ev.wheel_v     = 0;
        usb9_inject_mouse_evt(st, &ev);
        return;
    }

    if (type == UART_KVM_PKT_KEY) {
        uint8_t usage = d0;
        uint8_t down  = (uint8_t)(d1 & 1u);
        uint8_t mods  = d2;
        uint8_t vk    = usb_hid_usage_to_mac_vk(usage);
        uint8_t is_mod = (usage >= 0xE0u && usage <= 0xE7u) ? 1u : 0u;

        st->kvm.mods = mods;
        if (usage == 0x15u && down)
            st->kvm.r_seen = 1u;

        if (!is_mod) {
            if (down)
                held_add(&st->kvm, usage);
            else
                held_remove(&st->kvm, usage);
        }

        if (mouse_only || vk == 0xFFu)
            return;

        usb_hid_mac_evt_t ev;
        ev.type        = USB_HID_EVT_KEY;
        ev.down        = down;
        ev.usage       = usage;
        ev.mac_vk      = vk;
        ev.ascii       = is_mod ? 0u : usb_hid_mac_ascii(usage, mods);
        ev.mods        = mods;
        ev.is_mod      = is_mod;
        ev.buttons     = 0u;
        ev.has_motion  = 0u;
        ev.has_buttons = 0u;
        ev.is_abs      = 0u;
        ev.dx          = 0;
        ev.dy          = 0;
        ev.wheel_v     = 0;
        usb9_inject_key_evt(st, &ev);
        sync_cmd_opt_hold(st);
        return;
    }

    if (type == UART_KVM_PKT_CTRL) {
        if (d0 == UART_KVM_CTRL_REL) {
            release_all_inputs(st);
        } else if (d0 == UART_KVM_CTRL_PWR) {
            st->pwr_btn_pending = 1u;
        } else if (d0 == UART_KVM_CTRL_CMDOP) {
            st->kvm.cmd_opt_hold = (d1 != 0u) ? 1u : 0u;
            sync_cmd_opt_hold(st);
        }
    }
}

void usb9_uart_kvm_feed_byte(usb9_state_t *st, uint8_t b, uint8_t mouse_only)
{
    if (!st)
        return;

    if (st->kvm.pos == 0u) {
        if (b == UART_KVM_SYNC) {
            st->kvm.buf[0] = b;
            st->kvm.pos    = 1u;
        }
        return;
    }

    st->kvm.buf[st->kvm.pos++] = b;
    if (st->kvm.pos < 7u)
        return;

    uint8_t chk = (uint8_t)(st->kvm.buf[1] ^ st->kvm.buf[2] ^
                            st->kvm.buf[3] ^ st->kvm.buf[4] ^ st->kvm.buf[5]);
    if (chk == st->kvm.buf[6] &&
        st->kvm.buf[1] >= UART_KVM_PKT_ABS &&
        st->kvm.buf[1] <= UART_KVM_PKT_CTRL) {
        st->kvm.pos = 0u;
        dispatch_packet(st, st->kvm.buf, mouse_only);
        return;
    }

    /* Bad checksum or unknown type: resync to the next 0xA5 inside buffered bytes. */
    uint8_t shift = 7u;
    for (uint8_t i = 1u; i < 7u; i++) {
        if (st->kvm.buf[i] == UART_KVM_SYNC) {
            shift = i;
            break;
        }
    }
    if (shift < 7u) {
        uint8_t rem = (uint8_t)(7u - shift);
        for (uint8_t i = 0u; i < rem; i++)
            st->kvm.buf[i] = st->kvm.buf[i + shift];
        st->kvm.pos = rem;
    } else {
        st->kvm.pos = 0u;
    }
}

void usb9_uart_kvm_poll(usb9_state_t *st, uint8_t mouse_only)
{
    if (!st)
        return;

#ifdef HOST_UNIT_TEST
    for (uint8_t count = 0u; count < 64u; count++) {
        uint8_t b = 0u;
        if (!usb9_host_uart_pop(&b))
            break;
        usb9_uart_kvm_feed_byte(st, b, mouse_only);
    }
#else
    volatile uint32_t *uart_rx = (volatile uint32_t *)(uintptr_t)(usb9_gpio_base() + 0x10u);
    for (uint8_t count = 0u; count < 64u; count++) {
        uint32_t v = *uart_rx;
        if ((v & 0x100u) == 0u)
            break;
        usb9_uart_kvm_feed_byte(st, (uint8_t)(v & 0xFFu), mouse_only);
    }
#endif

    if (st->kvm.cmd_opt_hold && !mouse_only)
        sync_cmd_opt_hold(st);
}

uint8_t usb9_uart_kvm_check_r(usb9_state_t *st)
{
    if (!st)
        return 0u;
    usb9_uart_kvm_poll(st, 0u);
    uint8_t r = st->kvm.r_seen;
    st->kvm.r_seen = 0u;
    return r;
}
