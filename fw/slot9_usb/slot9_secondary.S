/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $9 NuBus Declaration ROM SecondaryInit (68020 PIC) */

    .text
    .global _start
_start:
    move.w  #1, 2(%a0)
    tst.b   0x0CB2
    bne.s   1f
    move.l  #0x504D3932, 0x00FF000C   /* 'PM92' via 24-bit alias */
    rts
1:
    move.l  #0x504D3932, 0x50FF000C   /* 'PM92' via 32-bit alias */
    rts
