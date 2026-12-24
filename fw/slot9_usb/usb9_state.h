/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared state structures and Mac/MMU register helpers for Slot $9 .PanoUSB9 */

#ifndef USB9_STATE_H
#define USB9_STATE_H

#include <stdint.h>
#include "../common/panomac_dbg.h"
#include "usb_floppy_cache.h"

#define USB_SPEED_FULL 0u
#define USB_SPEED_LOW  1u
#define USB_SPEED_HIGH 2u

#define USB_MAX_DEVS      8u
#define USB_MAX_HID_EPS   6u
#define USB9_MAX_HID_CTXS 6u
#define USB9_MAX_DRIVES   12u

#define HID_MAX_REPORTS     5u
#define HID_MAX_BUTTONS     8u
#define HID_MAX_KEY_ARRAY   16u
#define HID_MAX_ACTIVE_KEYS 16u

#define HID_CAP_KEYBOARD      (1u << 0)
#define HID_CAP_MOUSE_REL     (1u << 1)
#define HID_CAP_TABLET_ABS    (1u << 2)
#define HID_CAP_BOOT_FALLBACK (1u << 3)

typedef struct {
    uint8_t  iface;
    uint8_t  subclass;
    uint8_t  proto;
    uint8_t  ep_in;
    uint8_t  interval;
    uint8_t  dt_in;
    uint16_t mps_in;
    uint16_t rdesc_len;
} usb_hid_ep_t;

typedef struct {
    uint8_t      addr;
    uint8_t      speed;
    uint8_t      parent_addr;
    uint8_t      parent_port;
    uint8_t      tt_hub;
    uint8_t      tt_port;
    uint8_t      is_hub;
    uint8_t      hub_ports;
    uint8_t      ep0_mps;
    uint16_t     vid;
    uint16_t     pid;

    /* Mass Storage BOT / UFI interface */
    uint8_t      has_msc;
    uint8_t      msc_iface;
    uint8_t      msc_subclass;
    uint8_t      msc_proto;
    uint8_t      msc_ep_in;
    uint8_t      msc_ep_out;
    uint8_t      msc_ep_int;
    uint8_t      msc_interval;
    uint16_t     msc_mps_in;
    uint16_t     msc_mps_out;
    uint16_t     msc_mps_int;
    uint8_t      msc_dt_in;
    uint8_t      msc_dt_out;
    uint8_t      msc_dt_int;

    /* HID interfaces */
    uint8_t      has_hid;
    uint8_t      hid_ep_count;
    usb_hid_ep_t hid_eps[USB_MAX_HID_EPS];
} usb_device_t;

typedef struct {
    uint32_t     chip_id;
    uint8_t      dcm_locked;
    uint8_t      has_hw_swap;
    uint8_t      has_hw_dma;
    uint8_t      root_connected;
    uint8_t      root_enabled;
    uint8_t      root_speed;
    uint32_t     portsc1;
    uint8_t      dev_count;
    int8_t       msc_idx;
    int8_t       hid_idx;
    uint32_t     last_dw3;
    uint32_t     int_active_mask;
    uint32_t     int_done_latch;
    uint8_t      hp_dev_idx;
    uint8_t      hp_port;
    usb_device_t devs[USB_MAX_DEVS];
} usb_bus_state_t;

typedef struct {
    uint8_t  present;
    uint16_t bit_offset;
    uint8_t  bit_size;
    uint8_t  is_signed;
    int32_t  logical_min;
    int32_t  logical_max;
} hid_field_t;

typedef struct {
    uint8_t     report_id;
    uint8_t     kinds;
    uint16_t    total_bits;

    uint8_t     has_mod_bits;
    uint16_t    mod_bit_offset;
    uint8_t     key_array_count;
    uint16_t    key_array_bit_offset;
    uint8_t     nkro_present;
    uint8_t     nkro_usage_min;
    uint16_t    nkro_bit_offset;
    uint16_t    nkro_bit_count;

    uint8_t     button_count;
    uint16_t    button_bit_offset[HID_MAX_BUTTONS];
    hid_field_t rel_x;
    hid_field_t rel_y;
    hid_field_t abs_x;
    hid_field_t abs_y;
    hid_field_t wheel_v;
    hid_field_t tip_switch;
} hid_input_report_t;

typedef struct {
    uint8_t            valid;
    uint8_t            is_boot;
    uint8_t            has_report_ids;
    uint8_t            cap_flags;
    uint8_t            report_count;
    hid_input_report_t reports[HID_MAX_REPORTS];

    uint8_t            has_led_out;
    uint8_t            led_report_id;
    uint16_t           led_out_bits;
    uint16_t           led_bit_offset[5];
} hid_device_caps_t;

typedef struct {
    hid_device_caps_t caps;
    uint8_t           active_mods;
    uint8_t           active_key_count;
    uint8_t           active_keys[HID_MAX_ACTIVE_KEYS];
    uint8_t           last_buttons;
    uint16_t          screen_w;
    uint16_t          screen_h;
} hid_input_state_t;

typedef struct {
    uint8_t           active;
    uint8_t           dev_idx;
    uint8_t           ep_idx;
    uint8_t           slot;
    hid_input_state_t hid;
} usb9_hid_ctx_t;

/* 20-byte Macintosh Drive Queue Element with 4-byte flags prefix */
typedef struct __attribute__((packed)) {
    uint8_t  write_prot; /* -4: bit7=1 write protected */
    uint8_t  disk_in_plc;/* -3: 1/2=disk in place, 8=nonejectable */
    uint8_t  drv_inst;   /* -2: 1=installed */
    uint8_t  two_side;   /* -1: bit7=1 double-sided */
    uint32_t qLink;      /* +0 */
    int16_t  qType;      /* +4 (= 1) */
    int16_t  dQDrive;    /* +6 */
    int16_t  dQRefNum;   /* +8 */
    int16_t  dQFSID;     /* +10 (= 0 HFS/MFS) */
    uint16_t dQDrvSz;    /* +12 low 16 bits of blocks */
    uint16_t dQDrvSz2;   /* +14 high 16 bits of blocks */
} mac_drv_qel_t;

typedef struct usb_msc_drive {
    uint8_t       active;
    uint8_t       dev_idx;
    uint8_t       is_ufi;
    uint8_t       is_cbi;
    uint8_t       is_romdisk;
    uint8_t       has_scsi_driver;
    uint8_t       ready;
    uint8_t       write_prot;
    uint8_t       media_present;
    uint8_t       ejected;
    uint8_t       scsi_id;
    uint8_t       part_index;
    uint8_t       parent_addr;
    uint8_t       parent_port;
    uint8_t       ufi_max_chunk;
    uint8_t       last_sense_key;
    uint8_t       last_sense_asc;
    uint16_t      vid;
    uint16_t      pid;
    int16_t       drv_num;
    uint32_t      tag;
    uint32_t      block_count;
    uint32_t      block_size;
    uint32_t      part_lba;
    uint32_t      part_blocks;
    char          vendor[9];
    char          product[17];
    char          rev[5];
    mac_drv_qel_t dqe;
} usb_msc_drive_t;

typedef struct {
    uint8_t  busy;
    int8_t   selected_id;
    int8_t   drive_idx;
    uint8_t  cdb_len;
    uint8_t  cdb[16];
    uint8_t  cmd_pending;
    uint8_t  lun;
    uint8_t  resp_active;
    uint8_t  sense_key;
    uint8_t  sense_asc;
    uint8_t  dbg_unk_logs;
    uint8_t  rd_boot_defer_scsi;
    uint16_t phase;
    uint16_t resp_len;
    uint16_t resp_off;
    int16_t  last_stat;
    int16_t  last_msg;
    uint32_t orig_dispatch;
    uint32_t patched_dispatch;
    uint16_t stub[6];
    uint8_t  resp_buf[160];
} usb9_scsi_ctx_t;

struct usb9_state;

typedef struct __attribute__((packed)) {
    uint32_t           qLink;
    int16_t            qType;
    uint32_t           vblAddr;
    int16_t            vblCount;
    int16_t            vblPhase;
    struct usb9_state *st;
} usb9_vbl_task_t;

typedef struct {
    uint8_t buf[7];
    uint8_t pos;
    uint8_t mods;
    uint8_t cmd_opt_hold;
    uint8_t r_seen;
    uint8_t held_cnt;
    uint8_t held_usages[8];
} usb9_uart_kvm_t;

typedef struct usb9_state {
    uint32_t         magic;
    uint8_t          slot;
    uint8_t          open_ok;
    uint8_t          usb_ready;
    volatile uint8_t in_poll;
    uint8_t          mouse_btn_down;
    int16_t          driver_refnum;
    uint16_t         hotplug_div;
    uint32_t         poll_count;
    uint8_t          held_usage;
    uint8_t          held_vk;
    uint8_t          held_ascii;
    uint8_t          held_valid;
    uint32_t         next_repeat_tick;
    uint8_t          boot_mount_idx;
    uint8_t          boot_mount_div;
    uint8_t          pwr_btn_pending;
    uint8_t          sd_installed;
    uint8_t          rd_registered;
    uint8_t          rd_prompt_drawn;
    uint8_t          rd_idle_vbls;
    uint8_t          scsi_led_ticks;
    uint8_t          ufi_poll_div;
    uint32_t         scsi_boot_misses;
    uint32_t         last_scsi_misses;
    uint32_t         pram_save_tick;
    uint8_t          in_gne;
    uint8_t          pram_sw_dirty;
    uint32_t         orig_gne;
    uint16_t         gne_stub[6];
    uint16_t         sd_stub[6];
    usb9_vbl_task_t  vbl;
    usb_bus_state_t  bus;
    uint8_t          hid_ctx_count;
    usb9_hid_ctx_t   hid_ctxs[USB9_MAX_HID_CTXS];
    uint8_t          drive_count;
    usb_msc_drive_t  drives[USB9_MAX_DRIVES];
    usb9_scsi_ctx_t  scsi;
    usb9_fcache_t    fcache;
    usb9_uart_kvm_t  kvm;
    uint32_t         rd_icon[69];
    uint8_t          rx_buf[64];
    uint8_t          sec_buf[512];
} usb9_state_t;

static inline uint8_t usb9_mmu32(void)
{
    return (*(volatile uint8_t *)0x0CB2U) != 0U;
}

static inline uint32_t usb9_slot_base(uint8_t slot)
{
    return usb9_mmu32() ? (0xF0000000U | ((uint32_t)slot << 24))
                        : ((uint32_t)slot << 20);
}

#if defined(__m68k__) && !defined(HOST_UNIT_TEST)
uint32_t usb9_sys_base(void);
uint32_t usb9_gpio_base(void);
uint8_t  usb9_vol_mounted(void);
#else
static inline uint32_t usb9_sys_base(void)
{
    return 0U;
}

static inline uint32_t usb9_gpio_base(void)
{
    return 0U;
}

static inline uint8_t usb9_vol_mounted(void)
{
    return 0U;
}
#endif

#define USB9_SCSI_LED_HOLD_TICKS 15U /* >= 0.25 s at 60.15 Hz VBL */

void usb9_led_scsi_io(usb9_state_t *st, uint8_t is_write);
void usb9_uart_kvm_feed_byte(usb9_state_t *st, uint8_t b, uint8_t mouse_only);
void usb9_uart_kvm_poll(usb9_state_t *st, uint8_t mouse_only);
uint8_t usb9_uart_kvm_check_r(usb9_state_t *st);

/* Host Controller API */
int  usb_isp1760_init(usb9_state_t *st);
int  usb_scan_bus(usb9_state_t *st);
int  usb_poll_hotplug(usb9_state_t *st);
int  usb_ctrl_xfer(usb9_state_t *st, const usb_device_t *dev,
                   uint8_t bmRequestType, uint8_t bRequest,
                   uint16_t wValue, uint16_t wIndex,
                   void *data, uint16_t wLength);
int  usb_bulk_xfer(usb9_state_t *st, usb_device_t *dev, uint8_t ep, uint8_t dir_in,
                   uint16_t mps, uint8_t *dt_io, void *data, uint32_t len);
int  usb_int_in_arm_slot(usb9_state_t *st, usb_device_t *dev, uint8_t ep_idx, uint8_t slot);
int  usb_int_in_poll_slot(usb9_state_t *st, usb_device_t *dev, uint8_t ep_idx, uint8_t slot,
                          void *buf, uint16_t max_len);
int  usb_int_in_xfer_once(usb9_state_t *st, usb_device_t *dev, uint8_t ep, uint16_t mps,
                          uint8_t interval, uint8_t *dt_io, void *buf, uint16_t len,
                          uint32_t timeout_ms);
void usb_int_in_clear_slots(usb9_state_t *st);
void usb_delay_ms(uint32_t ms);
#if PANOMAC_UART_DEBUG
void             usb_uart_puts(const char *s);
void             usb_uart_hex(uint32_t v, uint8_t digits);
void             usb_uart_dec(uint32_t v);
#else
#define usb_uart_puts(s)   ((void)0)
#define usb_uart_hex(v, d) ((void)0)
#define usb_uart_dec(v)    ((void)0)
#endif
int              usb9_romdisk_rw(uint32_t lba, uint32_t blocks, void *buf, uint8_t is_write);
void             usb9_poll_mouse_now(usb9_state_t *st);
uint8_t          usb9_spi_xfer8(uint8_t v);
uint32_t         usb9_spi_xfer32(uint32_t v);
uint8_t          usb9_spi_read_jedec_4mb(void);
void             usb9_spi_read_words(uint32_t flash_off, uint32_t *dst, uint32_t nwords);
usb_msc_drive_t *usb9_register_romdisk_drive(usb9_state_t *st, uint32_t rd_blocks);
uint8_t          usb9_drive_is_mounted(int16_t drv_num);

#endif /* USB9_STATE_H */
