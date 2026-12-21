/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-testable USB Mass Storage BOT/UFI, Apple Partition Map, and SCSI TIB Engine */

#ifndef USB_MSC_H
#define USB_MSC_H

#include "usb9_state.h"

#ifdef __cplusplus
extern "C" {
#endif

void usb_msc_build_cbw(uint8_t cbw[31], uint32_t tag, uint32_t data_len,
                       uint8_t dir_in, const uint8_t *cdb, uint8_t cdb_len);
int  usb_msc_check_csw(const uint8_t csw[13], uint32_t expect_tag);
int  usb_msc_parse_apm_entry(const uint8_t blk[512], uint32_t *out_start,
                             uint32_t *out_count, uint32_t *out_map_entries);
int  usb_scsi_run_tib(const uint8_t *tib_ptr, uint8_t *xfer_buf, uint32_t max_len,
                      uint8_t is_write, uint32_t *out_bytes);

#ifndef HOST_UNIT_TEST
int  usb_msc_scsi_cmd(usb9_state_t *st, usb_msc_drive_t *drv,
                      const uint8_t *cdb, uint8_t cdb_len,
                      void *data, uint32_t data_len, uint8_t dir_in);
int  usb_msc_init_drive(usb9_state_t *st, usb_msc_drive_t *drv, uint8_t dev_idx);
int  usb_msc_poll_ufi_media(usb9_state_t *st, usb_msc_drive_t *drv);
int  usb_msc_rw_blocks(usb9_state_t *st, usb_msc_drive_t *drv,
                       uint32_t lba, uint32_t count, void *buf, uint8_t dir_in);
#endif

#ifdef __cplusplus
}
#endif

#endif /* USB_MSC_H */
