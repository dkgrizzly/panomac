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
    lea     vbl_trampoline(%pc), %a2
    move.l  %a2, -(%sp)             /* vbl_fn */
    move.l  %a1, -(%sp)             /* dce_ptr */
    bsr.w   usb9_driver_open
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts

vbl_trampoline:
    movem.l %d0-%d7/%a0-%a6, -(%sp)
    move.w  #1, 10(%a0)             /* vblCount = 1 (re-arm 60 Hz poll) */
    move.l  14(%a0), -(%sp)         /* push usb9_state_t *st */
    bsr.w   usb9_vbl_poll
    addq.l  #4, %sp
    movem.l (%sp)+, %d0-%d7/%a0-%a6
    rts

drvr_prime:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.w   usb9_driver_prime
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    movea.l 0x08FC, %a0             /* JIODone */
    jmp     (%a0)

drvr_ctl:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.w   usb9_driver_ctl
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    movea.l 0x08FC, %a0             /* JIODone */
    jmp     (%a0)

drvr_status:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.w   usb9_driver_status
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    movea.l 0x08FC, %a0             /* JIODone */
    jmp     (%a0)

drvr_close:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    bsr.w   usb9_driver_close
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

    .global memcpy
memcpy:
    movea.l 4(%sp), %a0             /* dst */
    movea.l 8(%sp), %a1             /* src */
    move.l  12(%sp), %d1            /* len */
    beq.s   2f
1:
    move.b  (%a1)+, (%a0)+
    subq.l  #1, %d1
    bne.s   1b
2:
    move.l  4(%sp), %d0
    movea.l %d0, %a0
    rts
