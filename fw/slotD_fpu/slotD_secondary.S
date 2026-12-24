/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $D NuBus Declaration ROM SecondaryInit (68020 PIC)
 * Executed by System 6/7 StartInit on every boot; opens .PanoFPU via
 * _SReadDrvrName + _OpenSlot on dynamic seSlot so Vector 11 FPU emulation
 * is installed automatically before INITs / applications run.
 */

    .text
    .global _start
_start:
    movem.l %d0-%d7/%a0-%a6, -(%sp)
    movea.l %a0, %a5                /* %a5 -> caller SEBlock (24 B) */
    move.w  #1, 2(%a5)              /* seStatus = 1 (success) */

    /* Workspace on stack:
     *   0..255  : name_buf (256 B)
     * 256..279  : local_se (24 B)
     * 280..335  : sp_blk   (56 B)
     * 336..391  : io_pb    (56 B)
     */
    lea     -400(%sp), %sp
    movea.l %sp, %a0
    moveq   #99, %d0
1:
    clr.l   (%a0)+
    dbf     %d0, 1b

    /* _SReadDrvrName (d0 = 25, _SlotManager = 0xA06E) for dynamic slot, sRsrcId $80 (.PanoFPU) */
    lea     280(%sp), %a0
    move.l  %sp, 0(%a0)             /* spResult = name_buf */
    move.b  0(%a5), 49(%a0)         /* spSlot = seSlot */
    move.b  #0x80, 50(%a0)          /* spId   = 0x80 */
    moveq   #25, %d0
    .short  0xA06E
    tst.w   %d0
    bne.s   sec_done

    lea     256(%sp), %a2           /* local_se */
    lea     336(%sp), %a1           /* io_pb */
    move.b  0(%a5), 0(%a2)          /* seSlot */
    move.b  #0x80, 1(%a2)           /* seRsrcId */
    move.l  %sp, 12(%a2)            /* seDevice name ptr */
    clr.b   16(%a2)

    move.l  %sp, 18(%a1)            /* ioNamePtr = name_buf */
    clr.b   27(%a1)                 /* ioPermssn = 0 */
    clr.l   28(%a1)                 /* ioMix = 0 */
    move.w  #0x0001, 32(%a1)        /* ioFlags = fMulti */
    move.l  %a2, 34(%a1)            /* ioSEBlkPtr = local_se */

    movea.l %a1, %a0
    .short  0xA200                  /* _OpenSlot */

sec_done:
    lea     400(%sp), %sp
    tst.b   0x0CB2
    bne.s   2f
    move.l  #0x504D4432, 0x00FF000C /* 'PMD2' via 24-bit alias */
    bra.s   3f
2:
    move.l  #0x504D4432, 0x50FF000C /* 'PMD2' via 32-bit alias */
3:
    movem.l (%sp)+, %d0-%d7/%a0-%a6
    rts
