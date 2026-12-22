/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 2 MB Slot $9 Paged LPDDR Floppy Read-Ahead & Write-Back Cache */

#ifndef USB_FLOPPY_CACHE_H
#define USB_FLOPPY_CACHE_H

#include <stdint.h>

#define FCACHE_MAX_SECTORS  2880u
#define FCACHE_BITMAP_BYTES (FCACHE_MAX_SECTORS / 8u) /* 360 B */
#define FCACHE_PAGE_REG_OFF 0x4000Cu
#define FCACHE_WIN_OFF      0x80000u
#define FCACHE_SCRATCH_PAGE 7u

typedef struct {
    uint8_t  hw_ok;
    int8_t   drive_idx;
    uint16_t spt;
    uint16_t total_blocks;
    uint16_t dirty_count;
    uint16_t idle_ticks;
    uint8_t  valid[FCACHE_BITMAP_BYTES];
    uint8_t  dirty[FCACHE_BITMAP_BYTES];
} usb9_fcache_t;

struct usb9_state;
struct usb_msc_drive;

void usb9_fcache_probe(struct usb9_state *st);
void usb9_fcache_invalidate(struct usb9_state *st, uint8_t warn_dirty);
int  usb9_fcache_rw(struct usb9_state *st, struct usb_msc_drive *drv,
                    uint32_t lba, uint32_t blocks, void *buf, uint8_t is_write);
int  usb9_fcache_flush(struct usb9_state *st, struct usb_msc_drive *drv, uint8_t max_runs);
void usb9_fcache_vbl_tick(struct usb9_state *st);

#endif /* USB_FLOPPY_CACHE_H */
