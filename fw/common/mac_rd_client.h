/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared Classic Mac OS Device/File Manager Helpers for Slot $9 RAM Disk */

#ifndef PANOMAC_MAC_RD_CLIENT_H
#define PANOMAC_MAC_RD_CLIENT_H

#include <stdint.h>
#include "hfs_fmt.h"

#define PMRD_MAGIC           0x504D5244u
#define PANOMAC_CS_RD_INFO   0x5010u
#define PANOMAC_CS_RD_ENABLE 0x5011u
#define PANOMAC_CS_RD_RELOAD 0x5012u

#define RD_FLG_ACTIVE        (1u << 0)
#define RD_FLG_FLASH_PREFILL (1u << 1)
#define RD_FLG_MOUNTED       (1u << 2)
#define RD_FLG_FLASH_HAS_IMG (1u << 3)
#define RD_FLG_IS_BOOT       (1u << 4)

#define MAC_TIME_SEC         (*(volatile uint32_t *)0x020Cu)

typedef struct {
    int16_t  ref_num;
    int16_t  drv_num;
    uint16_t blocks;
    uint16_t flash_blocks;
    uint8_t  flags;
} mac_rd_info_t;

typedef struct {
    int16_t ref_num;
    int16_t drv_num;
} mac_rd_io_ctx_t;

static inline int16_t mac_pb_open(const uint8_t *pname, int16_t *ref_out)
{
    uint8_t pb[52];
    for (uint32_t i = 0u; i < 52u; i++)
        pb[i] = 0u;
    *(const uint8_t **)(pb + 18u) = pname;
    pb[27] = 0u; /* fsCurPerm */
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)pb;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA000\n\t" /* _Open */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    if ((int16_t)d0 == 0 && ref_out)
        *ref_out = *(int16_t *)(pb + 24u);
    return (int16_t)d0;
}

static inline int16_t mac_pb_ctl_status(int16_t ref_num, uint16_t cs, uint8_t *param22, uint8_t is_ctl)
{
    uint8_t pb[52];
    for (uint32_t i = 0u; i < 52u; i++)
        pb[i] = 0u;
    *(int16_t *)(pb + 24u)  = ref_num;
    *(uint16_t *)(pb + 26u) = cs;
    if (param22) {
        for (uint32_t i = 0u; i < 22u; i++)
            pb[28u + i] = param22[i];
    }
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)pb;
    register uint32_t d0 __asm__("d0");
    if (is_ctl) {
        __asm__ volatile (
            ".short 0xA004\n\t" /* _Control */
            : "+a"(a0), "=d"(d0)
            :
            : "d1", "d2", "a1", "cc", "memory"
        );
    } else {
        __asm__ volatile (
            ".short 0xA005\n\t" /* _Status */
            : "+a"(a0), "=d"(d0)
            :
            : "d1", "d2", "a1", "cc", "memory"
        );
    }
    if (param22) {
        for (uint32_t i = 0u; i < 22u; i++)
            param22[i] = pb[28u + i];
    }
    return (int16_t)d0;
}

static inline int16_t mac_pb_rw_sec(int16_t ref_num, int16_t drv_num, uint32_t lba, void *buf512, uint8_t is_write)
{
    uint8_t pb[52];
    for (uint32_t i = 0u; i < 52u; i++)
        pb[i] = 0u;
    *(int16_t *)(pb + 22u)  = drv_num;
    *(int16_t *)(pb + 24u)  = ref_num;
    *(void **)(pb + 32u)    = buf512;
    *(uint32_t *)(pb + 36u) = 512u;
    *(int16_t *)(pb + 44u)  = 1; /* fsFromStart */
    *(uint32_t *)(pb + 46u) = lba << 9;
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)pb;
    register uint32_t d0 __asm__("d0");
    if (is_write) {
        __asm__ volatile (
            ".short 0xA003\n\t" /* _Write */
            : "+a"(a0), "=d"(d0)
            :
            : "d1", "d2", "a1", "cc", "memory"
        );
    } else {
        __asm__ volatile (
            ".short 0xA002\n\t" /* _Read */
            : "+a"(a0), "=d"(d0)
            :
            : "d1", "d2", "a1", "cc", "memory"
        );
    }
    return (int16_t)d0;
}

static inline int16_t mac_mount_vol(int16_t drv_num)
{
    uint8_t pb[52];
    for (uint32_t i = 0u; i < 52u; i++)
        pb[i] = 0u;
    *(int16_t *)(pb + 22u) = drv_num;
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)pb;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA00F\n\t" /* _MountVol */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return (int16_t)d0;
}

static inline int16_t mac_unmount_vol(int16_t drv_num)
{
    int16_t vref = drv_num;
    uint8_t mmu32 = (*(volatile uint8_t *)0x0CB2u) != 0u;
    uintptr_t q = (uintptr_t)(*(volatile uint32_t *)0x0358u);
    for (uint32_t steps = 0u; steps < 32u; steps++) {
        if (!mmu32)
            q &= 0x00FFFFFFu;
        if (q == 0u || q == 0x00FFFFFFu)
            break;
        const uint8_t *v = (const uint8_t *)q;
        if (*(const int16_t *)(v + 72u) == drv_num) {
            vref = *(const int16_t *)(v + 78u);
            break;
        }
        q = (uintptr_t)(*(const uint32_t *)v);
    }

    uint8_t pb[52];
    for (uint32_t i = 0u; i < 52u; i++)
        pb[i] = 0u;
    *(int16_t *)(pb + 22u) = vref;
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)pb;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA00E\n\t" /* _UnmountVol */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return (int16_t)d0;
}

static inline int mac_rd_write_cb(uint32_t lba, const void *buf512, void *ctx)
{
    const mac_rd_io_ctx_t *io = (const mac_rd_io_ctx_t *)ctx;
    uint8_t tmp[512];
    const uint8_t *s = (const uint8_t *)buf512;
    for (uint32_t i = 0u; i < 512u; i++)
        tmp[i] = s[i];
    return (mac_pb_rw_sec(io->ref_num, io->drv_num, lba, tmp, 1u) == 0) ? 0 : -1;
}

static inline int mac_rd_query_info(int16_t ref_num, mac_rd_info_t *out)
{
    uint8_t p[22];
    for (uint32_t i = 0u; i < 22u; i++)
        p[i] = 0u;
    if (mac_pb_ctl_status(ref_num, PANOMAC_CS_RD_INFO, p, 0u) != 0)
        return -1;
    if (*(uint32_t *)p != PMRD_MAGIC)
        return -1;
    out->ref_num      = ref_num;
    out->blocks       = *(uint16_t *)(p + 4u);
    out->flags        = p[6];
    out->drv_num      = *(int16_t *)(p + 8u);
    out->flash_blocks = *(uint16_t *)(p + 10u);
    return 0;
}

static inline int mac_rd_enable(int16_t ref_num, uint16_t want_blocks, int16_t *drv_out, uint16_t *blks_out)
{
    uint8_t p[22];
    for (uint32_t i = 0u; i < 22u; i++)
        p[i] = 0u;
    *(uint16_t *)p = want_blocks;
    if (mac_pb_ctl_status(ref_num, PANOMAC_CS_RD_ENABLE, p, 1u) != 0)
        return -1;
    if (drv_out)  *drv_out  = *(int16_t *)(p + 0u);
    if (blks_out) *blks_out = *(uint16_t *)(p + 2u);
    return 0;
}

static inline int16_t mac_rd_mount_or_format(int16_t ref_num, uint16_t want_blocks, uint8_t force_format)
{
    int16_t drv_num = 0;
    uint16_t blks = 0u;
    if (mac_rd_enable(ref_num, want_blocks, &drv_num, &blks) != 0 || drv_num <= 0 || blks == 0u)
        return -56;

    uint8_t do_fmt = force_format;
    if (!do_fmt) {
        uint8_t sec[512];
        if (mac_pb_rw_sec(ref_num, drv_num, 2u, sec, 0u) != 0 || *(uint16_t *)sec != 0x4244u)
            do_fmt = 1u;
    }
    if (do_fmt) {
        mac_rd_io_ctx_t io = { ref_num, drv_num };
        if (hfs_quick_format(blks, "PanoRAM", MAC_TIME_SEC, mac_rd_write_cb, &io) != 0)
            return -20;
    }
    return mac_mount_vol(drv_num);
}

#endif /* PANOMAC_MAC_RD_CLIENT_H */
