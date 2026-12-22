/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared Classic HFS Quick-Formatter (freestanding 68k + host testable) */

#ifndef PANOMAC_HFS_FMT_H
#define PANOMAC_HFS_FMT_H

#include <stdint.h>

typedef int (*hfs_write_fn)(uint32_t lba, const void *buf512, void *ctx);

/* Writes a clean empty HFS volume with a root directory named `vol_name`
 * (truncated to 27 chars) across `total_blocks` 512-byte sectors.
 * Returns 0 on success or negative on write failure / invalid parameters.
 */
int hfs_quick_format(uint32_t total_blocks, const char *vol_name,
                     uint32_t mac_time, hfs_write_fn write_sec, void *ctx);

#endif /* PANOMAC_HFS_FMT_H */
