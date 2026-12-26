/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Classic Mac OS 'INIT' 128 for PanoMath SANE Accelerator ('PMTH') */

#include <stddef.h>
#include "panomath_state.h"
#include "../common/fp_math.h"
#include "../common/mac_rd_client.h"
#include "../common/mac_showinit.h"

#define FPU_CS_INFO 100u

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

static void mac_block_move(const void *src, void *dst, uint32_t count)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)src;
    register uint32_t a1 __asm__("a1") = (uint32_t)(uintptr_t)dst;
    register uint32_t d0 __asm__("d0") = count;
    __asm__ volatile (
        ".short 0xA02E\n\t" /* _BlockMove (flushes 68020/030/040 instruction cache) */
        : "+a"(a0), "+a"(a1), "+d"(d0)
        :
        : "d1", "d2", "cc", "memory"
    );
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
    register uint32_t a0 __asm__("a0") = addr;
    register uint32_t d0 __asm__("d0") = trap_num;
    __asm__ volatile (
        ".short 0xA647\n\t" /* _SetToolTrapAddress */
        : "+a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static uint16_t read_rom_sane_env(void)
{
    uint16_t env = 0u;
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w #0x0003, -(%%sp)\n\t" /* FOGETENV via unpatched _FP68K */
        ".short 0xA9EB\n\t"
        :
        : "r"(&env)
        : "d0", "d1", "d2", "a0", "a1", "cc", "memory"
    );
    return env;
}

void panomath_init_main(void)
{
    uint8_t keys[16];
    for (uint32_t i = 0u; i < 16u; i++)
        keys[i] = 0u;
    mac_get_keys(keys);
    if ((keys[7] & 0x11u) != 0u) /* Shift held -> Extensions disabled / skip */
        return;

    /* Avoid double installation */
    uint32_t existing = mac_get_tool_trap(0xA9EBu);
    if ((*(volatile uint8_t *)0x0CB2u) == 0u)
        existing &= 0x00FFFFFFu;
    if (existing > 64u &&
        *(const uint32_t *)(uintptr_t)(existing - 16u) == PMTH_MAGIC &&
        *(const uint32_t *)(uintptr_t)(existing - 4u) == 16u) {
        return;
    }

    uint8_t pref_enabled = 1u;
    void **pref_h = mac_get_1resource(PMTH_RSRC_TYPE, PMTH_PREF_ID);
    if (pref_h) {
        if (mac_get_handle_size(pref_h) >= 2)
            pref_enabled = (*(const uint16_t *)(*pref_h) != 0u) ? 1u : 0u;
        mac_release_resource(pref_h);
    }

    void **code_h = mac_get_1resource(PMTH_RSRC_TYPE, PMTH_CODE_ID);
    if (!code_h)
        return;
    int32_t code_sz = mac_get_handle_size(code_h);
    if (code_sz < 64) {
        mac_release_resource(code_h);
        return;
    }

    mac_hlock(code_h);
    uint32_t state_sz = (uint32_t)sizeof(panomath_resident_t);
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

    if (*(const uint32_t *)(uintptr_t)(code + 0u) != PMTH_MAGIC) {
        mac_dispos_ptr(blk);
        return;
    }

    panomath_resident_t *st = (panomath_resident_t *)blk;
    st->magic   = PMTH_MAGIC;
    st->version = PMTH_VERSION;

    /* Patch pm_state_ptr at code + 8 and resolve trap entry points */
    *(uint32_t *)(uintptr_t)(code + 8u) = (uint32_t)(uintptr_t)st;
    st->elems_entry = (uint32_t)(uintptr_t)(code + *(const uint32_t *)(uintptr_t)(code + 4u));
    st->fp68k_entry = (uint32_t)(uintptr_t)(code + *(const uint32_t *)(uintptr_t)(code + 12u));
    /* Flush caches after patching pm_state_ptr */
    mac_block_move(code, code, 16u);

    /* Probe .PanoFPU driver on Slot $D (graceful SW-only fallback if absent) */
    static const uint8_t fpu_name[10] = { 8, '.', 'P', 'a', 'n', 'o', 'F', 'P', 'U', 0 };
    int16_t fpu_ref = 0;
    if (mac_pb_open(fpu_name, &fpu_ref) == 0) {
        uint8_t pbuf[22];
        for (uint32_t i = 0u; i < 22u; i++)
            pbuf[i] = 0u;
        if (mac_pb_ctl_status(fpu_ref, FPU_CS_INFO, pbuf, 0u) == 0 &&
            pbuf[2] >= 0x09u && pbuf[2] <= 0x0Eu) {
            st->fpu_drvr_found = 1u;
            st->fpu_refnum     = fpu_ref;
            st->hw_present     = pbuf[0] ? 1u : 0u;
            st->hw_enabled     = (pbuf[0] && pbuf[1]) ? 1u : 0u;
            st->fpu_slot       = pbuf[2];
            st->hw_base_32     = 0xF0000000u | ((uint32_t)pbuf[2] << 24);
            st->hw_base_24     = ((uint32_t)pbuf[2] << 20);
        }
    }

    st->orig_fp68k    = mac_get_tool_trap(0xA9EBu);
    st->orig_elems68k = mac_get_tool_trap(0xA9ECu);
    st->sane_env      = read_rom_sane_env();
    st->enabled       = pref_enabled;

    mac_set_tool_trap(0xA9EBu, st->fp68k_entry);
    mac_set_tool_trap(0xA9ECu, st->elems_entry);

    mac_show_init_icon(-4064);
}