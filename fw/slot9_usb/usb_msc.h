/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-testable USB Mass Storage BOT/UFI, Apple Partition Map, and SCSI TIB Engine */

#ifndef USB_MSC_H
#define USB_MSC_H

#include "usb9_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define USB9_MAX_APM_PARTS 12u

typedef struct {
    uint32_t start_lba;
    uint32_t block_count;
} usb_apm_part_t;

typedef int (*usb_apm_read_fn)(void *ctx, uint32_t lba, uint8_t buf[512]);

typedef struct {
    uint8_t       *cur;
    uint32_t       elem_off;
    uint32_t       steps;
    uint32_t       loop_rem[4];
    uint8_t       *loop_ptr[4];
    uint8_t        loop_depth;
} usb_tib_cursor_t;

void usb_msc_build_cbw(uint8_t cbw[31], uint32_t tag, uint32_t data_len,
                       uint8_t dir_in, const uint8_t *cdb, uint8_t cdb_len);
int  usb_msc_check_csw(const uint8_t csw[13], uint32_t expect_tag);
int  usb_msc_parse_apm_entry(const uint8_t blk[512], uint32_t *out_start,
                             uint32_t *out_count, uint32_t *out_map_entries);
uint8_t usb_msc_has_ddm_driver(const uint8_t blk0[512], uint32_t disk_blocks);
uint8_t usb_msc_collect_apm_parts(usb_apm_read_fn read_blk, void *ctx,
                                  uint8_t sec_buf[512], uint32_t disk_blocks,
                                  usb_apm_part_t *out_parts, uint8_t max_parts);
uint32_t usb_scsi_tib_measure(const uint8_t *tib_ptr);
void usb_scsi_tib_init(usb_tib_cursor_t *c, uint8_t *tib_ptr);
int  usb_scsi_tib_step(usb_tib_cursor_t *c, uint8_t *buf, uint32_t max_bytes,
                       uint8_t is_write, uint32_t *out_bytes);
int  usb_scsi_run_tib(uint8_t *tib_ptr, uint8_t *xfer_buf, uint32_t max_len,
                      uint8_t is_write, uint32_t *out_bytes);

#ifndef HOST_UNIT_TEST
int     usb_msc_scsi_cmd(usb9_state_t *st, usb_msc_drive_t *drv,
                         const uint8_t *cdb, uint8_t cdb_len,
                         void *data, uint32_t data_len, uint8_t dir_in);
uint8_t usb_msc_scan_apm(usb9_state_t *st, usb_msc_drive_t *drv,
                         usb_apm_part_t *out_parts, uint8_t max_parts);
void    usb_msc_refresh_apm(usb9_state_t *st, usb_msc_drive_t *drv);
int     usb_msc_init_drive(usb9_state_t *st, usb_msc_drive_t *drv, uint8_t dev_idx,
                           usb_apm_part_t *out_parts, uint8_t max_parts,
                           uint8_t *out_part_count);
int     usb_msc_poll_ufi_media(usb9_state_t *st, usb_msc_drive_t *drv);
int     usb_msc_rw_blocks(usb9_state_t *st, usb_msc_drive_t *drv,
                          uint32_t lba, uint32_t count, void *buf, uint8_t dir_in);
#endif

#ifdef __cplusplus
}
#endif

#endif /* USB_MSC_H */
