/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-testable USB HID report parser, Macintosh virtual keymap, and decoder */

#ifndef USB_HID_H
#define USB_HID_H

#include "usb9_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define USB_HID_EVT_NONE  0u
#define USB_HID_EVT_KEY   1u
#define USB_HID_EVT_MOUSE 2u

typedef struct {
    uint8_t type;
    uint8_t down;
    uint8_t usage;
    uint8_t mac_vk;
    uint8_t ascii;
    uint8_t mods;
    uint8_t is_mod;
    uint8_t buttons;
    uint8_t has_motion;
    uint8_t has_buttons;
    uint8_t is_abs;
    int16_t dx;
    int16_t dy;
    int16_t wheel_v;
} usb_hid_mac_evt_t;

int      hid_parse_report_descriptor(const uint8_t *desc, uint16_t len, hid_device_caps_t *out);
void     hid_init_boot_keyboard(hid_device_caps_t *out);
void     hid_init_boot_mouse(hid_device_caps_t *out);
void     hid_input_state_init(hid_input_state_t *st, const hid_device_caps_t *caps,
                              uint16_t screen_w, uint16_t screen_h);

uint8_t  usb_hid_usage_to_mac_vk(uint8_t usage);
uint8_t  usb_hid_mac_ascii(uint8_t usage, uint8_t mods);
uint8_t  usb_hid_mac_ascii(uint8_t usage, uint8_t mods);

uint32_t usb_hid_decode_report(hid_input_state_t *st,
                               const uint8_t *report,
                               uint16_t len,
                               usb_hid_mac_evt_t *out_events,
                               uint32_t max_events);

#ifdef __cplusplus
}
#endif

#endif /* USB_HID_H */
