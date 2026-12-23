/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared UI & Toolbox helpers for PanoMac Control Panel ('cdev') and Standalone App */

#ifndef PANOMAC_UI_H
#define PANOMAC_UI_H

#include <stdint.h>
#include "../common/mac_rd_client.h"

#define ITEM_LISTBOX     3
#define ITEM_STATUS      4
#define ITEM_SAVE_PRAM   5
#define ITEM_RESTART     6
#define ITEM_RD_STATUS   7
#define ITEM_RD_MOUNT    8
#define ITEM_RD_ERASE    9
#define ITEM_RD_RELOAD   10
#define ITEM_HINT        11
#define ITEM_QD_ACCEL    12
#define ITEM_UART_DBG    13
#define ITEM_HW_CURSOR   14

#define PMCF_MAGIC             0x504D4346u
#define PMQD_MAGIC             0x504D5144u
#define PANOMAC_CS_GET_CFG     0x5001u
#define PANOMAC_CS_SET_SENSE   0x5002u
#define PANOMAC_CS_SAVE_PRAM   0x5003u
#define PANOMAC_CS_SET_DBG     0x5004u
#define PANOMAC_CS_QD_GET      0x5010u
#define PANOMAC_CS_QD_SET      0x5011u
#define PANOMAC_CS_QD_HWCUR_GET 0x5012u
#define PANOMAC_CS_QD_HWCUR_SET 0x5013u
#define SD_RESTART             2u

typedef struct __attribute__((packed)) {
    int16_t top;
    int16_t left;
    int16_t bottom;
    int16_t right;
} mac_rect_t;

typedef struct __attribute__((packed)) {
    int16_t v;
    int16_t h;
} mac_point_t;

typedef struct {
    int16_t       ref_num;
    int16_t       qd_ref_num;
    int16_t       num_items;
    void         *dlog;
    void        **list_h;
    uint8_t       detected;
    uint8_t       qd_detected;
    uint8_t       qd_enabled;
    uint8_t       hwcur_enabled;
    uint8_t       dbg_avail;
    uint8_t       dbg_enabled;
    uint8_t       active_sense;
    uint8_t       saved_sense;
    uint8_t       pram_dirty;
    uint8_t       flash_ok;
    int16_t       sel_row;
    mac_rd_info_t rd;
} pcd_state_t;

static inline void **mac_new_handle_clear(uint32_t bytes)
{
    register uint32_t d0 __asm__("d0") = bytes;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA322\n\t" /* _NewHandleClear */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return ((int16_t)d0 == 0) ? (void **)a0 : 0;
}

static inline void mac_dispos_handle(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA023\n\t" /* _DisposHandle */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_hlock(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA029\n\t" /* _HLock */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_hunlock(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA02A\n\t" /* _HUnlock */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

void pm_ui_init(pcd_state_t *st, void *dlog, int16_t num_items);
void pm_ui_hit(pcd_state_t *st, int16_t local_item, const void *the_event);
void pm_ui_update(pcd_state_t *st);
void pm_ui_activate(pcd_state_t *st, uint8_t active);
void pm_ui_close(pcd_state_t *st);

#endif
