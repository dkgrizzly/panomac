/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host unit testbench for fw/slot9_usb/usb_hid.c */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../fw/slot9_usb/usb_hid.h"

/* Composite Wireless Keyboard (Report ID 1) + Mouse (Report ID 2) descriptor */
static const uint8_t k_composite_rdesc[] = {
    /* Collection 1: Keyboard (Report ID 1) */
    0x05, 0x01, /* Usage Page (Generic Desktop) */
    0x09, 0x06, /* Usage (Keyboard) */
    0xA1, 0x01, /* Collection (Application) */
    0x85, 0x01, /*   Report ID (1) */
    0x05, 0x07, /*   Usage Page (Keyboard/Keypad) */
    0x19, 0xE0, /*   Usage Min (224) */
    0x29, 0xE7, /*   Usage Max (231) */
    0x15, 0x00, /*   Logical Min (0) */
    0x25, 0x01, /*   Logical Max (1) */
    0x75, 0x01, /*   Report Size (1) */
    0x95, 0x08, /*   Report Count (8) */
    0x81, 0x02, /*   Input (Data,Var,Abs) */
    0x95, 0x06, /*   Report Count (6) */
    0x75, 0x08, /*   Report Size (8) */
    0x15, 0x00, /*   Logical Min (0) */
    0x25, 0x65, /*   Logical Max (101) */
    0x19, 0x00, /*   Usage Min (0) */
    0x29, 0x65, /*   Usage Max (101) */
    0x81, 0x00, /*   Input (Data,Array) */
    0xC0,       /* End Collection */

    /* Collection 2: Mouse (Report ID 2) */
    0x05, 0x01, /* Usage Page (Generic Desktop) */
    0x09, 0x02, /* Usage (Mouse) */
    0xA1, 0x01, /* Collection (Application) */
    0x85, 0x02, /*   Report ID (2) */
    0x09, 0x01, /*   Usage (Pointer) */
    0xA1, 0x00, /*   Collection (Physical) */
    0x05, 0x09, /*     Usage Page (Button) */
    0x19, 0x01, /*     Usage Min (1) */
    0x29, 0x03, /*     Usage Max (3) */
    0x15, 0x00, /*     Logical Min (0) */
    0x25, 0x01, /*     Logical Max (1) */
    0x95, 0x03, /*     Report Count (3) */
    0x75, 0x01, /*     Report Size (1) */
    0x81, 0x02, /*     Input (Data,Var,Abs) */
    0x95, 0x01, /*     Report Count (1) */
    0x75, 0x05, /*     Report Size (5) */
    0x81, 0x01, /*     Input (Const) */
    0x05, 0x01, /*     Usage Page (Generic Desktop) */
    0x09, 0x30, /*     Usage (X) */
    0x09, 0x31, /*     Usage (Y) */
    0x09, 0x38, /*     Usage (Wheel) */
    0x15, 0x81, /*     Logical Min (-127) */
    0x25, 0x7F, /*     Logical Max (127) */
    0x75, 0x08, /*     Report Size (8) */
    0x95, 0x03, /*     Report Count (3) */
    0x81, 0x06, /*     Input (Data,Var,Rel) */
    0xC0,       /*   End Collection */
    0xC0        /* End Collection */
};

/* Logitech Unifying Receiver Interface 1-style multi-report descriptor:
 * Report ID 2: 16 buttons + 12-bit signed X/Y + 8-bit Wheel + 8-bit AC Pan
 * Report ID 3: Consumer Control input
 * Report ID 4: System Control input
 */
static const uint8_t k_unifying_rdesc[] = {
    /* Collection 1: Mouse (Report ID 2) */
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x02,       /* Usage (Mouse) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, 0x02,       /*   Report ID (2) */
    0x09, 0x01,       /*   Usage (Pointer) */
    0xA1, 0x00,       /*   Collection (Physical) */
    0x05, 0x09,       /*     Usage Page (Button) */
    0x19, 0x01,       /*     Usage Min (1) */
    0x29, 0x10,       /*     Usage Max (16) */
    0x15, 0x00,       /*     Logical Min (0) */
    0x25, 0x01,       /*     Logical Max (1) */
    0x95, 0x10,       /*     Report Count (16) */
    0x75, 0x01,       /*     Report Size (1) */
    0x81, 0x02,       /*     Input (Data,Var,Abs) */
    0x05, 0x01,       /*     Usage Page (Generic Desktop) */
    0x16, 0x01, 0xF8, /*     Logical Min (-2047) */
    0x26, 0xFF, 0x07, /*     Logical Max (2047) */
    0x75, 0x0C,       /*     Report Size (12) */
    0x95, 0x02,       /*     Report Count (2) */
    0x09, 0x30,       /*     Usage (X) */
    0x09, 0x31,       /*     Usage (Y) */
    0x81, 0x06,       /*     Input (Data,Var,Rel) */
    0x15, 0x81,       /*     Logical Min (-127) */
    0x25, 0x7F,       /*     Logical Max (127) */
    0x75, 0x08,       /*     Report Size (8) */
    0x95, 0x01,       /*     Report Count (1) */
    0x09, 0x38,       /*     Usage (Wheel) */
    0x81, 0x06,       /*     Input (Data,Var,Rel) */
    0x05, 0x0C,       /*     Usage Page (Consumer) */
    0x0A, 0x38, 0x02, /*     Usage (AC Pan) */
    0x95, 0x01,       /*     Report Count (1) */
    0x81, 0x06,       /*     Input (Data,Var,Rel) */
    0xC0,             /*   End Collection */
    0xC0,             /* End Collection */

    /* Collection 2: Consumer Control (Report ID 3) */
    0x05, 0x0C,       /* Usage Page (Consumer) */
    0x09, 0x01,       /* Usage (Consumer Control) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, 0x03,       /*   Report ID (3) */
    0x75, 0x10,       /*   Report Size (16) */
    0x95, 0x02,       /*   Report Count (2) */
    0x15, 0x01,       /*   Logical Min (1) */
    0x26, 0xFF, 0x02, /*   Logical Max (767) */
    0x19, 0x01,       /*   Usage Min (1) */
    0x2A, 0xFF, 0x02, /*   Usage Max (767) */
    0x81, 0x00,       /*   Input (Data,Array) */
    0xC0,             /* End Collection */

    /* Collection 3: System Control (Report ID 4) */
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x80,       /* Usage (System Control) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, 0x04,       /*   Report ID (4) */
    0x75, 0x02,       /*   Report Size (2) */
    0x95, 0x01,       /*   Report Count (1) */
    0x15, 0x01,       /*   Logical Min (1) */
    0x25, 0x03,       /*   Logical Max (3) */
    0x09, 0x81,       /*   Usage (System Power Down) */
    0x09, 0x82,       /*   Usage (System Sleep) */
    0x09, 0x83,       /*   Usage (System Wake Up) */
    0x81, 0x00,       /*   Input (Data,Array) */
    0x75, 0x06,       /*   Report Size (6) */
    0x81, 0x01,       /*   Input (Const) */
    0xC0              /* End Collection */
};

int main(void)
{
    /* 1. Keymap & ASCII sanity */
    assert(usb_hid_usage_to_mac_vk(0x04u) == 0x00u); /* 'a' */
    assert(usb_hid_usage_to_mac_vk(0xE1u) == 0x38u); /* LShift */
    assert(usb_hid_usage_to_mac_vk(0x28u) == 0x24u); /* Return */
    assert(usb_hid_usage_to_mac_vk(0x50u) == 0x7Bu); /* Left */
    assert(usb_hid_mac_ascii(0x04u, 0x00u) == 'a');
    assert(usb_hid_mac_ascii(0x04u, 0x02u) == 'A');
    assert(usb_hid_mac_ascii(0x1Eu, 0x02u) == '!');
    assert(usb_hid_mac_ascii(0x06u, 0x01u) == 0x03u); /* Ctrl-C */
    assert(usb_hid_mac_ascii(0x28u, 0x00u) == 0x0Du); /* CR */

    /* 2. Boot Keyboard 6KRO + Shift + Phantom rejection */
    hid_device_caps_t kcaps;
    hid_input_state_t kst;
    hid_init_boot_keyboard(&kcaps);
    hid_input_state_init(&kst, &kcaps, 640u, 480u);

    usb_hid_mac_evt_t evs[16];
    const uint8_t rep_press[8] = {0x02u, 0x00u, 0x04u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u};
    uint32_t n = usb_hid_decode_report(&kst, rep_press, sizeof(rep_press), evs, 16u);
    assert(n == 2u);
    assert(evs[0].type == USB_HID_EVT_KEY && evs[0].down == 1u && evs[0].mac_vk == 0x38u && evs[0].is_mod == 1u);
    assert(evs[1].type == USB_HID_EVT_KEY && evs[1].down == 1u && evs[1].mac_vk == 0x00u && evs[1].ascii == 'A');

    const uint8_t rep_phantom[8] = {0x02u, 0x00u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u};
    n = usb_hid_decode_report(&kst, rep_phantom, sizeof(rep_phantom), evs, 16u);
    assert(n == 0u);
    assert(kst.active_key_count == 1u && kst.active_keys[0] == 0x04u);

    const uint8_t rep_rel[8] = {0};
    n = usb_hid_decode_report(&kst, rep_rel, sizeof(rep_rel), evs, 16u);
    assert(n == 2u);
    assert(evs[0].down == 0u && evs[0].mac_vk == 0x38u);
    assert(evs[1].down == 0u && evs[1].mac_vk == 0x00u);

    /* 3. Boot Mouse relative delta & buttons */
    hid_device_caps_t mcaps;
    hid_input_state_t mst;
    hid_init_boot_mouse(&mcaps);
    hid_input_state_init(&mst, &mcaps, 640u, 480u);

    const uint8_t m_move[4] = {0x01u, 40u, (uint8_t)(-15), 0x01u};
    n = usb_hid_decode_report(&mst, m_move, sizeof(m_move), evs, 16u);
    assert(n == 1u);
    assert(evs[0].type == USB_HID_EVT_MOUSE);
    assert(evs[0].buttons == 1u && evs[0].has_buttons == 1u);
    assert(evs[0].has_motion == 1u && evs[0].dx == 40 && evs[0].dy == -15 && evs[0].wheel_v == 1);

    const uint8_t m_up[3] = {0x00u, 0x00u, 0x00u};
    n = usb_hid_decode_report(&mst, m_up, sizeof(m_up), evs, 16u);
    assert(n == 1u);
    assert(evs[0].buttons == 0u && evs[0].has_buttons == 1u && evs[0].has_motion == 0u);

    /* 4. Non-boot Composite HID Report Descriptor (Report IDs 1 & 2) */
    hid_device_caps_t ccaps;
    hid_input_state_t cst;
    assert(hid_parse_report_descriptor(k_composite_rdesc, (uint16_t)sizeof(k_composite_rdesc), &ccaps) == 0);
    assert(ccaps.valid == 1u && ccaps.has_report_ids == 1u && ccaps.report_count == 2u);
    assert((ccaps.cap_flags & (HID_CAP_KEYBOARD | HID_CAP_MOUSE_REL)) == (HID_CAP_KEYBOARD | HID_CAP_MOUSE_REL));
    hid_input_state_init(&cst, &ccaps, 640u, 480u);

    const uint8_t cid_k[8] = {0x01u, 0x00u, 0x05u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u}; /* Report ID 1: 'b' */
    n = usb_hid_decode_report(&cst, cid_k, sizeof(cid_k), evs, 16u);
    assert(n == 1u && evs[0].type == USB_HID_EVT_KEY && evs[0].mac_vk == 0x0Bu && evs[0].ascii == 'b');

    const uint8_t cid_m[5] = {0x02u, 0x01u, 0x10u, 0xECu, 0x00u}; /* Report ID 2: btn1, dx=+16, dy=-20 */
    n = usb_hid_decode_report(&cst, cid_m, sizeof(cid_m), evs, 16u);
    assert(n == 1u && evs[0].type == USB_HID_EVT_MOUSE && evs[0].buttons == 1u && evs[0].dx == 16 && evs[0].dy == -20);

    /* 5. Logitech Unifying 12-bit packed X/Y + Consumer/System Control composite descriptor */
    hid_device_caps_t ucaps;
    hid_input_state_t ust;
    assert(hid_parse_report_descriptor(k_unifying_rdesc, (uint16_t)sizeof(k_unifying_rdesc), &ucaps) == 0);
    assert(ucaps.valid == 1u && ucaps.has_report_ids == 1u && ucaps.report_count == 3u);
    assert(ucaps.reports[0].report_id == 2u);
    assert(ucaps.reports[0].rel_x.present == 1u && ucaps.reports[0].rel_x.bit_size == 12u);
    assert(ucaps.reports[0].rel_y.present == 1u && ucaps.reports[0].rel_y.bit_size == 12u);
    hid_input_state_init(&ust, &ucaps, 640u, 480u);

    const uint8_t uni_m1[8] = {0x02u, 0x01u, 0x00u, 0x0Au, 0xB0u, 0xFFu, 0x01u, 0x00u};
    n = usb_hid_decode_report(&ust, uni_m1, sizeof(uni_m1), evs, 16u);
    assert(n == 1u && evs[0].type == USB_HID_EVT_MOUSE);
    assert(evs[0].buttons == 1u && evs[0].has_buttons == 1u);
    assert(evs[0].dx == 10 && evs[0].dy == -5 && evs[0].wheel_v == 1);

    const uint8_t uni_m2[8] = {0x02u, 0x00u, 0x00u, 0x38u, 0xCFu, 0x12u, 0x00u, 0x00u};
    n = usb_hid_decode_report(&ust, uni_m2, sizeof(uni_m2), evs, 16u);
    assert(n == 1u && evs[0].type == USB_HID_EVT_MOUSE);
    assert(evs[0].buttons == 0u && evs[0].has_buttons == 1u);
    assert(evs[0].dx == -200 && evs[0].dy == 300 && evs[0].wheel_v == 0);

    const uint8_t uni_c[5] = {0x03u, 0xE9u, 0x00u, 0x00u, 0x00u};
    n = usb_hid_decode_report(&ust, uni_c, sizeof(uni_c), evs, 16u);
    assert(n == 0u);

    printf("PASS: test_usb_hid (keymap, boot kbd/mouse, composite + unifying rdesc)\n");
    return 0;
}
