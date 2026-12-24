/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared State & ABI Definitions for PanoMath SANE Accelerator ('PMTH') */

#ifndef PANOMATH_STATE_H
#define PANOMATH_STATE_H

#include <stddef.h>
#include <stdint.h>

#define PMTH_MAGIC   0x504D5448u /* 'PMTH' */
#define PMTH_VERSION 0x00010000u

/* Resource IDs inside the PanoMath Control Panel */
#define PMTH_RSRC_TYPE 0x504D5448u /* 'PMTH' */
#define PMTH_PREF_ID   128
#define PMTH_CODE_ID   129

/* Resident state offsets used by sane_traps.S */
#define PMTH_OFF_MAGIC      0
#define PMTH_OFF_VERSION    4
#define PMTH_OFF_ORIG_FP    8
#define PMTH_OFF_ORIG_ELEM  12
#define PMTH_OFF_ENABLED    36

typedef struct {
    uint32_t magic;          /* +0:  'PMTH' */
    uint32_t version;        /* +4:  0x00010000 */
    uint32_t orig_fp68k;     /* +8:  original _FP68K ($A9EB) address */
    uint32_t orig_elems68k;  /* +12: original _Elems68K ($A9EC) address */
    uint32_t fp68k_cnt;      /* +16: accelerated _FP68K calls */
    uint32_t elems68k_cnt;   /* +20: accelerated _Elems68K calls */
    uint32_t fallback_cnt;   /* +24: calls chained to ROM SANE */
    uint32_t hw_base_32;     /* +28: Slot $D HW accelerator base (32-bit MMU) */
    uint32_t hw_base_24;     /* +32: Slot $D HW accelerator base (24-bit MMU) */
    volatile uint8_t enabled;/* +36: live enable toggle (1=on, 0=ROM passthrough) */
    volatile uint8_t hw_busy;/* +37: 68020 'tas' re-entrancy lock for HW FPU unit */
    uint8_t  fpu_drvr_found; /* +38: .PanoFPU driver detected */
    uint8_t  fpu_slot;       /* +39: Slot $D (or detected slot) */
    int16_t  fpu_refnum;     /* +40: .PanoFPU driver refNum */
    uint16_t sane_env;       /* +42: cached 16-bit SANE FPState environment word */
    uint8_t  hw_present;     /* +44: Slot $D hardware multiplier present */
    uint8_t  hw_enabled;     /* +45: Slot $D hardware multiplier enabled in .PanoFPU */
    uint8_t  pad[2];         /* +46 */
    uint32_t fp68k_entry;    /* +48: patched _FP68K entry address */
    uint32_t elems_entry;    /* +52: patched _Elems68K entry address */
    uint32_t hw_mul_cnt;     /* +56: Slot $D HW MUL64 operations used by PanoMath */
    uint32_t hw_div_cnt;     /* +60: Slot $D HW DIV64 operations used by PanoMath */
    uint32_t hw_sqrt_cnt;    /* +64: Slot $D HW SQRT64 operations used by PanoMath */
    uint32_t rand_seed;      /* +68: optional PRNG / internal scratch */
} panomath_resident_t;

_Static_assert(offsetof(panomath_resident_t, magic) == PMTH_OFF_MAGIC, "magic offset");
_Static_assert(offsetof(panomath_resident_t, orig_fp68k) == PMTH_OFF_ORIG_FP, "orig_fp68k offset");
_Static_assert(offsetof(panomath_resident_t, orig_elems68k) == PMTH_OFF_ORIG_ELEM, "orig_elems68k offset");
_Static_assert(offsetof(panomath_resident_t, enabled) == PMTH_OFF_ENABLED, "enabled offset");
_Static_assert(sizeof(panomath_resident_t) == 72u, "panomath_resident_t size");

/* Stack frame layout constructed by sane_traps.S on trap entry */
typedef struct __attribute__((packed)) {
    uint32_t d[2];          /* +0..+7:   caller D0..D1 */
    uint32_t a[2];          /* +8..+15:  caller A0..A1 */
    uint16_t pop_bytes;     /* +16: 2, 6, 10, or 14 bytes (opword + ptrs) */
    uint16_t new_ccr;       /* +18: CCR word for RTR (FOCMP/FOCPX) */
    uint16_t new_d0w;       /* +20: D0.W result (FOREM) */
    uint8_t  do_fallback;   /* +22: 1 -> restore regs and chain to ROM trap */
    uint8_t  flags;         /* +23: bit 0 = set_ccr, bit 1 = write_d0w */
    uint32_t ret_pc;        /* +24: caller return PC */
    uint16_t opword;        /* +28: SANE opword */
    uint32_t args[3];       /* +30..+41: up to 3 pointer arguments on caller stack */
} pm_trap_frame_t;

#define PM_FLAG_SET_CCR   (1u << 0)
#define PM_FLAG_WRITE_D0W (1u << 1)

_Static_assert(offsetof(pm_trap_frame_t, pop_bytes) == 16u, "pop_bytes offset");
_Static_assert(offsetof(pm_trap_frame_t, new_ccr) == 18u, "new_ccr offset");
_Static_assert(offsetof(pm_trap_frame_t, new_d0w) == 20u, "new_d0w offset");
_Static_assert(offsetof(pm_trap_frame_t, do_fallback) == 22u, "do_fallback offset");
_Static_assert(offsetof(pm_trap_frame_t, flags) == 23u, "flags offset");
_Static_assert(offsetof(pm_trap_frame_t, ret_pc) == 24u, "ret_pc offset");
_Static_assert(offsetof(pm_trap_frame_t, opword) == 28u, "opword offset");
_Static_assert(offsetof(pm_trap_frame_t, args) == 30u, "args offset");

void pm_handle_fp68k(panomath_resident_t *st, pm_trap_frame_t *tf);
void pm_handle_elems68k(panomath_resident_t *st, pm_trap_frame_t *tf);
uint16_t pm_sync_env_from_rom(panomath_resident_t *st);
void pm_sync_env_to_rom(panomath_resident_t *st);

#endif /* PANOMATH_STATE_H */