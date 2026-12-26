/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Classic Mac OS 'INIT' 128 for PanoFast _BlockMove Accelerator ('PNFS') */

#include <stddef.h>
#include "panofast_state.h"
#include "../common/mac_rd_client.h"
#include "../common/mac_showinit.h"

static void mac_get_keys(uint8_t *keys16)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA976\n\t" /* _GetKeys */
        :
        : "r"(keys16)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static void **mac_get_1resource(uint32_t rtype, int16_t rid)
{
    void **res;
    __asm__ volatile (
        "clr.l  -(%%sp)\n\t"
        "move.l %1, -(%%sp)\n\t"
        "move.w %2, -(%%sp)\n\t"
        ".short 0xA81F\n\t" /* _Get1Resource */
        "move.l (%%sp)+, %0\n\t"
        : "=r"(res)
        : "r"(rtype), "r"(rid)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
    return res;
}

static void mac_release_resource(void **h)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        ".short 0xA9A3\n\t" /* _ReleaseResource */
        :
        : "r"(h)
        : "d0", "d1", "d2", "a0", "a1", "memory"
    );
}

static int32_t mac_get_handle_size(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)h;
    register int32_t  d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA025\n\t" /* _GetHandleSize */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return d0;
}

static void mac_hlock(void **h)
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

static void mac_hunlock(void **h)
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

static void *mac_new_ptr_sys_clear(uint32_t bytes)
{
    register uint32_t d0 __asm__("d0") = bytes;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA71E\n\t" /* _NewPtrSysClear */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return ((int16_t)d0 == 0) ? (void *)a0 : 0;
}

static void mac_dispos_ptr(void *p)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)p;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA01F\n\t" /* _DisposPtr */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static void mac_block_move(const void *src, void *dst, uint32_t bytes)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)src;
    register uint32_t a1 __asm__("a1") = (uint32_t)(uintptr_t)dst;
    register uint32_t d0 __asm__("d0") = bytes;
    __asm__ volatile (
        ".short 0xA02E\n\t" /* _BlockMove */
        : "+a"(a0), "+a"(a1), "+d"(d0)
        :
        : "d1", "d2", "cc", "memory"
    );
}

static uint32_t mac_get_os_trap(uint16_t trap_num)
{
    register uint32_t d0 __asm__("d0") = trap_num;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA346\n\t" /* _GetOSTrapAddress */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return a0;
}

static void mac_set_os_trap(uint16_t trap_num, uint32_t addr)
{
    register uint32_t d0 __asm__("d0") = trap_num;
    register uint32_t a0 __asm__("a0") = addr;
    __asm__ volatile (
        ".short 0xA247\n\t" /* _SetOSTrapAddress */
        : "+a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static uint32_t pf_init_sys_base(void)
{
    return (*(volatile uint8_t *)0x0CB2u) ? 0x50FF0000u : 0x00FF0000u;
}

static void pf_init_uart_puts(const char *s)
{
    uint32_t g = pf_init_sys_base() + 0x1000u;
    while (*s) {
        while ((*(volatile uint32_t *)(uintptr_t)(g + 0x14u)) & 1u) {
        }
        *(volatile uint32_t *)(uintptr_t)(g + 0x10u) = (uint32_t)(uint8_t)(*s++);
    }
}

static uint32_t mac_get_tool_trap(uint16_t trap_num)
{
    register uint32_t d0 __asm__("d0") = trap_num;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA746\n\t" /* _GetToolTrapAddress */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return a0;
}

static void mac_set_tool_trap(uint16_t trap_num, uint32_t addr)
{
    register uint32_t d0 __asm__("d0") = trap_num;
    register uint32_t a0 __asm__("a0") = addr;
    __asm__ volatile (
        ".short 0xA647\n\t" /* _SetToolTrapAddress */
        : "+a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

void panofast_init_main(void)
{
    uint8_t keys[16];
    for (uint32_t i = 0u; i < 16u; i++)
        keys[i] = 0u;
    mac_get_keys(keys);
    if ((keys[7] & 0x11u) != 0u) /* Shift held -> Extensions disabled */
        return;

    /* Only install on PanoMac (unified L1 cache guarantees no I-cache flush needed) */
    static const uint8_t usb_name[10] = { 9, '.', 'P', 'a', 'n', 'o', 'U', 'S', 'B', '9' };
    int16_t usb_ref = 0;
    if (mac_pb_open(usb_name, &usb_ref) != 0)
        return;

    /* Avoid double installation */
    uint32_t existing = mac_get_os_trap(0xA02Eu);
    if ((*(volatile uint8_t *)0x0CB2u) == 0u)
        existing &= 0x00FFFFFFu;
    if (existing > 64u && *(const uint32_t *)(uintptr_t)(existing - 32u) == PNFS_MAGIC)
        return;

    uint8_t bm_en  = 1u;
    uint8_t wne_en = 1u;
    void **pref_h = mac_get_1resource(PNFS_RSRC_TYPE, PNFS_PREF_ID);
    if (pref_h) {
        if (mac_get_handle_size(pref_h) >= 2) {
            const uint8_t *pb = (const uint8_t *)(*pref_h);
            bm_en  = pb[0] ? 1u : 0u;
            wne_en = pb[1] ? 1u : 0u;
        }
        mac_release_resource(pref_h);
    }

    void **code_h = mac_get_1resource(PNFS_RSRC_TYPE, PNFS_CODE_ID);
    if (!code_h)
        return;
    int32_t code_sz = mac_get_handle_size(code_h);
    if (code_sz < 64) {
        mac_release_resource(code_h);
        return;
    }

    mac_hlock(code_h);
    uint32_t state_sz = (uint32_t)sizeof(panofast_resident_t);
    uint8_t *blk = (uint8_t *)mac_new_ptr_sys_clear(state_sz + (uint32_t)code_sz);
    if (!blk) {
        mac_hunlock(code_h);
        mac_release_resource(code_h);
        return;
    }

    uint8_t *code = blk + state_sz;
    mac_block_move(*code_h, code, (uint32_t)code_sz);
    mac_hunlock(code_h);
    mac_release_resource(code_h);

    if (*(const uint32_t *)(uintptr_t)(code + 0u) != PNFS_MAGIC) {
        mac_dispos_ptr(blk);
        return;
    }

    panofast_resident_t *st = (panofast_resident_t *)blk;
    if ((*(volatile uint8_t *)0x0CB2u) == 0u) {
        blk  = (uint8_t *)((uintptr_t)blk & 0x00FFFFFFu);
        code = (uint8_t *)((uintptr_t)code & 0x00FFFFFFu);
        st   = (panofast_resident_t *)blk;
    }
    st->magic   = PNFS_MAGIC;
    st->version = PNFS_VERSION;
    st->enabled = bm_en;

    /* Patch pf_state_ptr at code + 8 */
    *(uint32_t *)(uintptr_t)(code + 8u) = (uint32_t)(uintptr_t)st;
    uint32_t bm_entry  = (uint32_t)(uintptr_t)(code + *(const uint32_t *)(uintptr_t)(code + 4u));
    uint32_t rd_entry  = (uint32_t)(uintptr_t)(code + *(const uint32_t *)(uintptr_t)(code + 12u));
    uint32_t wr_entry  = (uint32_t)(uintptr_t)(code + *(const uint32_t *)(uintptr_t)(code + 16u));
    uint32_t wne_entry = (uint32_t)(uintptr_t)(code + *(const uint32_t *)(uintptr_t)(code + 20u));
    st->orig_bm      = mac_get_os_trap(0xA02Eu);
    st->orig_rd      = mac_get_os_trap(0xA002u);
    st->orig_wr      = mac_get_os_trap(0xA003u);
    st->orig_wne     = mac_get_tool_trap(0xA860u);
    st->wne_entry    = wne_entry;
    st->wne_opt      = wne_en;

#ifdef PANOFAST_PROFILE
    uint32_t irq1_entry = (uint32_t)(uintptr_t)(code + *(const uint32_t *)(uintptr_t)(code + 24u));
    st->last_dump_us = *(volatile uint32_t *)(uintptr_t)(pf_init_sys_base() + 0x1Cu);
    st->prof_en      = 1u;
#endif

    mac_block_move(code, code, 32u);
    mac_set_os_trap(0xA02Eu, bm_entry);
    mac_set_os_trap(0xA002u, rd_entry);
    mac_set_os_trap(0xA003u, wr_entry);
    mac_set_tool_trap(0xA860u, wne_entry);

#ifdef PANOFAST_PROFILE
    {
        uint32_t vbr = 0u;
        uint16_t sr;
        __asm__ volatile (
            "move.w %%sr, %0\n\t"
            "ori.w  #0x0700, %%sr\n\t"
            "movec  %%vbr, %1"
            : "=d"(sr), "=r"(vbr)
            :
            : "cc", "memory"
        );
        volatile uint32_t *vec1 = (volatile uint32_t *)(uintptr_t)(vbr + 0x64u);
        st->orig_irq1 = *vec1;
        *vec1 = irq1_entry;
        __asm__ volatile ("move.w %0, %%sr" : : "d"(sr) : "cc", "memory");
    }
    pf_init_uart_puts("PNFS: installed fast _BlockMove + WNE (prof=1)\r\n");
#else
    pf_init_uart_puts("PNFS: installed fast _BlockMove + WNE\r\n");
#endif

    mac_show_init_icon(128);
}
