/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $A NuBus Declaration ROM PrimaryInit (68020 PIC)
 * Soft-resets KSZ8721BL/eth_mac core and marks SYS_SCRATCH = 'PMA1'.
 */

    .text
    .global _start
_start:
    movem.l %d0-%d1/%a1-%a2, -(%sp)

    /* SEBlock.seStatus (+2) = 1 (success) */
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
    move.l  #0x80000000, (%a1)      /* ETH_CTRL soft reset */
    clr.l   (%a1)                   /* Release soft reset, disabled */
    move.l  #0x504D4131, (%a2)      /* 'PMA1' */

    movem.l (%sp)+, %d0-%d1/%a1-%a2
    rts
