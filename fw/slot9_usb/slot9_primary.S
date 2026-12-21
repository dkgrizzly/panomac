/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $9 NuBus Declaration ROM PrimaryInit (68020 PIC)
 * Verifies ISP1760BE HC_SCRATCH readback and releases USB2513 I2C bus.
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
    /* Release USB2513 open-drain I2C SCL/SDA lines (UHUB_I2C_OUT = 3) and select 16-bit bus */
    move.l  #3, 0x40008(%a1)
    move.l  0x40004(%a1), %d1
    clr.l   0x0300(%a1)             /* ISP_HW_MODE_CTRL = 0 (16-bit async bus) */

    /* Write and readback ISP1760 HC_SCRATCH (+0x0308); allow PMRD-only fallback if SYS_ROMDISK != 0 */
    move.l  #0x504D3931, %d0        /* 'PM91' */
    move.l  %d0, 0x0308(%a1)
    move.l  0x0308(%a1), %d2
    cmp.l   %d0, %d2
    beq.s   3f
    tst.l   0x14(%a2)               /* SYS_ROMDISK (+0x20 relative to +0x0C) */
    bne.s   3f
    move.l  #0xBAD90001, (%a2)
    bra.s   4f
3:
    move.l  %d0, (%a2)
4:
    movem.l (%sp)+, %d0-%d2/%a1-%a2
    rts
