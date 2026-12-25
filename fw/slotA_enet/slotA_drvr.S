/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $A Macintosh Device Manager Header & .ENET Fast-Path Trampolines */

    .equ ENET_OFF_RX_PTR, 16
    .equ ENET_OFF_RX_REM, 20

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
 * C callee saves D2-D7/A2-A6, so only save caller-clobbered D1/A0-A1.
 */
isr_trampoline:
    movem.l %d1/%a0-%a1, -(%sp)
    move.l  %a1, -(%sp)
    bsr.w   enet_rx_isr
    addq.l  #4, %sp
    moveq   #1, %d0
    movem.l (%sp)+, %d1/%a0-%a1
    rts

vbl_trampoline:
    movem.l %d0-%d1/%a0-%a1, -(%sp)
    move.w  #1, 10(%a0)             /* vblCount = 1 (60 Hz RX pump) */
    move.l  14(%a0), -(%sp)         /* enet_state_t *st */
    bsr.w   enet_vbl_poll
    addq.l  #4, %sp
    movem.l (%sp)+, %d0-%d1/%a0-%a1
    rts

/* Fast 68020 block copy helper for both assembly ReadPacket/ReadRest and C callers.
 * Internal ABI: A0 = src, A1 = dst, D0.l = byte count (> 0).
 * Advances A0 and A1 by D0 bytes. Clobbers D0, D2; preserves all other regs.
 */
enet_copy_core:
    cmpi.l  #32, %d0
    blo.s   .Lcc_tail
    /* Align destination to even address for aligned 16-bit bus writes */
    move.l  %a1, %d2
    btst    #0, %d2
    beq.s   .Lcc_even
    move.b  (%a0)+, (%a1)+
    subq.l  #1, %d0
.Lcc_even:
    move.l  %d0, %d2
    lsr.l   #5, %d2                 /* count of 32-byte blocks */
    beq.s   .Lcc_tail
    andi.l  #31, %d0                /* remaining bytes 0..31 */
    movem.l %d3-%d7/%a2/%a5-%a6, -(%sp)
    subq.l  #1, %d2
.Lcc_blk32:
    movem.l (%a0)+, %d3-%d7/%a2/%a5-%a6
    movem.l %d3-%d7/%a2/%a5-%a6, (%a1)
    lea     32(%a1), %a1
    dbf     %d2, .Lcc_blk32
    movem.l (%sp)+, %d3-%d7/%a2/%a5-%a6
.Lcc_tail:
    move.l  %d0, %d2
    lsr.l   #2, %d2
    beq.s   .Lcc_bytes
    subq.l  #1, %d2
.Lcc_lw:
    move.l  (%a0)+, (%a1)+
    dbf     %d2, .Lcc_lw
.Lcc_bytes:
    btst    #1, %d0
    beq.s   .Lcc_b1
    move.w  (%a0)+, (%a1)+
.Lcc_b1:
    btst    #0, %d0
    beq.s   .Lcc_done
    move.b  (%a0)+, (%a1)+
.Lcc_done:
    rts

/* C-callable wrapper: void enet_memcpy_fast(uint8_t *dst, const uint8_t *src, uint32_t n) */
    .global enet_memcpy_fast
enet_memcpy_fast:
    move.l  12(%sp), %d0
    beq.s   .Lmc_ret
    move.l  %d2, -(%sp)
    movea.l 8(%sp), %a1             /* dst */
    movea.l 12(%sp), %a0            /* src */
    bsr.s   enet_copy_core
    move.l  (%sp)+, %d2
.Lmc_ret:
    rts

/* Apple LAP / .ENET ReadPacket (+0) reached via st->ph_tramp (in A4).
 * Input:  D3.w = req_len (unsigned), A3 = dest buffer (0 = discard), A4 = st.
 * Output: D3.w = req - actual (Z=1 iff 0), D1.w = remaining bytes, A3 += actual, D0 = 0.
 * Preserves D2, D4-D7, A0-A2, A4-A6.
 */
do_read_pkt:
    movem.l %d2/%a0-%a1, -(%sp)
    moveq   #0, %d0
    move.w  %d3, %d0                /* d0 = req_len */
    moveq   #0, %d1
    move.w  ENET_OFF_RX_REM(%a4), %d1 /* d1 = rem */
    cmp.l   %d1, %d0
    bls.s   .Lrp_min_ok
    move.l  %d1, %d0                /* d0 = actual = min(req_len, rem) */
.Lrp_min_ok:
    sub.w   %d0, %d1                /* d1.w = rem_after */
    move.w  %d1, ENET_OFF_RX_REM(%a4)
    sub.w   %d0, %d3                /* d3.w = req_len - actual */
    movea.l ENET_OFF_RX_PTR(%a4), %a0
    move.l  %a3, %d2
    beq.s   .Lrp_discard
    tst.b   0x0CB2.w
    bne.s   .Lrp_clean_ok
    andi.l  #0x00FFFFFF, %d2
    beq.s   .Lrp_discard
    movea.l %d2, %a3
.Lrp_clean_ok:
    tst.l   %d0
    beq.s   .Lrp_done
    movea.l %a3, %a1
    bsr.w   enet_copy_core
    movea.l %a1, %a3
    move.l  %a0, ENET_OFF_RX_PTR(%a4)
    bra.s   .Lrp_done
.Lrp_discard:
    adda.l  %d0, %a0
    move.l  %a0, ENET_OFF_RX_PTR(%a4)
.Lrp_done:
    movem.l (%sp)+, %d2/%a0-%a1
    moveq   #0, %d0
    tst.w   %d3
    rts

/* Apple LAP / .ENET ReadRest (+2) reached via st->ph_tramp (in A4).
 * Input:  D3.w = req_len (unsigned), A3 = dest buffer (0 = discard), A4 = st.
 * Output: D3.w = req - rem_before (signed), D1.w = 0, A3 += actual (if A3!=0), D0 = 0, Z = 1.
 * Preserves D2, D4-D7, A0-A2, A4-A6.
 */
do_read_rest:
    movem.l %d2/%a0-%a1, -(%sp)
    moveq   #0, %d0
    move.w  %d3, %d0                /* d0 = req_len */
    moveq   #0, %d1
    move.w  ENET_OFF_RX_REM(%a4), %d1 /* d1 = rem_before */
    clr.w   ENET_OFF_RX_REM(%a4)
    sub.w   %d1, %d3                /* d3.w = req_len - rem_before (signed) */
    cmp.l   %d1, %d0
    bls.s   .Lrr_min_ok
    move.l  %d1, %d0                /* d0 = actual = min(req_len, rem_before) */
.Lrr_min_ok:
    move.l  %a3, %d2
    beq.s   .Lrr_done
    tst.b   0x0CB2.w
    bne.s   .Lrr_clean_ok
    andi.l  #0x00FFFFFF, %d2
    beq.s   .Lrr_done
    movea.l %d2, %a3
.Lrr_clean_ok:
    tst.l   %d0
    beq.s   .Lrr_done
    movea.l ENET_OFF_RX_PTR(%a4), %a0
    movea.l %a3, %a1
    bsr.w   enet_copy_core
    movea.l %a1, %a3
.Lrr_done:
    moveq   #0, %d1
    movem.l (%sp)+, %d2/%a0-%a1
    moveq   #0, %d0                 /* sets Z = 1 (CRC OK) */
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
    movem.l %d1/%a0-%a1, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.w   enet_driver_prime
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1/%a0-%a1
    btst    #1, 6(%a0)
    bne.s   1f
    movea.l 0x08FC, %a0
    jmp     (%a0)
1:
    rts

drvr_ctl:
    movem.l %d1/%a0-%a1, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.w   enet_driver_ctl
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1/%a0-%a1
    btst    #1, 6(%a0)
    bne.s   1f
    movea.l 0x08FC, %a0
    jmp     (%a0)
1:
    rts

drvr_status:
    movem.l %d1/%a0-%a1, -(%sp)
    move.l  %a1, -(%sp)
    move.l  %a0, -(%sp)
    bsr.w   enet_driver_status
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1/%a0-%a1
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
