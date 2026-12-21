/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $A NuBus Declaration ROM PrimaryInit (68020 PIC)
 * Soft-resets KSZ8721BL/eth_mac core and marks SYS_SCRATCH = 'PMA1'.
 */

    .text
    .global _start
_start:
    movem.l %a1-%a2, -(%sp)

    /* SEBlock.seStatus (+2) = 1 (success) */
    move.w  #1, 2(%a0)

    tst.b   0x0CB2
    bne.s   1f
    movea.l #0x00A00000, %a1
    movea.l #0x00FF000C, %a2
    bra.s   2f
1:
    movea.l #0xFA000000, %a1
    movea.l #0x50FF000C, %a2
2:
    move.l  #0x80000000, (%a1)      /* ETH_CTRL soft reset */
    clr.l   (%a1)                   /* Release soft reset, disabled */
    move.l  #0x504D4131, (%a2)      /* 'PMA1' */

    movem.l (%sp)+, %a1-%a2
    rts
