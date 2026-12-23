/* SPDX-License-Identifier: GPL-3.0-or-later */
/* On-Demand 4 MB Warm-Persistent RAM/ROM Disk & '?' Prompt Helper for Slot $9 */

#ifndef USB_RAMDISK_H
#define USB_RAMDISK_H

#include "usb9_state.h"

#define SYS_RD_BLKS_MASK    0x0000FFFFu
#define SYS_RD_FLAG_LOADED  (1u << 29)
#define SYS_RD_FLAG_FLASH   (1u << 30)
#define SYS_RD_FLAG_ACTIVE  (1u << 31)
#define SYS_RD_MAX_BLOCKS   8192u

#define PANOMAC_CS_RD_INFO   0x5010u
#define PANOMAC_CS_RD_ENABLE 0x5011u
#define PANOMAC_CS_RD_RELOAD 0x5012u

#ifdef HOST_UNIT_TEST
typedef uint8_t (*rd_stream_byte_fn)(void *ctx);
typedef uint8_t (*rd_mem_read_fn)(uint32_t pos, void *ctx);
typedef void    (*rd_mem_write_fn)(uint32_t pos, uint8_t val, void *ctx);

int usb9_lz4_decompress_stream(uint32_t src_len, uint32_t max_dst_len,
                               rd_stream_byte_fn src_next,
                               rd_mem_read_fn mem_rd,
                               rd_mem_write_fn mem_wr,
                               void *ctx);
#else
void    usb9_ramdisk_cold_init(void);
uint8_t usb9_ramdisk_has_hfs(usb9_state_t *st);
uint8_t usb9_check_r_key_startup(usb9_state_t *st);
int     usb9_ramdisk_load_from_flash(usb9_state_t *st);
void    usb9_ramdisk_init_icon(uint32_t out[69]);
void    usb9_ramdisk_on_key(usb9_state_t *st, uint8_t usage, uint8_t down);
void    usb9_ramdisk_vbl_prompt(usb9_state_t *st);
int16_t usb9_ramdisk_status_cs(usb9_state_t *st, uint16_t cs, uint8_t *pb);
int16_t usb9_ramdisk_ctl_cs(usb9_state_t *st, uint16_t cs, uint8_t *pb);
#endif

#endif /* USB_RAMDISK_H */
