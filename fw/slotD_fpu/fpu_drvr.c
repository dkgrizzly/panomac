/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $D Macintosh Device Manager Driver (.PanoFPU) */

#include <stddef.h>
#include "fpu_emu.h"

#define ERR_NO_ERR   0
#define ERR_CONTROL  (-17)
#define ERR_STATUS   (-18)
#define ERR_OPEN     (-23)

#define PMFD_MAGIC   0x504D4644u /* 'PMFD' */
#define PMDO_MAGIC   0x504D444Fu /* 'PMDO' */

#define FPU_CS_INFO  100u

typedef struct __attribute__((packed)) {
    uint32_t qLink;
    int16_t  qType;
    uint32_t vblAddr;
    int16_t  vblCount;
    int16_t  vblPhase;
    void    *st;
} fpu_vbl_task_t;

typedef struct {
    fpu_ctx_t      ctx;      /* +0: must remain first for fpu_fline_trampoline */
    uint32_t       magic;
    fpu_vbl_task_t vbl;
    uint8_t        slot;
    uint8_t        open_ok;
    uint8_t        pad[2];
} fpu_drvr_state_t;

_Static_assert(offsetof(fpu_drvr_state_t, ctx) == 0u, "ctx must sit at offset 0");

static inline uint8_t fpu_mmu32(void)
{
    return (*(volatile uint8_t *)0x0CB2u) != 0u;
}

static inline uint32_t fpu_slot_base(uint8_t slot)
{
    return fpu_mmu32() ? (0xF0000000u | ((uint32_t)slot << 24))
                       : ((uint32_t)slot << 20);
}

static inline uint32_t fpu_sys_base(void)
{
    return fpu_mmu32() ? 0x50FF0000u : 0x00FF0000u;
}

static inline void *fpu_clean_ptr(void *p)
{
    uintptr_t a = (uintptr_t)p;
    if (!fpu_mmu32())
        a &= 0x00FFFFFFu;
    return (void *)a;
}

static inline void *mac_new_ptr_sys_clear(uint32_t bytes)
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

static inline void mac_dispos_ptr(void *p)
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

static inline void mac_vinstall(fpu_vbl_task_t *vbl)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)vbl;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA033\n\t" /* _VInstall */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_vremove(fpu_vbl_task_t *vbl)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)vbl;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA034\n\t" /* _VRemove */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static fpu_drvr_state_t *state_from_dce(void *dce_ptr)
{
    if (!dce_ptr)
        return 0;
    uint8_t *dce = (uint8_t *)fpu_clean_ptr(dce_ptr);
    void **h = *(void ***)(dce + 20u); /* dCtlStorage stores locked state pointer */
    if (!h)
        return 0;
    fpu_drvr_state_t *st = (fpu_drvr_state_t *)fpu_clean_ptr((void *)h);
    if (!st || st->magic != PMFD_MAGIC)
        return 0;
    return st;
}

int16_t fpu_driver_open(void *pb_ptr, void *dce_ptr, void *tramp_fn, void *vbl_fn)
{
    (void)pb_ptr;
    if (!dce_ptr)
        return ERR_OPEN;

    uint8_t *dce = (uint8_t *)fpu_clean_ptr(dce_ptr);
    uint8_t slot = *(const uint8_t *)(dce + 40u); /* AuxDCE.dCtlSlot */
    if (slot < 0x09u || slot > 0x0Eu)
        return ERR_OPEN;

    fpu_drvr_state_t *st = *(fpu_drvr_state_t **)(dce + 20u);
    if (!st) {
        st = (fpu_drvr_state_t *)mac_new_ptr_sys_clear((uint32_t)sizeof(fpu_drvr_state_t));
        if (!st)
            return ERR_OPEN;
        st = (fpu_drvr_state_t *)fpu_clean_ptr(st);
        *(void **)(dce + 20u) = (void *)st;
    } else {
        st = (fpu_drvr_state_t *)fpu_clean_ptr(st);
    }

    if (st->open_ok)
        return ERR_NO_ERR;

    st->magic = PMFD_MAGIC;
    st->slot  = slot;

    if (tramp_fn)
        fpu_install(&st->ctx, fpu_clean_ptr(tramp_fn));

    st->ctx.slot       = slot;
    st->ctx.hw_base_32 = 0xF0000000u | ((uint32_t)slot << 24);
    st->ctx.hw_base_24 = ((uint32_t)slot << 20);
    uint32_t base = st->ctx.hw_base_32;
    if (!fpu_mmu32())
        base = st->ctx.hw_base_24;
    if (*(volatile uint32_t *)(uintptr_t)(base + FPU_HW_ID) == FPU_HW_ID_MAGIC) {
        *(volatile uint32_t *)(uintptr_t)(base + FPU_HW_STATUS) = FPU_STAT_RESET;
        st->ctx.hw_present = 1u;
        st->ctx.hw_enabled = 1u;
    } else {
        st->ctx.hw_present = 0u;
        st->ctx.hw_enabled = 0u;
    }

    if (vbl_fn) {
        void *clean_vbl = fpu_clean_ptr(vbl_fn);
        if (st->vbl.vblAddr != (uint32_t)(uintptr_t)clean_vbl) {
            st->vbl.qLink    = 0u;
            st->vbl.qType    = 1;
            st->vbl.vblAddr  = (uint32_t)(uintptr_t)clean_vbl;
            st->vbl.vblCount = 1;
            st->vbl.vblPhase = 0;
            st->vbl.st       = st;
            mac_vinstall(&st->vbl);
        }
    }

    *(volatile uint32_t *)(uintptr_t)(fpu_sys_base() + 0x0Cu) = PMDO_MAGIC;
    st->open_ok = 1u;
    return ERR_NO_ERR;
}

void fpu_vbl_poll(fpu_drvr_state_t *st)
{
    if (!st || st->magic != PMFD_MAGIC)
        return;
    fpu_ensure_vector(&st->ctx);
}

int16_t fpu_driver_ctl(void *pb_ptr, void *dce_ptr)
{
    fpu_drvr_state_t *st = state_from_dce(dce_ptr);
    if (!st || !pb_ptr)
        return ERR_CONTROL;

    fpu_ensure_vector(&st->ctx);

    uint8_t *pb = (uint8_t *)fpu_clean_ptr(pb_ptr);
    uint16_t cs = *(uint16_t *)(pb + 26u);
    if (cs == 1u) /* KillIO */
        return ERR_NO_ERR;
    if (cs == FPU_CS_INFO) {
        uint8_t req_en = pb[28];
        st->ctx.hw_enabled = (req_en != 0u && st->ctx.hw_present != 0u) ? 1u : 0u;
        return ERR_NO_ERR;
    }
    return ERR_CONTROL;
}

int16_t fpu_driver_status(void *pb_ptr, void *dce_ptr)
{
    fpu_drvr_state_t *st = state_from_dce(dce_ptr);
    if (!st || !pb_ptr)
        return ERR_STATUS;

    fpu_ensure_vector(&st->ctx);

    uint8_t *pb = (uint8_t *)fpu_clean_ptr(pb_ptr);
    uint16_t cs = *(uint16_t *)(pb + 26u);
    if (cs == FPU_CS_INFO) {
        pb[28] = st->ctx.hw_present;
        pb[29] = st->ctx.hw_enabled;
        pb[30] = st->slot;
        pb[31] = 0u;
        *(uint32_t *)(pb + 32u) = st->ctx.hw_mul_cnt;
        *(uint32_t *)(pb + 36u) = st->ctx.hw_div_cnt;
        *(uint32_t *)(pb + 40u) = st->ctx.hw_sqrt_cnt;
        return ERR_NO_ERR;
    }
    return ERR_STATUS;
}

int16_t fpu_driver_close(void *pb_ptr, void *dce_ptr)
{
    (void)pb_ptr;
    if (!dce_ptr)
        return ERR_NO_ERR;
    uint8_t *dce = (uint8_t *)fpu_clean_ptr(dce_ptr);
    fpu_drvr_state_t *st = state_from_dce(dce);
    if (st) {
        if (st->vbl.vblAddr)
            mac_vremove(&st->vbl);
        fpu_uninstall(&st->ctx);
        st->magic = 0u;
        mac_dispos_ptr(st);
        *(void **)(dce + 20u) = 0;
    }
    return ERR_NO_ERR;
}
