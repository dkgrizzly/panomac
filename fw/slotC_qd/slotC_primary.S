/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $C NuBus Declaration ROM PrimaryInit (68020 PIC)
 * Verifies hardware 2D QuickDraw blitter ('PMQD'), soft-resets it,
 * and marks SYS_SCRATCH = 'PMC1'.
 */

    .text
    .global _start
_start:
    movem.l %d0-%d2/%a1-%a2, -(%sp)

    /* Signal success in SEBlock.seStatus (+2) */
    move.w  #1, 2(%a0)

    /* Derive NuBus slot MMIO base dynamically from SEBlock.seSlot (+0)
     * and MMU32Bit (0x0CB2): 24-bit = $00s0_0000, 32-bit = $Fs00_0000.
     */
    moveq   #0, %d0
    move.b  0(%a0), %d0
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
    bne.s   3f
    move.l  #0x80000000, 4(%a1)     /* BLT_STATUS soft reset */
    move.l  #0x504D4331, (%a2)      /* SYS_SCRATCH = 'PMC1' */
    bra.s   4f
3:
    move.l  #0xBADC0001, (%a2)
4:
    movem.l (%sp)+, %d0-%d2/%a1-%a2
    rts
