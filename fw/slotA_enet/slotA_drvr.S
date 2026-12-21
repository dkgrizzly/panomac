/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $A Macintosh Device Manager Header & .ENET Trampolines */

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
    .byte   5
    .ascii  ".ENET"
    .balign 2

drvr_open:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    lea     do_read_rest(%pc), %a3
    lea     do_read_pkt(%pc), %a2
    move.l  %a3, -(%sp)             /* read_rest_fn */
    move.l  %a2, -(%sp)             /* read_pkt_fn */
    lea     vbl_trampoline(%pc), %a2
    move.l  %a2, -(%sp)             /* vbl_fn */
    move.l  %a1, -(%sp)             /* dce_ptr */
    move.l  %a0, -(%sp)             /* pb_ptr */
    bsr.w   enet_driver_open
    lea     20(%sp), %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts

vbl_trampoline:
    movem.l %d0-%d7/%a0-%a6, -(%sp)
    move.w  #1, 10(%a0)             /* vblCount = 1 (60 Hz RX pump) */
    move.l  14(%a0), -(%sp)         /* enet_state_t *st */
    bsr.w   enet_vbl_poll
    addq.l  #4, %sp
    movem.l (%sp)+, %d0-%d7/%a0-%a6
    rts

/* Apple LAP / .ENET ReadPacket (+0) and ReadRest (+2) handlers reached via st->ph_tramp (in A4).
 * Input: D3.w = bytes requested, A3 = dest buffer (0 = discard), A4 = st.
 * On return: D3.w = 0, A3 advanced if ReadPacket & A3 != 0, D0 = 0.
 */
do_read_pkt:
    tst.w   %d3
    beq.s   rd_done
    movem.l %d0-%d2/%a0-%a1, -(%sp)
    move.l  %a3, -(%sp)             /* dst */
    ext.l   %d3
    move.l  %d3, -(%sp)             /* req_len */
    move.l  %a4, -(%sp)             /* st */
    bsr.w   enet_ph_read
    lea     12(%sp), %sp
    adda.l  %d0, %a3
    clr.w   %d3
    movem.l (%sp)+, %d0-%d2/%a0-%a1
rd_done:
    moveq   #0, %d0
    rts

do_read_rest:
    tst.w   %d3
    beq.s   rd_done
    movem.l %d0-%d2/%a0-%a1, -(%sp)
    move.l  %a3, -(%sp)             /* dst */
    ext.l   %d3
    move.l  %d3, -(%sp)             /* req_len */
    move.l  %a4, -(%sp)             /* st */
    bsr.w   enet_ph_read
    lea     12(%sp), %sp
    clr.w   %d3
    movem.l (%sp)+, %d0-%d2/%a0-%a1
    moveq   #0, %d0
    rts

    .global enet_call_ph
/* void enet_call_ph(void *fn, uint16_t ethertype, uint16_t rem_len,
 *                   const uint8_t *rha_ptr, const uint8_t *data_ptr, enet_state_t *st);
 */
enet_call_ph:
    movem.l %d2-%d7/%a2-%a6, -(%sp) /* 11*4 = 44 bytes */
    movea.l 48(%sp), %a2            /* fn */
    move.w  54(%sp), %d0            /* ethertype */
    move.w  58(%sp), %d1            /* rem_len */
    movea.l 60(%sp), %a0            /* rha_ptr */
    movea.l 64(%sp), %a1            /* data_ptr */
    movea.l 68(%sp), %a4            /* st->ph_tramp -> A4 */
    movea.l %a0, %a3
    jsr     (%a2)
    movem.l (%sp)+, %d2-%d7/%a2-%a6
    rts

drvr_prime:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.w   enet_driver_prime
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    btst    #1, 6(%a0)
    bne.s   1f
    movea.l 0x08FC, %a0
    jmp     (%a0)
1:
    rts

drvr_ctl:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.w   enet_driver_ctl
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
    bsr.w   enet_driver_status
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
    bsr.w   enet_driver_close
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts
