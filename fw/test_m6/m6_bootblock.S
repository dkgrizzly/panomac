/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac M6 Macintosh Boot Block Test Payload (runs via ROM StartBoot 0x40801D38)
 * Verifies 32-bit BOT HD R/W + Status/Control, 24-bit SwapMMUMode R/W,
 * _SCSIDispatch INQUIRY, and USB UFI 1.44 MB Floppy .Sony R/W + FormatList.
 */

    .text
    .global _start
_start:
    .short  0x4C4B                  /* +0:  'LK' boot block magic */
    bra.w   boot_entry              /* +2:  ROM jumps to %fp@(2) when bbVersion==0x44xx */
    .short  0x4418                  /* +6:  bbVersion (0x44 = 'D' System 6/7 new format) */
    .short  0x0000                  /* +8:  bbPageFlags */
    .byte   6
    .ascii  "System "
    .balign 2
    .org    0x8A

boot_entry:
    lea     -640(%sp), %sp
    /* Stack layout:
     *   0(%sp)..63(%sp):   IOParam / CntrlParam
     *  64(%sp)..79(%sp):   SCSI CDB
     *  80(%sp)..103(%sp):  SCSI TIB (20 B)
     * 104(%sp)..119(%sp):  stat/msg/fmt scratch
     * 128(%sp)..639(%sp):  512-byte sector buffer
     */

    move.w  0x0210, %d6             /* BootDrive */
    move.l  0x030A, %a2             /* DrvQHdr.qHead */
find_boot_drv:
    move.l  %a2, %d0
    beq.w   fail_boot
    cmp.w   6(%a2), %d6             /* dQDrive == BootDrive? */
    beq.s   got_boot_drv
    movea.l (%a2), %a2
    bra.s   find_boot_drv
got_boot_drv:
    move.w  8(%a2), %d7             /* dQRefNum (.PanoUSB9) */
    beq.w   fail_boot

    /* 1. 32-bit BOT HD Status(csCode=8) & Control(csCode=23) */
    bsr.w   clear_pb
    move.w  %d6, 22(%a0)
    move.w  %d7, 24(%a0)
    move.w  #8, 26(%a0)
    .short  0xA005                  /* _Status */
    tst.w   %d0
    bne.w   fail_stat
    cmp.w   40(%a0), %d6
    bne.w   fail_stat

    bsr.w   clear_pb
    move.w  %d6, 22(%a0)
    move.w  %d7, 24(%a0)
    move.w  #23, 26(%a0)
    .short  0xA004                  /* _Control(ReturnDriveInfo) */
    tst.w   %d0
    bne.w   fail_ctl
    cmp.l   #0x00000401, 28(%a0)
    bne.w   fail_ctl

    /* 2. 32-bit BOT HD _Write & _Read round-trip at offset 4096 */
    move.l  #0x504D3631, %d3
    bsr.w   fill_pattern
    bsr.w   clear_pb
    move.w  %d6, 22(%a0)
    move.w  %d7, 24(%a0)
    lea     128(%sp), %a1
    move.l  %a1, 32(%a0)
    move.l  #512, 36(%a0)
    move.w  #1, 44(%a0)             /* fsFromStart */
    move.l  #4096, 46(%a0)
    .short  0xA003                  /* _Write */
    tst.w   %d0
    bne.w   fail_wr32

    bsr.w   zero_buf
    bsr.w   clear_pb
    move.w  %d6, 22(%a0)
    move.w  %d7, 24(%a0)
    lea     128(%sp), %a1
    move.l  %a1, 32(%a0)
    move.l  #512, 36(%a0)
    move.w  #1, 44(%a0)
    move.l  #4096, 46(%a0)
    .short  0xA002                  /* _Read */
    tst.w   %d0
    bne.w   fail_rd32
    move.l  #0x504D3631, %d3
    bsr.w   verify_pattern
    tst.l   %d0
    bne.w   fail_cmp32

    /* 3. Switch to 24-bit mode via _SwapMMUMode, verify _Read, restore 32-bit mode.
     * Allocate 4 KB in SysZone (< 8 MB) so stack and buffer share identical
     * physical addresses across 24-bit and 32-bit MMU modes.
     */
    move.l  #4096, %d0
    .short  0xA71E                  /* _NewPtrSysClear */
    tst.w   %d0
    bne.w   fail_rd24
    movea.l %a0, %a3                /* save low-RAM 4 KB block */

    move.l  %sp, %a4                /* save original SP */
    lea     3072(%a3), %sp          /* switch to < 8 MB stack before 24-bit mode */
    moveq   #0, %d0
    .short  0xA05D                  /* _SwapMMUMode(24-bit), returns prev in %d0 */
    move.w  %d0, -(%a4)             /* save previous MMU mode on saved stack */

    movea.l %a3, %a0                /* clear 64-byte pb */
    moveq   #15, %d0
1:
    clr.l   (%a0)+
    dbf     %d0, 1b
    movea.l %a3, %a0
    move.w  %d6, 22(%a0)
    move.w  %d7, 24(%a0)
    lea     1024(%a3), %a1
    move.l  %a1, 32(%a0)
    move.l  #512, 36(%a0)
    move.w  #1, 44(%a0)
    move.l  #4096, 46(%a0)
    .short  0xA002                  /* _Read in 24-bit mode */
    move.w  %d0, %d4

    move.w  (%a4)+, %d0
    ext.l   %d0
    .short  0xA05D                  /* restore previous MMU mode */
    movea.l %a4, %sp                /* restore original SP */

    tst.w   %d4
    bne.w   fail_rd24
    lea     1024(%a3), %a1
    moveq   #127, %d0
    move.l  #0x504D3631, %d1
2:
    cmp.l   (%a1)+, %d1
    bne.w   fail_rd24
    addq.l  #1, %d1
    dbf     %d0, 2b
    movea.l %a3, %a0
    .short  0xA01F                  /* _DisposPtr */

    /* 4. _SCSIDispatch INQUIRY on SCSI ID 0 */
    move.l  #0x504D3634, 0x50FF000C
    clr.w   -(%sp)
    move.w  #1, -(%sp)              /* SCSIGet */
    .short  0xA815
    move.w  (%sp)+, %d0
    bne.w   fail_scsi

    clr.w   -(%sp)
    clr.w   -(%sp)                  /* targetID = 0 */
    move.w  #2, -(%sp)              /* SCSISelect */
    .short  0xA815
    move.w  (%sp)+, %d0
    bne.w   fail_scsi

    lea     64(%sp), %a1
    move.l  #0x12000000, (%a1)      /* INQUIRY 36 B */
    move.w  #0x2400, 4(%a1)

    clr.w   -(%sp)
    move.l  %a1, -(%sp)
    move.w  #6, -(%sp)
    move.w  #3, -(%sp)              /* SCSICmd */
    .short  0xA815
    move.w  (%sp)+, %d0
    bne.w   fail_scsi

    bsr.w   zero_buf
    lea     80(%sp), %a1            /* TIB: scInc(buf, 36); scStop */
    move.w  #1, 0(%a1)
    lea     128(%sp), %a2
    move.l  %a2, 2(%a1)
    move.l  #36, 6(%a1)
    move.w  #7, 10(%a1)

    clr.w   -(%sp)
    move.l  %a1, -(%sp)
    move.w  #5, -(%sp)              /* SCSIRead */
    .short  0xA815
    move.w  (%sp)+, %d0
    bne.w   fail_scsi

    clr.w   -(%sp)
    pea     104(%sp)                /* &stat */
    pea     106(%sp)                /* &msg */
    move.l  #300, -(%sp)
    move.w  #4, -(%sp)              /* SCSIComplete */
    .short  0xA815
    move.w  (%sp)+, %d0
    bne.w   fail_scsi

    cmp.l   #0x50414E4F, 136(%sp)   /* inq[8..11] == "PANO" */
    bne.w   fail_scsi

    /* 5. Find USB UFI 1.44 MB Floppy (2880 blocks) in DrvQHdr and test _Status + R/W */
    move.l  0x030A, %a2
find_ufi:
    move.l  %a2, %d0
    beq.w   fail_ufi
    cmp.w   8(%a2), %d7
    bne.s   next_ufi
    cmp.w   #2880, 12(%a2)
    bne.s   next_ufi
    tst.w   14(%a2)
    beq.s   found_ufi
next_ufi:
    movea.l (%a2), %a2
    bra.s   find_ufi

found_ufi:
    move.w  6(%a2), %d5             /* UFI drvNum */
    bsr.w   clear_pb
    move.w  %d5, 22(%a0)
    move.w  %d7, 24(%a0)
    move.w  #1, 28(%a0)
    lea     108(%sp), %a1
    move.l  %a1, 30(%a0)
    move.w  #6, 26(%a0)
    .short  0xA005                  /* _Status(ReturnFormatList) */
    tst.w   %d0
    bne.w   fail_ufi
    cmp.l   #2880, 108(%sp)
    bne.w   fail_ufi

    move.l  #0x55464936, %d3
    bsr.w   fill_pattern
    bsr.w   clear_pb
    move.w  %d5, 22(%a0)
    move.w  %d7, 24(%a0)
    lea     128(%sp), %a1
    move.l  %a1, 32(%a0)
    move.l  #512, 36(%a0)
    move.w  #1, 44(%a0)
    move.l  #1024, 46(%a0)
    .short  0xA003                  /* _Write UFI sector 2 */
    tst.w   %d0
    bne.w   fail_ufi

    bsr.w   zero_buf
    bsr.w   clear_pb
    move.w  %d5, 22(%a0)
    move.w  %d7, 24(%a0)
    lea     128(%sp), %a1
    move.l  %a1, 32(%a0)
    move.l  #512, 36(%a0)
    move.w  #1, 44(%a0)
    move.l  #1024, 46(%a0)
    .short  0xA002                  /* _Read UFI sector 2 */
    tst.w   %d0
    bne.w   fail_ufi
    move.l  #0x55464936, %d3
    bsr.w   verify_pattern
    tst.l   %d0
    bne.w   fail_ufi

    /* Success! Publish 'PM6O' to SYS_SCRATCH and idle cleanly */
    move.l  #0x504D364F, 0x50FF000C
halt_ok:
    bra.s   halt_ok

clear_pb:
    movea.l %sp, %a0
    addq.l  #4, %a0
    moveq   #15, %d0
1:
    clr.l   (%a0)+
    dbf     %d0, 1b
    lea     4(%sp), %a0
    rts

zero_buf:
    lea     132(%sp), %a1
    moveq   #127, %d0
1:
    clr.l   (%a1)+
    dbf     %d0, 1b
    rts

fill_pattern:
    lea     132(%sp), %a1
    moveq   #127, %d0
    move.l  %d3, %d1
1:
    move.l  %d1, (%a1)+
    addq.l  #1, %d1
    dbf     %d0, 1b
    rts

verify_pattern:
    lea     132(%sp), %a1
    moveq   #127, %d0
    move.l  %d3, %d1
1:
    cmp.l   (%a1)+, %d1
    bne.s   2f
    addq.l  #1, %d1
    dbf     %d0, 1b
    moveq   #0, %d0
    rts
2:
    moveq   #-1, %d0
    rts

fail_boot:  moveq #1, %d0; bra.s fail_out
fail_stat:  moveq #2, %d0; bra.s fail_out
fail_ctl:   moveq #3, %d0; bra.s fail_out
fail_wr32:  moveq #4, %d0; bra.s fail_out
fail_rd32:  moveq #5, %d0; bra.s fail_out
fail_cmp32: moveq #6, %d0; bra.s fail_out
fail_rd24:  moveq #7, %d0; bra.s fail_out
fail_scsi:  moveq #8, %d0; bra.s fail_out
fail_ufi:   moveq #9, %d0
fail_out:
    or.l    #0xBAD60000, %d0
    move.l  %d0, 0x50FF000C
    bra.s   halt_ok
