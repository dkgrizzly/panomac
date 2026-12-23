/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $C Apple NuBus Video Driver Header (.Display_Video_Pano) */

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
    .byte   19
    .ascii  ".Display_Video_Pano"
    .balign 2

drvr_open:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    lea     vid_isr_trampoline(%pc), %a2
    move.l  %a2, -(%sp)             /* isr_fn */
    move.l  %a1, -(%sp)             /* dce_ptr */
    move.l  %a0, -(%sp)             /* pb_ptr */
    bsr.w   vid_driver_open
    lea     12(%sp), %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts

/* Slot Interrupt Queue handler: A1 = sqParm (vid_state_t *st).
 * Returns D0 != 0 if our VBL interrupt was pending and serviced.
 */
vid_isr_trampoline:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    movea.l %a1, %a3
    move.l  %a3, -(%sp)
    bsr.w   vid_isr_handler
    addq.l  #4, %sp
    tst.l   %d0
    beq.s   1f
    moveq   #0, %d0
    move.b  10(%a3), %d0            /* st->slot */
    movea.l 0x0D28, %a0             /* JVBLTask(D0 = slot) */
    jsr     (%a0)
    moveq   #1, %d0
    bra.s   2f
1:
    moveq   #0, %d0
2:
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts

drvr_prime:
    moveq   #-17, %d0
    btst    #1, 6(%a0)              /* noQueueBit */
    bne.s   1f
    movea.l 0x08FC, %a0             /* JIODone */
    jmp     (%a0)
1:
    rts

drvr_ctl:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.w   vid_driver_ctl
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    btst    #1, 6(%a0)
    bne.s   1f
    movea.l 0x08FC, %a0
    jmp     (%a0)
1:
    rts

drvr_status:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.w   vid_driver_status
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    btst    #1, 6(%a0)
    bne.s   1f
    movea.l 0x08FC, %a0
    jmp     (%a0)
1:
    rts

drvr_close:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.w   vid_driver_close
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts
