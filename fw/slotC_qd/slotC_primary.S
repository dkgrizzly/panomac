/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $C NuBus Declaration ROM PrimaryInit (68020 PIC)
 * Verifies hardware 2D QuickDraw blitter ('PMQD'), soft-resets it, prunes
 * inactive Slot $C video sResources based on SYS_VIDEO[9:8], initializes
 * Slot $C CLUT & 1bpp stipple when Slot $C video is active, and sets 'PMC1'.
 */

    .text
    .global _start
_start:
    movem.l %d0-%d4/%a0-%a3/%a5, -(%sp)
    movea.l %a0, %a5                /* %a5 -> caller SEBlock */

    /* Signal success in SEBlock.seStatus (+2) */
    move.w  #1, 2(%a5)

    /* Derive NuBus slot MMIO base dynamically from SEBlock.seSlot (+0)
     * and MMU32Bit (0x0CB2): 24-bit = $00s0_0000, 32-bit = $Fs00_0000.
     */
    moveq   #0, %d0
    move.b  0(%a5), %d0
    tst.b   0x0CB2
    bne.s   1f
    lsl.l   #8, %d0
    lsl.l   #8, %d0
    lsl.l   #4, %d0
    movea.l %d0, %a1
    movea.l #0x00FF000C, %a2
    bra.s   2f
1:
    moveq   #24, %d1
    lsl.l   %d1, %d0
    or.l    #0xF0000000, %d0
    movea.l %d0, %a1
    movea.l #0x50FF000C, %a2
2:
    move.l  0(%a1), %d0             /* BLT_ID (+0x00) */
    cmp.l   #0x504D5144, %d0        /* 'PMQD' */
    beq.s   3f
    move.l  #0xBADC0001, (%a2)
    bra.w   done
3:
    move.l  #0x80000000, 4(%a1)     /* BLT_STATUS soft reset */
    move.l  #0x504D4331, (%a2)      /* SYS_SCRATCH = 'PMC1' */

    move.l  0x0C(%a2), %d3          /* SYS_VIDEO: bit 8=sc_vid_en, 9=800x600, 11=512x384 */
    btst    #8, %d3
    bne.s   slotc_video_active

    /* RBV primary mode: prune video sResources (0x80, 0x81, 0x83), keep 0x82 (.PanoQD) */
    move.b  #0x80, %d0
    bsr.w   del_srsrc
    move.b  #0x81, %d0
    bsr.w   del_srsrc
    move.b  #0x83, %d0
    bsr.w   del_srsrc
    bra.w   done

slotc_video_active:
    btst    #11, %d3
    bne.s   mode_512
    btst    #9, %d3
    bne.s   mode_800
    /* 640x480: prune 0x81 & 0x83 */
    move.b  #0x81, %d0
    bsr.w   del_srsrc
    move.b  #0x83, %d0
    bsr.w   del_srsrc
    move.w  #479, %d1               /* rows - 1 */
    moveq   #19, %d2                /* words/row - 1 (80 B stride) */
    bra.s   init_vid
mode_512:
    /* 512x384 2x: prune 0x80 & 0x81 */
    move.b  #0x80, %d0
    bsr.w   del_srsrc
    move.b  #0x81, %d0
    bsr.w   del_srsrc
    move.w  #383, %d1               /* rows - 1 */
    moveq   #15, %d2                /* words/row - 1 (64 B stride) */
    bra.s   init_vid
mode_800:
    /* 800x600: prune 0x80 & 0x83 */
    move.b  #0x80, %d0
    bsr.w   del_srsrc
    move.b  #0x83, %d0
    bsr.w   del_srsrc
    move.w  #599, %d1
    moveq   #27, %d2                /* 112 B stride */

init_vid:
    clr.l   0x100(%a1)              /* VID_CTRL = 1bpp, unblanked, VBL IRQ off */
    move.l  #1, 0x104(%a1)          /* VID_STAT = W1C VBL IRQ */
    clr.l   0x110(%a1)              /* CUR_CTRL = HW cursor off */
    clr.l   0x108(%a1)              /* VID_CLUT_IDX = 0 */
    move.l  #0x00FFFFFF, 0x10C(%a1) /* entry 0 = white */
    clr.l   0x10C(%a1)              /* entry 1 = black */

    /* Paint 1bpp desktop stipple into Slot $C VRAM (slot_base + 0x8000) */
    lea     0x8000(%a1), %a3
    move.l  #0x55555555, %d0
    move.l  #0xAAAAAAAA, %d3
row_loop:
    move.w  %d2, %d4
col_loop:
    move.l  %d0, (%a3)+
    dbf     %d4, col_loop
    exg     %d0, %d3
    dbf     %d1, row_loop
    bra.s   done

/* del_srsrc: d0.b = sRsrcId, uses caller SEBlock.seSlot (%a5); preserves A1/D1/D2 across trap */
del_srsrc:
    movem.l %d1-%d2/%a1, -(%sp)
    lea     -56(%sp), %sp
    movea.l %sp, %a0
    moveq   #13, %d4
1:
    clr.l   (%a0)+
    dbf     %d4, 1b
    movea.l %sp, %a0
    move.b  0(%a5), 49(%a0)         /* spSlot */
    move.b  %d0, 50(%a0)            /* spId */
    moveq   #0x31, %d0              /* _SDeleteSRTRec */
    .short  0xA06E
    lea     56(%sp), %sp
    movem.l (%sp)+, %d1-%d2/%a1
    rts

done:
    movem.l (%sp)+, %d0-%d4/%a0-%a3/%a5
    rts
