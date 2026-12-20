/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac M9 ROM Disk Boot Block Payload (tests page-crossing R/W without USB) */

    .text
    .global _start
_start:
    .short  0x4C4B                  /* +0:  'LK' boot block magic */
    bra.w   rd_entry                /* +2:  entry from ROM StartBoot */
    .short  0x4418                  /* +6:  bbVersion (System 6/7 new format) */
    .short  0x0000
    .byte   6
    .ascii  "System "
    .balign 2
    .org    0x8A

rd_entry:
    lea     -600(%sp), %sp
    move.w  0x0210, %d6             /* BootDrive */
    move.l  0x030A, %a2             /* DrvQHdr.qHead */
1:
    move.l  %a2, %d0
    beq.w   fail_rd
    cmp.w   6(%a2), %d6
    beq.s   2f
    movea.l (%a2), %a2
    bra.s   1b
2:
    move.w  8(%a2), %d7             /* dQRefNum */
    beq.w   fail_rd

    bsr.w   clr_pb
    move.w  %d6, 22(%a0)
    move.w  %d7, 24(%a0)
    move.w  #8, 26(%a0)
    .short  0xA005                  /* _Status */
    tst.w   %d0
    bne.w   fail_rd
    cmp.w   40(%a0), %d6
    bne.w   fail_rd

    lea     72(%sp), %a1
    moveq   #127, %d0
    move.l  #0x52443634, %d1
3:
    move.l  %d1, (%a1)+
    addq.l  #1, %d1
    dbf     %d0, 3b

    bsr.w   clr_pb
    move.w  %d6, 22(%a0)
    move.w  %d7, 24(%a0)
    lea     72(%sp), %a1
    move.l  %a1, 32(%a0)
    move.l  #512, 36(%a0)
    move.w  #1, 44(%a0)
    move.l  #33280, 46(%a0)          /* LBA 65 (rd_page=1, offset=512) */
    .short  0xA003                  /* _Write */
    tst.w   %d0
    bne.w   fail_rd

    lea     72(%sp), %a1
    moveq   #127, %d0
4:
    clr.l   (%a1)+
    dbf     %d0, 4b

    bsr.w   clr_pb
    move.w  %d6, 22(%a0)
    move.w  %d7, 24(%a0)
    lea     72(%sp), %a1
    move.l  %a1, 32(%a0)
    move.l  #512, 36(%a0)
    move.w  #1, 44(%a0)
    move.l  #33280, 46(%a0)
    .short  0xA002                  /* _Read */
    tst.w   %d0
    bne.w   fail_rd

    lea     72(%sp), %a1
    moveq   #127, %d0
    move.l  #0x52443634, %d1
5:
    cmp.l   (%a1)+, %d1
    bne.w   fail_rd
    addq.l  #1, %d1
    dbf     %d0, 5b

    move.l  #0x504D3952, 0x50FF000C /* 'PM9R' */
halt_ok:
    bra.s   halt_ok

fail_rd:
    move.l  #0xBAD90099, 0x50FF000C
    bra.s   halt_ok

clr_pb:
    movea.l %sp, %a0
    addq.l  #4, %a0
    moveq   #15, %d0
6:
    clr.l   (%a0)+
    dbf     %d0, 6b
    lea     4(%sp), %a0
    rts
