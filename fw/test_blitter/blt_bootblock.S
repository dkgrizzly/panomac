/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $C Hardware QuickDraw Blitter & Coherence Test Boot Block
 * Dynamically discovers Slot $C (cat=1, ctype=0, drSW=0x0102, drHW=0x0102) via
 * Slot Manager, opens .PanoQD via _SReadDrvrName + _OpenSlot, verifies Status
 * csCode PANOMAC_CS_QD_GET (0x5010), populates CPU L1 + WCB over VRAM, runs
 * hardware OP_FILL + OP_EXPAND, verifies CPU readback coherence, and writes
 * SYS_SCRATCH = 'PMCB' (0x504D4342).
 */

    .text
    .global _start
_start:
    .short  0x4C4B                  /* +0:  'LK' boot block magic */
    bra.w   blt_entry               /* +2:  entry from ROM StartBoot */
    .short  0x4418                  /* +6:  bbVersion (System 6/7 format) */
    .short  0x0000
    .byte   6
    .ascii  "System "
    .balign 2
    .org    0x8A

blt_entry:
    /* Stack frame (%a6):
     *   0..255  : name_buf (256 B)
     * 256..279  : local_se (24 B)
     * 280..335  : sp_blk / io_pb (56 B)
     */
    lea     -1536(%sp), %sp
    movea.l %sp, %a6

    /* Signal bootblock entry ('PMCE') safely before Slot Manager calls */
    move.l  #0x504D4345, %d0
    tst.b   0x0CB2
    bne.s   0f
    move.l  %d0, 0x00FF000C
    bra.s   10f
0:
    move.l  %d0, 0x50FF000C
10:

    /* 1. Discover Slot $C via _SGetTypeSRsrc (cat=1, ctype=0, drSW=0x0102, drHW=0x0102, mask=0) */
    lea     280(%a6), %a0
    bsr.w   clr_56
    move.w  #0x0001, 40(%a0)        /* spCategory */
    clr.w   42(%a0)                 /* spCType */
    move.w  #0x0102, 44(%a0)        /* spDrvrSW */
    move.w  #0x0102, 46(%a0)        /* spDrvrHW */
    clr.b   48(%a0)                 /* spTBMask = exact match */
    clr.b   49(%a0)
    clr.b   50(%a0)
    clr.b   51(%a0)
    moveq   #21, %d0                /* _SGetTypeSRsrc */
    .short  0xA06E
    tst.w   %d0
    bne.w   fail_sget

    move.b  49(%a0), %d4            /* dynamic Slot $C slot number */
    move.b  50(%a0), %d5            /* dynamic sRsrcId */

    /* 2. _SReadDrvrName (d0=25) */
    move.l  %a6, 0(%a0)             /* spResult = name_buf */
    moveq   #25, %d0
    .short  0xA06E
    tst.w   %d0
    bne.w   fail_sname

    /* 3. Compute Slot $C MMIO base dynamically -> %a4 */
    moveq   #0, %d0
    move.b  %d4, %d0
    tst.b   0x0CB2
    bne.s   1f
    lsl.l   #8, %d0
    lsl.l   #8, %d0
    lsl.l   #4, %d0
    movea.l %d0, %a4
    movea.l #0x00FF000C, %a5        /* SYS_SCRATCH 24-bit */
    movea.l #0x00B08000, %a3        /* RBV VRAM 24-bit */
    bra.s   2f
1:
    moveq   #24, %d1
    lsl.l   %d1, %d0
    or.l    #0xF0000000, %d0
    movea.l %d0, %a4
    movea.l #0x50FF000C, %a5        /* SYS_SCRATCH 32-bit */
    movea.l #0xFBB08000, %a3        /* RBV VRAM 32-bit */
2:
    moveq   #0, %d3                 /* phys VRAM base = 0x00000000 (RBV) */
    move.l  0x04(%a4), %d0          /* BLT_STATUS[16:12] = vram_32k */
    andi.l  #0x0001F000, %d0
    bne.s   21f
    lea     0x8000(%a4), %a3        /* Slot $C primary VRAM: slot_base + 0x8000 */
    move.l  #0x01F00000, %d3        /* Slot $C phys VRAM base */
21:
    move.l  #0x504D4333, (%a5)      /* 'PMC3': found Slot C */
    /* 4. Open .PanoQD via _OpenSlot (0xA200) and verify PANOMAC_CS_QD_GET (0x5010) */
    lea     256(%a6), %a2           /* local_se */
    movea.l %a2, %a0
    clr.l   (%a0)+
    clr.l   (%a0)+
    clr.l   (%a0)+
    clr.l   (%a0)+
    clr.l   (%a0)+
    clr.l   (%a0)+
    move.b  %d4, 0(%a2)             /* seSlot */
    move.b  %d5, 1(%a2)             /* seRsrcId */
    move.l  %a6, 12(%a2)            /* seDevice name ptr */

    lea     280(%a6), %a0
    bsr.w   clr_56
    move.l  %a6, 18(%a0)            /* ioNamePtr = name_buf */
    move.w  #0x0001, 32(%a0)        /* ioFlags = fMulti */
    move.l  %a2, 34(%a0)            /* ioSEBlkPtr = local_se */
    .short  0xA200                  /* _OpenSlot */
    tst.w   %d0
    bne.w   fail_open
    move.w  24(%a0), %d6            /* ioRefNum */
    move.l  #0x504D4334, (%a5)      /* 'PMC4': _OpenSlot OK */

    lea     280(%a6), %a0
    bsr.w   clr_56
    move.w  %d6, 24(%a0)
    move.w  #0x5010, 26(%a0)        /* PANOMAC_CS_QD_GET */
    .short  0xA005                  /* _Status */
    tst.w   %d0
    bne.w   fail_status
    cmp.l   #0x504D5144, 28(%a0)    /* 'PMQD' */
    bne.w   fail_magic
    cmp.b   33(%a0), %d4            /* slot matches */
    bne.w   fail_slot
    tst.b   32(%a0)                 /* enabled == 1 */
    beq.w   fail_en
    move.l  #0x504D4335, (%a5)      /* 'PMC5': _Status OK */

    /* 5. Populate CPU L1 cache & WCB over VRAM +0x2000..+0x207F */
    lea     0x2000(%a3), %a1
    moveq   #31, %d0
fill_cpu:
    move.l  #0xDEADBEEF, (%a1)+
    dbra    %d0, fill_cpu

    /* 6. Hardware OP_FILL at phys VRAM +0x2000 (stride=64, 2 rows x 4 words, 0xCAFEBABE)
     * Must drain CPU WCB AND invalidate stale 0xDEADBEEF cache lines!
     */
    move.l  %d3, %d0
    addi.l  #0x00002000, %d0
    move.l  %d0, 0x0C(%a4)          /* BLT_DST_ADDR */
    move.l  #64, 0x14(%a4)          /* BLT_STRIDE */
    move.l  #0x00020004, 0x18(%a4)  /* BLT_SIZE: 2 rows x 4 words */
    move.l  #0xFFFFFFFF, 0x20(%a4)  /* BLT_FIRST_MASK */
    move.l  #0xFFFFFFFF, 0x24(%a4)  /* BLT_LAST_MASK */
    move.l  #0xCAFEBABE, 0x28(%a4)  /* BLT_FG_COLOR */
    move.l  #0x000002C0, 0x08(%a4)  /* pat_solid=1, 8bpp=3, COPY, OP_FILL */
    move.l  #0x504D4336, (%a5)      /* 'PMC6': OP_FILL started */
3:
    move.l  0x04(%a4), %d0          /* 32-bit read BLT_STATUS (addr[1]==0 first) */
    btst    #0, %d0
    bne.s   3b
    move.l  #0x504D4337, (%a5)      /* 'PMC7': OP_FILL done */

    /* CPU readback through L1 cache must see 0xCAFEBABE (not stale 0xDEADBEEF!) */
    cmp.l   #0xCAFEBABE, 0x2000(%a3)
    bne.w   fail_coh0
    cmp.l   #0xCAFEBABE, 0x204C(%a3)
    bne.w   fail_coh1

    /* 7. Hardware OP_EXPAND (1bpp VRAM +0x1000 src -> 8bpp VRAM +0x3000 dst) */
    move.l  #0xA0000000, 0x1000(%a3)
    move.l  %d3, %d0
    addi.l  #0x00003000, %d0
    move.l  %d0, 0x0C(%a4)          /* dst = VRAM +0x3000 */
    move.l  %d3, %d0
    addi.l  #0x00001000, %d0
    move.l  %d0, 0x10(%a4)          /* src = VRAM +0x1000 */
    move.l  #0x00400040, 0x14(%a4)  /* strides = 64 */
    move.l  #0x00010001, 0x18(%a4)  /* 1 row x 1 dst word (4 bytes) */
    move.l  #0x00000001, 0x1C(%a4)  /* src_words=1, src_bit=0, dst_pix=0 */
    move.l  #0xFFFFFFFF, 0x20(%a4)
    move.l  #0xFFFFFFFF, 0x24(%a4)
    move.l  #0x55555555, 0x28(%a4)  /* fg = 0x55 */
    move.l  #0x11111111, 0x2C(%a4)  /* bg = 0x11 */
    move.l  #0x000000C2, 0x08(%a4)  /* OP_EXPAND, 8bpp, COPY */
4:
    move.l  0x04(%a4), %d0
    btst    #0, %d0
    bne.s   4b

    cmp.l   #0x55115511, 0x3000(%a3)
    bne.w   fail_exp

    /* 8. Success: SYS_SCRATCH = 'PMCB' */
    move.l  #0x504D4342, (%a5)
halt_ok:
    stop    #0x2000
    bra.s   halt_ok

fail_sget:   move.l #0xBADC0001, %d7; bra.s fail_out
fail_sname:  move.l #0xBADC000A, %d7; bra.s fail_out
fail_open:   move.l #0xBADC0002, %d7; bra.s fail_out
fail_status: move.l #0xBADC0003, %d7; bra.s fail_out
fail_magic:  move.l #0xBADC0004, %d7; bra.s fail_out
fail_slot:   move.l #0xBADC0005, %d7; bra.s fail_out
fail_en:     move.l #0xBADC0006, %d7; bra.s fail_out
fail_coh0:   move.l #0xBADC0007, %d7; bra.s fail_out
fail_coh1:   move.l #0xBADC0008, %d7; bra.s fail_out
fail_exp:    move.l #0xBADC0009, %d7
fail_out:
    tst.b   0x0CB2
    bne.s   5f
    move.l  %d7, 0x00FF000C
    bra.s   halt_ok
5:
    move.l  %d7, 0x50FF000C
    bra.s   halt_ok

clr_56:
    moveq   #13, %d1
    movea.l %a0, %a1
9:
    clr.l   (%a1)+
    dbra    %d1, 9b
    rts
