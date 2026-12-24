/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host unit tests for Slot $9 Framed UART KVM Protocol Decoder & State */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../fw/slot9_usb/usb_hid.h"

static usb_hid_mac_evt_t g_evts[64];
static uint32_t g_evt_cnt = 0u;
static uint8_t  g_keymap[16];
static uint8_t  g_uart_q[256];
static uint32_t g_uart_head = 0u;
static uint32_t g_uart_tail = 0u;

void usb9_inject_mouse_evt(usb9_state_t *st, const usb_hid_mac_evt_t *ev)
{
    if (ev->has_buttons)
        st->mouse_btn_down = (ev->buttons & 1u) ? 1u : 0u;
    if (g_evt_cnt < 64u)
        g_evts[g_evt_cnt++] = *ev;
}

void usb9_inject_key_evt(usb9_state_t *st, const usb_hid_mac_evt_t *ev)
{
    (void)st;
    uint8_t vk = ev->mac_vk;
    if (vk < 128u) {
        uint8_t byte_idx = (uint8_t)(vk >> 3);
        uint8_t bit_mask = (uint8_t)(1u << (vk & 7u));
        if (ev->is_mod) {
            uint8_t pair_mask = 0u;
            if (vk == 0x3Bu)      pair_mask = 0x11u;
            else if (vk == 0x38u) pair_mask = 0x22u;
            else if (vk == 0x3Au) pair_mask = 0x44u;
            else if (vk == 0x37u) pair_mask = 0x88u;
            if (pair_mask ? ((ev->mods & pair_mask) != 0u) : (ev->down != 0u))
                g_keymap[byte_idx] |= bit_mask;
            else
                g_keymap[byte_idx] &= (uint8_t)~bit_mask;
        } else {
            if (ev->down) g_keymap[byte_idx] |= bit_mask;
            else          g_keymap[byte_idx] &= (uint8_t)~bit_mask;
        }
    }
    if (g_evt_cnt < 64u)
        g_evts[g_evt_cnt++] = *ev;
}

uint8_t *usb9_host_keymap_ptr(void)
{
    return g_keymap;
}

int usb9_host_uart_pop(uint8_t *out)
{
    if (g_uart_head == g_uart_tail)
        return 0;
    *out = g_uart_q[g_uart_head++];
    g_uart_head &= 255u;
    return 1;
}

static void push_frame(uint8_t type, uint8_t d0, uint8_t d1, uint8_t d2, uint8_t d3)
{
    uint8_t chk = (uint8_t)(type ^ d0 ^ d1 ^ d2 ^ d3);
    uint8_t pkt[7] = { 0xA5u, type, d0, d1, d2, d3, chk };
    for (int i = 0; i < 7; i++) {
        g_uart_q[g_uart_tail++] = pkt[i];
        g_uart_tail &= 255u;
    }
}

static void reset_test(usb9_state_t *st)
{
    memset(st, 0, sizeof(*st));
    memset(g_evts, 0, sizeof(g_evts));
    memset(g_keymap, 0, sizeof(g_keymap));
    g_evt_cnt   = 0u;
    g_uart_head = 0u;
    g_uart_tail = 0u;
}

int main(void)
{
    usb9_state_t st;
    reset_test(&st);

    /* 1. Absolute mouse + button down */
    push_frame(0x01u, 0x01u, 0x90u, 0x80u | 0x01u, 0x2Cu); /* x=400, y=300, btn=1 */
    usb9_uart_kvm_poll(&st, 0u);
    assert(g_evt_cnt == 1u);
    assert(g_evts[0].type == USB_HID_EVT_MOUSE);
    assert(g_evts[0].is_abs == 1u && g_evts[0].dx == 400 && g_evts[0].dy == 300);
    assert(g_evts[0].has_buttons == 1u && g_evts[0].buttons == 1u);
    assert(st.mouse_btn_down == 1u);

    /* 2. Relative mouse (negative deltas + button up) */
    g_evt_cnt = 0u;
    push_frame(0x02u, (uint8_t)(int8_t)-15, (uint8_t)(int8_t)9, 0x00u, 0x00u);
    usb9_uart_kvm_poll(&st, 0u);
    assert(g_evt_cnt == 1u);
    assert(g_evts[0].type == USB_HID_EVT_MOUSE);
    assert(g_evts[0].is_abs == 0u && g_evts[0].dx == -15 && g_evts[0].dy == 9);
    assert(g_evts[0].buttons == 0u);
    assert(st.mouse_btn_down == 0u);

    /* 3. Keyboard down/up + shift ASCII + startup R detection */
    g_evt_cnt = 0u;
    push_frame(0x03u, 0x15u /* HID R */, 1u, 0x02u /* LShift */, 0u);
    assert(usb9_uart_kvm_check_r(&st) == 1u);
    assert(usb9_uart_kvm_check_r(&st) == 0u); /* cleared on read */
    assert(g_evt_cnt == 1u);
    assert(g_evts[0].type == USB_HID_EVT_KEY);
    assert(g_evts[0].down == 1u && g_evts[0].mac_vk == 0x0Fu && g_evts[0].ascii == 'R');
    assert((g_keymap[0x0Fu >> 3] & (1u << (0x0Fu & 7u))) != 0u);

    /* 4. Hold Cmd+Opt persists Command (0x37) & Option (0x3A) in keymap */
    g_evt_cnt = 0u;
    push_frame(0x04u, 0x02u, 1u, 0u, 0u);
    usb9_uart_kvm_poll(&st, 0u);
    assert((g_keymap[0x37u >> 3] & (1u << (0x37u & 7u))) != 0u);
    assert((g_keymap[0x3Au >> 3] & (1u << (0x3Au & 7u))) != 0u);

    /* 5. Power Key control */
    push_frame(0x04u, 0x01u, 0u, 0u, 0u);
    usb9_uart_kvm_poll(&st, 0u);
    assert(st.pwr_btn_pending == 1u);

    /* 6. Release All clears held keys, mouse button, modifiers, and cmd_opt_hold */
    push_frame(0x01u, 0x00u, 0x10u, 0x80u, 0x20u); /* button down */
    push_frame(0x03u, 0x04u /* HID A */, 1u, 0x08u /* Cmd */, 0u);
    usb9_uart_kvm_poll(&st, 0u);
    g_evt_cnt = 0u;
    push_frame(0x04u, 0x00u, 0u, 0u, 0u);
    usb9_uart_kvm_poll(&st, 0u);
    assert(st.mouse_btn_down == 0u);
    assert(st.kvm.cmd_opt_hold == 0u);
    assert(st.kvm.held_cnt == 0u);
    assert((g_keymap[0x0Fu >> 3] & (1u << (0x0Fu & 7u))) == 0u);
    assert((g_keymap[0x00u >> 3] & (1u << (0x00u & 7u))) == 0u);
    assert((g_keymap[0x37u >> 3] & (1u << (0x37u & 7u))) == 0u);
    assert((g_keymap[0x3Au >> 3] & (1u << (0x3Au & 7u))) == 0u);

    /* 7. Bad checksum & 0xA5 resync after leading noise + partial frame */
    g_evt_cnt = 0u;
    uint8_t noise[11] = { 0x00u, 0xA5u, 0x01u, 0x02u, 0xA5u, 0x01u, 0x00u, 0x64u, 0x00u, 0xC8u, 0xADu };
    for (int i = 0; i < 11; i++)
        usb9_uart_kvm_feed_byte(&st, noise[i], 0u);
    /* Second embedded frame has chk = 0x01^0x00^0x64^0x00^0xC8 = 0xAD -> valid! */
    assert(g_evt_cnt == 1u);
    assert(g_evts[0].type == USB_HID_EVT_MOUSE && g_evts[0].dx == 100 && g_evts[0].dy == 200);

    printf("PASS: test_uart_kvm (abs/rel mouse, keymap/ascii/startup-R, cmd+opt hold, power, release, resync)\n");
    return 0;
}
