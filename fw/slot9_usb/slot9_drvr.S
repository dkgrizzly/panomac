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
    lea     fpu_fline_trampoline(%pc), %a3
    move.l  %a3, -(%sp)             /* fpu_fn */
    lea     gne_trampoline(%pc), %a0
    move.l  %a0, -(%sp)             /* gne_fn */
    lea     scsi_dispatch_trampoline(%pc), %a3
    lea     vbl_trampoline(%pc), %a2
    move.l  %a3, -(%sp)             /* scsi_fn */
    move.l  %a2, -(%sp)             /* vbl_fn */
    move.l  %a1, -(%sp)             /* dce_ptr */
    bsr.l   usb9_driver_open
    lea     24(%sp), %sp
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

fpu_fline_trampoline:
    move.l  %a6, -(%sp)             /* save orig a6; 4(sp)=ctx */
    movea.l 4(%sp), %a6             /* a6 = &st->fpu */
    movem.l %d0-%d7/%a0-%a5, (%a6)  /* save d0..d7, a0..a5 -> +0..+52 */
    move.l  (%sp)+, 56(%a6)         /* save orig a6 -> +56 */
    addq.l  #4, %sp                 /* pop ctx pushed by stub */
    move.w  (%sp)+, %d0             /* sr */
    move.w  %d0, 72(%a6)            /* frame.sr */
    move.l  (%sp)+, 64(%a6)         /* frame.pc */
    move.w  (%sp)+, 74(%a6)         /* frame.fmt_vec */
    move.l  %sp, 68(%a6)            /* frame.orig_ssp (after 8B frame) */
    btst    #13, %d0
    bne.s   1f
    movec   %usp, %a0
    move.l  %a0, 60(%a6)            /* user mode: a[7] = USP */
    bra.s   2f
1:
    move.l  %sp, 60(%a6)            /* supervisor mode: a[7] = SSP before trap */
2:
    ori.w   #0x0700, %sr            /* mask IRQs while using emu_stack */
    lea     1104(%a6), %sp          /* switch to private ctx->emu_stack */
    move.l  %a6, -(%sp)
    bsr.l   usb9_fpu_emulate
    addq.l  #4, %sp
    tst.l   %d0
    bne.s   fpu_passthrough
    btst    #5, 72(%a6)             /* high byte bit 5 = srSupervisor */
    bne.s   3f
    movea.l 60(%a6), %a0
    movec   %a0, %usp
    movea.l 68(%a6), %a1            /* orig_ssp */
    bra.s   4f
3:
    movea.l 60(%a6), %a1            /* updated SSP */
4:
    move.w  74(%a6), -(%a1)
    move.l  64(%a6), -(%a1)
    move.w  72(%a6), -(%a1)
    movea.l %a1, %sp
    movem.l (%a6), %d0-%d7/%a0-%a5
    movea.l 56(%a6), %a6
    rte
fpu_passthrough:
    movea.l 68(%a6), %a1            /* orig_ssp */
    move.w  74(%a6), -(%a1)
    move.l  64(%a6), -(%a1)
    move.w  72(%a6), -(%a1)
    move.l  76(%a6), -(%a1)         /* ctx->orig_vec11 */
    movea.l %a1, %sp
    movem.l (%a6), %d0-%d7/%a0-%a5
    movea.l 56(%a6), %a6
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
