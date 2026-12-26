/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared State & ABI Definitions for PanoFast System Extension ('PNFS') */

#ifndef PANOFAST_STATE_H
#define PANOFAST_STATE_H

#include <stddef.h>
#include <stdint.h>

#define PNFS_MAGIC     0x504E4653u /* 'PNFS' */
#define PNFS_VERSION   0x00010000u

#define PNFS_RSRC_TYPE 0x504E4653u /* 'PNFS' */
#define PNFS_PREF_ID   128
#define PNFS_CODE_ID   129

/* Resident state offsets used by panofast_traps.S */
#define PNFS_OFF_MAGIC        0
#define PNFS_OFF_VERSION      4
#define PNFS_OFF_ORIG_BM      8
#define PNFS_OFF_ORIG_RD      12
#define PNFS_OFF_ORIG_WR      16
#define PNFS_OFF_ORIG_WNE     20
#define PNFS_OFF_ENABLED      24
#define PNFS_OFF_PROF_EN      25
#define PNFS_OFF_IN_PROF      26
#define PNFS_OFF_WNE_OPT      27
#define PNFS_OFF_BM_CALLS     28
#define PNFS_OFF_BM_BYTES     32
#define PNFS_OFF_BM_US        36
#define PNFS_OFF_RD_CALLS     40
#define PNFS_OFF_RD_BYTES     44
#define PNFS_OFF_RD_US        48
#define PNFS_OFF_WR_CALLS     52
#define PNFS_OFF_WR_BYTES     56
#define PNFS_OFF_WR_US        60
#define PNFS_OFF_WNE_CALLS    64
#define PNFS_OFF_WNE_US       68
#define PNFS_OFF_WNE_FAST     72
#define PNFS_OFF_LAST_IO_US   76
#define PNFS_OFF_LAST_WNE_US  80
#define PNFS_OFF_LAST_END_US  84
#define PNFS_OFF_LAST_KIND    88
#define PNFS_OFF_GAP_RW_WNE   92
#define PNFS_OFF_LAST_DUMP    96
#define PNFS_OFF_GAP_WNE_RW   100
#define PNFS_OFF_GAP_RW_RW    104
#define PNFS_OFF_WNE_ENTRY    108
#define PNFS_OFF_WNE_HOOKED   112
#define PNFS_OFF_WNE_REJ      116
#define PNFS_OFF_WNE_SAMPLE   120
#define PNFS_OFF_ORIG_IRQ1    124
#define PNFS_OFF_IN_IO        128
#define PNFS_OFF_PC_CNT       132
#define PNFS_OFF_PC_BUF       136

typedef struct {
    uint32_t magic;            /* +0:  'PNFS' */
    uint32_t version;          /* +4:  0x00010000 */
    uint32_t orig_bm;          /* +8:  original _BlockMove ($A02E) */
    uint32_t orig_rd;          /* +12: original _Read ($A002) */
    uint32_t orig_wr;          /* +16: original _Write ($A003) */
    uint32_t orig_wne;         /* +20: original _WaitNextEvent ($A860) */
    volatile uint8_t enabled;  /* +24: 1=fast _BlockMove active */
    volatile uint8_t prof_en;  /* +25: 1=UART profiler active */
    volatile uint8_t in_prof;  /* +26: re-entrancy guard */
    volatile uint8_t wne_opt;  /* +27: 1=coalesce sleep=0 WNE during bulk file I/O */
    uint32_t bm_calls;         /* +28 */
    uint32_t bm_bytes;         /* +32 */
    uint32_t bm_us;            /* +36 */
    uint32_t rd_calls;         /* +40 */
    uint32_t rd_bytes;         /* +44 */
    uint32_t rd_us;            /* +48 */
    uint32_t wr_calls;         /* +52 */
    uint32_t wr_bytes;         /* +56 */
    uint32_t wr_us;            /* +60 */
    uint32_t wne_calls;        /* +64: real WNE calls passed through */
    uint32_t wne_us;           /* +68 */
    uint32_t wne_fast;         /* +72: coalesced WNE calls fast-returned */
    uint32_t last_io_us;       /* +76: timestamp of last >=4KB file RD/WR */
    uint32_t last_wne_us;      /* +80: timestamp of last real WNE */
    uint32_t last_end_us;      /* +84: timestamp of last RD/WR/WNE exit */
    uint32_t last_kind;        /* +88: 1=RW, 2=WNE */
    uint32_t gap_rw_wne_us;    /* +92: gap from RW exit to WNE entry */
    uint32_t last_dump_us;     /* +96 */
    uint32_t gap_wne_rw_us;    /* +100: gap from WNE exit to RW entry */
    uint32_t gap_rw_rw_us;     /* +104: gap from RW exit to RW entry */
    uint32_t wne_entry;        /* +108: address of _pf_wne_entry */
    volatile uint8_t wne_hooked; /* +112: 1=Process Manager WNE re-hooked */
    uint8_t  pad113[3];        /* +113 */
    uint32_t wne_rej_mask;     /* +116: diagnostic reject bitmask */
    uint32_t wne_sleep_sample; /* +120: last sleep sample */
    uint32_t orig_irq1;        /* +124: original Level-1 IRQ vector (prof only) */
    volatile uint8_t in_io;    /* +128: >0 while inside RD/WR/WNE (prof only) */
    uint8_t  pad129[3];        /* +129 */
    uint32_t pc_cnt;           /* +132: gap PC samples collected (prof only) */
    uint32_t pc_buf[16];       /* +136: ring buffer of gap PCs (prof only) */
} panofast_resident_t;

_Static_assert(offsetof(panofast_resident_t, magic) == PNFS_OFF_MAGIC, "magic offset");
_Static_assert(offsetof(panofast_resident_t, orig_bm) == PNFS_OFF_ORIG_BM, "orig_bm offset");
_Static_assert(offsetof(panofast_resident_t, orig_rd) == PNFS_OFF_ORIG_RD, "orig_rd offset");
_Static_assert(offsetof(panofast_resident_t, orig_wr) == PNFS_OFF_ORIG_WR, "orig_wr offset");
_Static_assert(offsetof(panofast_resident_t, orig_wne) == PNFS_OFF_ORIG_WNE, "orig_wne offset");
_Static_assert(offsetof(panofast_resident_t, wne_opt) == PNFS_OFF_WNE_OPT, "wne_opt offset");
_Static_assert(offsetof(panofast_resident_t, wne_fast) == PNFS_OFF_WNE_FAST, "wne_fast offset");
_Static_assert(offsetof(panofast_resident_t, last_io_us) == PNFS_OFF_LAST_IO_US, "last_io_us offset");
_Static_assert(offsetof(panofast_resident_t, last_wne_us) == PNFS_OFF_LAST_WNE_US, "last_wne_us offset");
_Static_assert(offsetof(panofast_resident_t, wne_entry) == PNFS_OFF_WNE_ENTRY, "wne_entry offset");
_Static_assert(offsetof(panofast_resident_t, wne_hooked) == PNFS_OFF_WNE_HOOKED, "wne_hooked offset");
_Static_assert(offsetof(panofast_resident_t, orig_irq1) == PNFS_OFF_ORIG_IRQ1, "orig_irq1 offset");
_Static_assert(offsetof(panofast_resident_t, pc_buf) == PNFS_OFF_PC_BUF, "pc_buf offset");

void pf_prof_record_rw(panofast_resident_t *st, uint32_t flags, uint32_t bytes, uint32_t dt_us, uint32_t t0_us, uint32_t t1_us);
void pf_prof_maybe_dump(panofast_resident_t *st, uint32_t now_us);

#endif /* PANOFAST_STATE_H */
