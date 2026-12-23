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
    lea     isr_trampoline(%pc), %a2
    move.l  %a2, -(%sp)             /* isr_fn */
    move.l  %a1, -(%sp)             /* dce_ptr */
    move.l  %a0, -(%sp)             /* pb_ptr */
    bsr.w   enet_driver_open
    lea     24(%sp), %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts

/* Mac IIci RBV Slot Interrupt Service Routine (_SIntInstall sqAddr).
 * Input: A1 = sqParm (enet_state_t *st). Returns D0.w = 1 (serviced).
 */
isr_trampoline:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    move.l  %a1, -(%sp)
    bsr.w   enet_rx_isr
    addq.l  #4, %sp
    moveq   #1, %d0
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
 * ReadPacket: D3.w = req - actual (Z=1 iff 0), D1.w = remaining bytes, A3 += actual.
 * ReadRest:   D3.w = req - rem_before (signed), D1.w = 0, Z=1 (CRC OK).
 */
do_read_pkt:
    movem.l %d2/%a0-%a1, -(%sp)
    subq.l  #4, %sp                 /* a3_adv output slot */
    pea     (%sp)                   /* &a3_adv */
    move.l  %a3, -(%sp)             /* dst */
    moveq   #0, %d0
    move.w  %d3, %d0                /* req_len (unsigned) */
    move.l  %d0, -(%sp)
    move.l  %a4, -(%sp)             /* st */
    bsr.w   enet_ph_read
    lea     16(%sp), %sp
    adda.l  (%sp)+, %a3
    move.w  %d0, %d3
    swap    %d0
    move.w  %d0, %d1
    movem.l (%sp)+, %d2/%a0-%a1
    moveq   #0, %d0
    tst.w   %d3
    rts

do_read_rest:
    movem.l %d2/%a0-%a1, -(%sp)
    subq.l  #4, %sp                 /* a3_adv output slot */
    pea     (%sp)                   /* &a3_adv */
    move.l  %a3, -(%sp)             /* dst */
    moveq   #0, %d0
    move.w  %d3, %d0                /* req_len (unsigned) */
    move.l  %d0, -(%sp)
    move.l  %a4, -(%sp)             /* st */
    bsr.w   enet_ph_read_rest
    lea     16(%sp), %sp
    adda.l  (%sp)+, %a3
    move.w  %d0, %d3
    moveq   #0, %d1
    movem.l (%sp)+, %d2/%a0-%a1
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
