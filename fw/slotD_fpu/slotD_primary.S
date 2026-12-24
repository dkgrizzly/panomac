/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $D NuBus Declaration ROM PrimaryInit (68020 PIC)
 * Derives NuBus slot MMIO base dynamically from SEBlock.seSlot (+0) and
 * MMU32Bit (0x0CB2), probes hardware Mantissa Math Unit ('PMFP'), issues
 * soft reset if present, writes 'PMD1' to SYS_SCRATCH, and sets seStatus = 1.
 */

    .text
    .global _start
_start:
    movem.l %d0-%d1/%a0-%a2/%a5, -(%sp)
    movea.l %a0, %a5                /* %a5 -> caller SEBlock */
    move.w  #1, 2(%a5)              /* seStatus = 1 (success) */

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
    move.l  0(%a1), %d0             /* FPU_ID (+0x00) */
    cmp.l   #0x504D4650, %d0        /* 'PMFP' */
    bne.s   3f
    move.l  #0x80000000, 4(%a1)     /* FPU_STATUS soft reset */
3:
    move.l  #0x504D4431, (%a2)      /* SYS_SCRATCH = 'PMD1' */

    movem.l (%sp)+, %d0-%d1/%a0-%a2/%a5
    rts
