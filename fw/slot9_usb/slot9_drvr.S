/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $9 Macintosh Device Manager Header & Trampolines (.PanoUSB9) */

    .section .text.drvr_hdr, "ax", @progbits
    .global _drvr_start
_drvr_start:
    .short  0x4F00                  /* drvrFlags: dRead|dWrit|dCtl|dStat|dNeedLock */
    .short  0x0000                  /* drvrDelay */
    .short  0x0000                  /* drvrEMask */
    .short  0x0000                  /* drvrMenu */
    .short  drvr_open   - _drvr_start
    .short  drvr_prime  - _drvr_start
    .short  drvr_ctl    - _drvr_start
    .short  drvr_status - _drvr_start
    .short  drvr_close  - _drvr_start
    .byte   9
    .ascii  ".PanoUSB9"
    .balign 2

drvr_open:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    lea     shutdown_trampoline(%pc), %a3
    move.l  %a3, -(%sp)             /* sd_fn */
    lea     gne_trampoline(%pc), %a0
    move.l  %a0, -(%sp)             /* gne_fn */
    lea     scsi_dispatch_trampoline(%pc), %a3
    lea     vbl_trampoline(%pc), %a2
    move.l  %a3, -(%sp)             /* scsi_fn */
    move.l  %a2, -(%sp)             /* vbl_fn */
    move.l  %a1, -(%sp)             /* dce_ptr */
    bsr.l   usb9_driver_open
    lea     20(%sp), %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts

shutdown_trampoline:
    movem.l %d0-%d7/%a0-%a6, -(%sp)
    move.l  60(%sp), -(%sp)         /* push st from sd_stub */
    bsr.l   usb9_shutdown_flush
    addq.l  #4, %sp
    movem.l (%sp)+, %d0-%d7/%a0-%a6
    addq.l  #4, %sp                 /* pop st */
    rts

scsi_dispatch_trampoline:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    movea.l 56(%sp), %a1            /* st */
    lea     60(%sp), %a0            /* caller frame: ret_pc, selector, args, OSErr */
    move.l  %a0, -(%sp)
    move.l  %a1, -(%sp)
    bsr.l   usb9_scsi_dispatch_c
    addq.l  #8, %sp
    tst.l   %d0
    blt.s   scsi_passthrough
    move.l  %d0, 56(%sp)            /* offset from &st to adjusted ret_pc */
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    adda.l  (%sp), %sp
    rts
scsi_passthrough:
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts                             /* pops orig_dispatch written at frame-4 */

vbl_trampoline:
    movem.l %d0-%d7/%a0-%a6, -(%sp)
    move.w  #1, 10(%a0)             /* vblCount = 1 (re-arm 60 Hz poll) */
    move.l  14(%a0), -(%sp)         /* push usb9_state_t *st */
    bsr.l   usb9_vbl_poll
    addq.l  #4, %sp
    movem.l (%sp)+, %d0-%d7/%a0-%a6
    rts

gne_trampoline:
    movem.l %d0-%d7/%a0-%a6, -(%sp)
    move.l  60(%sp), -(%sp)         /* st */
    bsr.l   usb9_gne_poll
    addq.l  #4, %sp
    move.l  %d0, 60(%sp)            /* overwrite pushed st with orig_gne (or 0) */
    beq.s   1f
    movem.l (%sp)+, %d0-%d7/%a0-%a6
    rts                             /* tail-call orig_gne */
1:
    movem.l (%sp)+, %d0-%d7/%a0-%a6
    addq.l  #4, %sp
    rts

drvr_prime:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.l   usb9_driver_prime
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    btst    #1, 6(%a0)              /* noQueueBit (ioTrap bit 9 = 0x0200) */
    bne.s   1f
    movea.l 0x08FC, %a0             /* JIODone */
    jmp     (%a0)
1:
    rts

drvr_ctl:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.l   usb9_driver_ctl
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    btst    #1, 6(%a0)              /* noQueueBit (ioTrap bit 9 = 0x0200) */
    bne.s   1f
    movea.l 0x08FC, %a0             /* JIODone */
    jmp     (%a0)
1:
    rts

drvr_status:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.l   usb9_driver_status
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    btst    #1, 6(%a0)              /* noQueueBit (ioTrap bit 9 = 0x0200) */
    bne.s   1f
    movea.l 0x08FC, %a0             /* JIODone */
    jmp     (%a0)
1:
    rts

drvr_close:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    bsr.l   usb9_driver_close
    addq.l  #4, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts

    .global memset
memset:
    movea.l 4(%sp), %a0             /* dst */
    move.l  8(%sp), %d0             /* val */
    move.l  12(%sp), %d1            /* len */
    beq.s   2f
1:
    move.b  %d0, (%a0)+
    subq.l  #1, %d1
    bne.s   1b
2:
    move.l  4(%sp), %d0
    movea.l %d0, %a0
    rts

/* Fast 68020 block copy core (32-byte movem.l loop, arbitrary alignment & length).
 * In:  A0 = src, A1 = dst, D0.l = len (> 0).
 * Out: A0 += len, A1 += len; clobbers D0, D1. Preserves D2-D7/A2-A6.
 */
usb9_copy_core:
    cmpi.l  #32, %d0
    blo.s   .Lu9_tail
    move.l  %a1, %d1
    btst    #0, %d1
    beq.s   .Lu9_even
    move.b  (%a0)+, (%a1)+
    subq.l  #1, %d0
.Lu9_even:
    move.l  %d0, %d1
    lsr.l   #5, %d1                 /* 32-byte blocks */
    beq.s   .Lu9_tail
    andi.l  #31, %d0
    movem.l %d2-%d7/%a2/%a5, -(%sp) /* 8 regs = 32 bytes */
.Lu9_blk32:
    movem.l (%a0)+, %d2-%d7/%a2/%a5
    movem.l %d2-%d7/%a2/%a5, (%a1)
    lea     32(%a1), %a1
    subq.l  #1, %d1
    bne.s   .Lu9_blk32
    movem.l (%sp)+, %d2-%d7/%a2/%a5
.Lu9_tail:
    move.l  %d0, %d1
    lsr.l   #2, %d1
    beq.s   .Lu9_bytes
    subq.l  #1, %d1
.Lu9_lw:
    move.l  (%a0)+, (%a1)+
    dbf     %d1, .Lu9_lw
.Lu9_bytes:
    btst    #1, %d0
    beq.s   .Lu9_b1
    move.w  (%a0)+, (%a1)+
.Lu9_b1:
    btst    #0, %d0
    beq.s   .Lu9_done
    move.b  (%a0)+, (%a1)+
.Lu9_done:
    rts

    .global usb9_copy_fast
    .global memcpy
usb9_copy_fast:
memcpy:
    move.l  12(%sp), %d0            /* len */
    beq.s   1f
    movea.l 4(%sp), %a1             /* dst */
    movea.l 8(%sp), %a0             /* src */
    bsr.s   usb9_copy_core
1:
    move.l  4(%sp), %d0
    movea.l %d0, %a0
    rts
