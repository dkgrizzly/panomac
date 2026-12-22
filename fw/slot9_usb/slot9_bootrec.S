/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $9 NuBus sRsrcBootRec (id = 0x06)
 * Executed by Macintosh IIci ROM at startup when XPRAM DefaultStartup
 * selects Slot $9 sRsrcId $80. Opens .PanoUSB9 via _SReadDrvrName + _OpenSlot.
 */

    .text
    .global _start
_start:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    movea.l %a0, %a5                /* %a5 -> caller SEBlock (24 B) */
    tst.b   22(%a5)                 /* seBootState != 0 -> StartInit OpenAtStart pass; skip */
    beq.s   0f
    clr.w   2(%a5)
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts
0:

    /* Reserve and zero 400-byte workspace on stack:
     *   0(%sp)..255(%sp): name_buf (256 B)
     * 256(%sp)..279(%sp): local_se (24 B)
     * 280(%sp)..335(%sp): sp_blk   (56 B)
     * 336(%sp)..391(%sp): io_pb    (56 B)
     */
    lea     -400(%sp), %sp
    movea.l %sp, %a0
    moveq   #99, %d0
1:
    clr.l   (%a0)+
    dbf     %d0, 1b

    /* _SReadDrvrName (d0 = 25, _SlotManager = 0xA06E) */
    lea     280(%sp), %a0           /* %a0 -> sp_blk */
    move.l  %sp, 0(%a0)             /* spResult = name_buf */
    move.b  0(%a5), 49(%a0)         /* spSlot   = seSlot */
    move.b  1(%a5), 50(%a0)         /* spId     = seRsrcId */
    moveq   #25, %d0
    .short  0xA06E
    tst.w   %d0
    bne.s   boot_fail

    /* Populate local_se (%a2) and io_pb (%a1) per ROM 0x40800CB8..0x40800CE8 */
    lea     256(%sp), %a2           /* local_se */
    lea     336(%sp), %a1           /* io_pb */
    move.b  0(%a5), 0(%a2)          /* seSlot */
    move.b  1(%a5), 1(%a2)          /* seRsrcId */
    move.l  %sp, 12(%a2)            /* seDevice name ptr */
    clr.b   16(%a2)                 /* seDevice = 0 */

    move.l  %sp, 18(%a1)            /* ioNamePtr = name_buf */
    clr.b   27(%a1)                 /* ioPermssn = 0 */
    clr.l   28(%a1)                 /* ioMix = 0 */
    move.w  #0x0001, 32(%a1)        /* ioFlags = fMulti */
    move.l  %a2, 34(%a1)            /* ioSEBlkPtr = local_se */

    movea.l %a1, %a0
    .short  0xA200                  /* _OpenSlot */
    tst.w   %d0
    bne.s   boot_fail

    move.w  24(%a0), 20(%a5)        /* seRefNum = ioRefNum */
    move.b  17(%a5), %d0            /* sePartition = saved SCSI refnum lo-byte? */
    cmp.b   #0xD9, %d0
    bcs.s   boot_ok
    cmp.b   #0xDF, %d0
    bhi.s   boot_ok
    ext.w   %d0                     /* 0xD9..0xDF -> 0xFFD9..0xFFDF (-39..-33) */
    move.w  %d0, 20(%a5)            /* prefer user-selected SCSI ID */
boot_ok:
    clr.w   2(%a5)                  /* seStatus = noErr */
    bra.s   boot_done

boot_fail:
    move.w  %d0, 2(%a5)             /* seStatus = error */

boot_done:
    lea     400(%sp), %sp
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts
