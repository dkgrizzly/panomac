/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Position-Independent 68020 _BlockMove & Copy-Loop _WaitNextEvent Accelerator */

    .equ PNFS_OFF_MAGIC,       0
    .equ PNFS_OFF_ORIG_BM,     8
    .equ PNFS_OFF_ORIG_RD,     12
    .equ PNFS_OFF_ORIG_WR,     16
    .equ PNFS_OFF_ORIG_WNE,    20
    .equ PNFS_OFF_ENABLED,     24
    .equ PNFS_OFF_PROF_EN,     25
    .equ PNFS_OFF_WNE_OPT,     27
    .equ PNFS_OFF_BM_CALLS,    28
    .equ PNFS_OFF_BM_BYTES,    32
    .equ PNFS_OFF_BM_US,       36
    .equ PNFS_OFF_WNE_CALLS,   64
    .equ PNFS_OFF_WNE_US,      68
    .equ PNFS_OFF_WNE_FAST,    72
    .equ PNFS_OFF_LAST_IO_US,  76
    .equ PNFS_OFF_LAST_WNE_US, 80
    .equ PNFS_OFF_LAST_END_US, 84
    .equ PNFS_OFF_LAST_KIND,   88
    .equ PNFS_OFF_GAP_RW_WNE,  92
    .equ PNFS_OFF_WNE_ENTRY,   108
    .equ PNFS_OFF_WNE_HOOKED,  112
    .equ PNFS_OFF_WNE_REJ,     116
    .equ PNFS_OFF_WNE_SAMPLE,  120
    .equ PNFS_OFF_ORIG_IRQ1,   124
    .equ PNFS_OFF_IN_IO,       128
    .equ PNFS_OFF_PC_CNT,      132
    .equ PNFS_OFF_PC_BUF,      136

#ifdef M68K_QEMU_TEST
    .data
    .align 4
    .global pf_state_ptr
pf_state_ptr:
    .long   0
#endif

    .section .text.pnfs_hdr, "ax", @progbits
    .global _pnfs_header
_pnfs_header:
    .long   0x504E4653                  /* +0:  'PNFS' magic */
    .long   _pf_bm_entry   - _pnfs_header /* +4:  rel offset to _pf_bm_entry (always 32) */
#ifndef M68K_QEMU_TEST
pf_state_ptr:
    .long   0                           /* +8:  patched by INIT to panofast_resident_t * */
#else
    .long   0                           /* keep 32-byte header alignment under test */
#endif
    .long   _pf_rd_entry   - _pnfs_header /* +12: rel offset to _pf_rd_entry */
    .long   _pf_wr_entry   - _pnfs_header /* +16: rel offset to _pf_wr_entry */
    .long   _pf_wne_entry  - _pnfs_header /* +20: rel offset to _pf_wne_entry */
    .long   _pf_irq1_entry - _pnfs_header /* +24: rel offset to _pf_irq1_entry */
    .long   0                           /* +28: reserved */

.macro PF_LOAD_STATE reg
#ifdef M68K_QEMU_TEST
    movea.l pf_state_ptr, \reg
#else
    movea.l pf_state_ptr(%pc), \reg
#endif
.endm

/* =========================================================================
 * _BlockMove ($A02E / $A22E) Fast 68020 Implementation
 * Placed immediately at _pnfs_header + 32 so double-install check works.
 * Input:  A0 = src, A1 = dst, D0.l = byteCount (signed)
 * Output: D0.l = 0 (noErr), Z = 1. Preserves D1-D7, A0-A6.
 * ========================================================================= */
    .global _pf_bm_entry
_pf_bm_entry:
#if defined(PANOFAST_PROFILE) && !defined(M68K_QEMU_TEST)
    tst.l   %d0
    ble.s   .Lbm_ret0
    movem.l %d1-%d2/%a0-%a2, -(%sp)
    PF_LOAD_STATE %a2
    tst.b   PNFS_OFF_PROF_EN(%a2)
    beq.s   .Lbm_noprof
    move.l  %d0, -(%sp)
    bsr.w   pf_read_us
    move.l  %d0, -(%sp)
    move.l  4(%sp), %d0
    addq.l  #1, PNFS_OFF_BM_CALLS(%a2)
    add.l   %d0, PNFS_OFF_BM_BYTES(%a2)
    tst.b   PNFS_OFF_ENABLED(%a2)
    bne.s   .Lbm_prof_fast
    movea.l PNFS_OFF_ORIG_BM(%a2), %a2
    jsr     (%a2)
    bra.s   .Lbm_prof_end
.Lbm_prof_fast:
    bsr.s   pf_blockmove_core
.Lbm_prof_end:
    bsr.w   pf_read_us
    sub.l   (%sp)+, %d0
    addq.l  #4, %sp
    PF_LOAD_STATE %a2
    add.l   %d0, PNFS_OFF_BM_US(%a2)
    movem.l (%sp)+, %d1-%d2/%a0-%a2
.Lbm_ret0:
    moveq   #0, %d0
    rts
.Lbm_noprof:
    bsr.s   pf_blockmove_core
    movem.l (%sp)+, %d1-%d2/%a0-%a2
    moveq   #0, %d0
    rts
#else
#ifndef M68K_QEMU_TEST
    tst.l   %d0
    ble.s   .Lbm_ret0
    movem.l %d1-%d2/%a0-%a2, -(%sp)
    PF_LOAD_STATE %a2
    addq.l  #1, PNFS_OFF_BM_CALLS(%a2)
    tst.b   PNFS_OFF_ENABLED(%a2)
    bne.s   .Lbm_fast
    movea.l PNFS_OFF_ORIG_BM(%a2), %a2
    jsr     (%a2)
    movem.l (%sp)+, %d1-%d2/%a0-%a2
    moveq   #0, %d0
    rts
.Lbm_fast:
    bsr.s   pf_blockmove_core
    movem.l (%sp)+, %d1-%d2/%a0-%a2
.Lbm_ret0:
    moveq   #0, %d0
    rts
#else
    tst.l   %d0
    ble.s   .Lbm_ret0
    movem.l %d1-%d2/%a0-%a1, -(%sp)
    bsr.s   pf_blockmove_core
    movem.l (%sp)+, %d1-%d2/%a0-%a1
.Lbm_ret0:
    moveq   #0, %d0
    rts
#endif
#endif

/* Core 68020 overlap-safe copy: A0=src, A1=dst, D0.l=len (>0).
 * Clobbers D0, D1, D2, A0, A1; preserves D3-D7, A2-A6.
 */
pf_blockmove_core:
#ifndef M68K_QEMU_TEST
    tst.b   0x0CB2.w
    bne.s   .Lbm_ptr_ok
    move.l  %a0, %d1
    andi.l  #0x00FFFFFF, %d1
    movea.l %d1, %a0
    move.l  %a1, %d1
    andi.l  #0x00FFFFFF, %d1
    movea.l %d1, %a1
.Lbm_ptr_ok:
#endif
    move.l  %a1, %d2
    sub.l   %a0, %d2
    beq.w   .Lbm_core_done
    cmp.l   %d0, %d2
    blo.w   .Lbm_backward

    /* Avoid TG68K unaligned movem/word/long bug when src and dst have opposite parity */
    move.l  %a0, %d1
    move.l  %a1, %d2
    eor.l   %d2, %d1
    btst    #0, %d1
    bne.w   .Lbm_fwd_odd

    /* Same parity: copy 1 byte if odd so BOTH src and dst are even */
    btst    #0, %d2
    beq.s   .Lbm_fwd_even
    move.b  (%a0)+, (%a1)+
    subq.l  #1, %d0
    beq.s   .Lbm_core_done
    move.l  %a1, %d2
.Lbm_fwd_even:
    cmpi.l  #36, %d0
    blo.s   .Lbm_fwd_tail
    btst    #1, %d2
    beq.s   .Lbm_fwd_al4
    move.w  (%a0)+, (%a1)+
    subq.l  #2, %d0
.Lbm_fwd_al4:
    move.l  %d0, %d1
    lsr.l   #5, %d1
    beq.s   .Lbm_fwd_tail
    andi.l  #31, %d0
    movem.l %d3-%d7/%a2-%a4, -(%sp)
.Lbm_fwd32:
    movem.l (%a0)+, %d3-%d7/%a2-%a4
    movem.l %d3-%d7/%a2-%a4, (%a1)
    lea     32(%a1), %a1
    subq.l  #1, %d1
    bne.s   .Lbm_fwd32
    movem.l (%sp)+, %d3-%d7/%a2-%a4
.Lbm_fwd_tail:
    move.l  %d0, %d1
    lsr.l   #2, %d1
    beq.s   .Lbm_fwd_b
    subq.l  #1, %d1
.Lbm_fwd_lw:
    move.l  (%a0)+, (%a1)+
    dbf     %d1, .Lbm_fwd_lw
.Lbm_fwd_b:
    btst    #1, %d0
    beq.s   .Lbm_fwd_b1
    move.w  (%a0)+, (%a1)+
.Lbm_fwd_b1:
    btst    #0, %d0
    beq.s   .Lbm_core_done
    move.b  (%a0)+, (%a1)+
.Lbm_core_done:
    rts

.Lbm_fwd_odd:
    move.l  %d0, %d1
    lsr.l   #2, %d1
    beq.s   .Lbm_fwd_odd_rem
    andi.l  #3, %d0
.Lbm_fwd_odd4:
    move.b  (%a0)+, (%a1)+
    move.b  (%a0)+, (%a1)+
    move.b  (%a0)+, (%a1)+
    move.b  (%a0)+, (%a1)+
    subq.l  #1, %d1
    bne.s   .Lbm_fwd_odd4
.Lbm_fwd_odd_rem:
    tst.l   %d0
    beq.s   .Lbm_core_done
.Lbm_fwd_odd_b:
    move.b  (%a0)+, (%a1)+
    subq.l  #1, %d0
    bne.s   .Lbm_fwd_odd_b
    rts

.Lbm_backward:
    adda.l  %d0, %a0
    adda.l  %d0, %a1
    cmpi.l  #4, %d2
    blo.s   .Lbm_bwd_byte
    move.l  %a0, %d1
    move.l  %a1, %d2
    or.l    %d2, %d1
    btst    #0, %d1
    bne.s   .Lbm_bwd_byte
    move.l  %d0, %d1
    lsr.l   #2, %d1
    beq.s   .Lbm_bwd_rem
    andi.l  #3, %d0
.Lbm_bwd_lw:
    move.l  -(%a0), -(%a1)
    subq.l  #1, %d1
    bne.s   .Lbm_bwd_lw
.Lbm_bwd_rem:
    tst.l   %d0
    beq.s   .Lbm_core_done
.Lbm_bwd_byte:
    move.b  -(%a0), -(%a1)
    subq.l  #1, %d0
    bne.s   .Lbm_bwd_byte
    rts

#ifndef M68K_QEMU_TEST
/* Read PanoMac SYS_TIME_US ($50FF_001C / $00FF_001C) into D0 (clobbers only D0) */
pf_read_us:
    tst.b   0x0CB2.w
    bne.s   1f
    move.l  0x00FF001C, %d0
    rts
1:
    move.l  0x50FF001C, %d0
    rts

#ifndef PANOFAST_PROFILE
/* Helper for lean production _Read/_Write: stamp last_io_us on >=4KB file I/O
 * and perform one-time lazy re-hook of _WaitNextEvent ($A860) once Process Manager
 * replaces the INIT-time trap entry. Preserves D0, D1, A0; clobbers A1 only.
 */
pf_stamp_bulk_io:
    movem.l %d0-%d2/%a0/%a2, -(%sp)
    PF_LOAD_STATE %a2
    movea.l %a0, %a1
    tst.b   0x0CB2.w
    bne.s   1f
    move.l  %a1, %d0
    andi.l  #0x00FFFFFF, %d0
    movea.l %d0, %a1
1:
    tst.w   24(%a1)                     /* ioRefNum > 0 (file, not driver)? */
    ble.s   .Lstamp_done
    cmpi.l  #4096, 36(%a1)              /* ioReqCount >= 4096? */
    blo.s   .Lstamp_done
    bsr.s   pf_read_us
    move.l  %d0, PNFS_OFF_LAST_IO_US(%a2)
    /* One-time lazy re-hook of _WaitNextEvent ($A860) after Process Manager starts */
    tst.b   PNFS_OFF_WNE_HOOKED(%a2)
    bne.s   .Lstamp_done
    move.l  #0x0000A860, %d0
    .short  0xA746                      /* _GetToolTrapAddress -> A0 */
    cmpa.l  PNFS_OFF_WNE_ENTRY(%a2), %a0
    beq.s   .Lstamp_done
    cmpa.l  PNFS_OFF_ORIG_WNE(%a2), %a0
    beq.s   .Lstamp_done
    move.l  %a0, PNFS_OFF_ORIG_WNE(%a2)
    move.l  #0x0000A860, %d0
    movea.l PNFS_OFF_WNE_ENTRY(%a2), %a0
    .short  0xA647                      /* _SetToolTrapAddress */
    move.b  #1, PNFS_OFF_WNE_HOOKED(%a2)
.Lstamp_done:
    movem.l (%sp)+, %d0-%d2/%a0/%a2
    rts
#endif
#endif

/* =========================================================================
 * _Read ($A002) and _Write ($A003) wrappers
 * ========================================================================= */
    .global _pf_rd_entry
_pf_rd_entry:
#if defined(PANOFAST_PROFILE) && !defined(M68K_QEMU_TEST)
    movem.l %d1-%d2/%a0-%a2, -(%sp)
    PF_LOAD_STATE %a2
    tst.b   PNFS_OFF_PROF_EN(%a2)
    beq.w   .Lrd_pass
    bsr.s   pf_read_us
    move.l  %d0, -(%sp)
    addq.b  #1, PNFS_OFF_IN_IO(%a2)
    movea.l PNFS_OFF_ORIG_RD(%a2), %a1
    movea.l 12(%sp), %a0
    move.l  4(%sp), %d1
    jsr     (%a1)
    move.l  %d0, %d2
    PF_LOAD_STATE %a2
    subq.b  #1, PNFS_OFF_IN_IO(%a2)
    bsr.s   pf_read_us
    move.l  (%sp)+, %d1
    move.l  %d0, -(%sp)
    move.l  %d1, -(%sp)
    sub.l   %d1, %d0
    move.l  %d0, -(%sp)
    movea.l 20(%sp), %a0
    tst.b   0x0CB2.w
    bne.s   1f
    move.l  %a0, %d0
    andi.l  #0x00FFFFFF, %d0
    movea.l %d0, %a0
1:
    moveq   #0, %d0
    tst.w   24(%a0)
    bge.s   2f
    ori.l   #4, %d0
2:
    move.l  12(%sp), %d1
    btst    #10, %d1
    bne.s   3f
    move.l  36(%a0), %d1
    bra.s   4f
3:
    ori.l   #2, %d0
    move.l  32(%a0), %d1
4:
    move.l  %d1, -(%sp)
    move.l  %d0, -(%sp)
    PF_LOAD_STATE %a2
    move.l  %a2, -(%sp)
    bsr.w   pf_prof_record_rw
    lea     24(%sp), %sp
    move.l  %d2, %d0
    movem.l (%sp)+, %d1-%d2/%a0-%a2
    tst.w   %d0
    rts
.Lrd_pass:
    movea.l PNFS_OFF_ORIG_RD(%a2), %a1
    movem.l (%sp)+, %d1-%d2/%a0-%a2
    jmp     (%a1)
#elif !defined(M68K_QEMU_TEST)
    bsr.s   pf_stamp_bulk_io
    PF_LOAD_STATE %a1
    movea.l PNFS_OFF_ORIG_RD(%a1), %a1
    jmp     (%a1)
#else
    PF_LOAD_STATE %a1
    movea.l PNFS_OFF_ORIG_RD(%a1), %a1
    jmp     (%a1)
#endif

    .global _pf_wr_entry
_pf_wr_entry:
#if defined(PANOFAST_PROFILE) && !defined(M68K_QEMU_TEST)
    movem.l %d1-%d2/%a0-%a2, -(%sp)
    PF_LOAD_STATE %a2
    tst.b   PNFS_OFF_PROF_EN(%a2)
    beq.w   .Lwr_pass
    bsr.w   pf_read_us
    move.l  %d0, -(%sp)
    addq.b  #1, PNFS_OFF_IN_IO(%a2)
    movea.l PNFS_OFF_ORIG_WR(%a2), %a1
    movea.l 12(%sp), %a0
    move.l  4(%sp), %d1
    jsr     (%a1)
    move.l  %d0, %d2
    PF_LOAD_STATE %a2
    subq.b  #1, PNFS_OFF_IN_IO(%a2)
    bsr.w   pf_read_us
    move.l  (%sp)+, %d1
    move.l  %d0, -(%sp)
    move.l  %d1, -(%sp)
    sub.l   %d1, %d0
    move.l  %d0, -(%sp)
    movea.l 20(%sp), %a0
    tst.b   0x0CB2.w
    bne.s   1f
    move.l  %a0, %d0
    andi.l  #0x00FFFFFF, %d0
    movea.l %d0, %a0
1:
    moveq   #1, %d0
    tst.w   24(%a0)
    bge.s   2f
    ori.l   #4, %d0
2:
    move.l  12(%sp), %d1
    btst    #10, %d1
    bne.s   3f
    move.l  36(%a0), %d1
    bra.s   4f
3:
    ori.l   #2, %d0
    move.l  32(%a0), %d1
4:
    move.l  %d1, -(%sp)
    move.l  %d0, -(%sp)
    PF_LOAD_STATE %a2
    move.l  %a2, -(%sp)
    bsr.w   pf_prof_record_rw
    lea     24(%sp), %sp
    move.l  %d2, %d0
    movem.l (%sp)+, %d1-%d2/%a0-%a2
    tst.w   %d0
    rts
.Lwr_pass:
    movea.l PNFS_OFF_ORIG_WR(%a2), %a1
    movem.l (%sp)+, %d1-%d2/%a0-%a2
    jmp     (%a1)
#elif !defined(M68K_QEMU_TEST)
    bsr.s   pf_stamp_bulk_io
    PF_LOAD_STATE %a1
    movea.l PNFS_OFF_ORIG_WR(%a1), %a1
    jmp     (%a1)
#else
    PF_LOAD_STATE %a1
    movea.l PNFS_OFF_ORIG_WR(%a1), %a1
    jmp     (%a1)
#endif

/* =========================================================================
 * _WaitNextEvent ($A860) Wrapper with Safe Copy-Loop Coalescing
 * Fast-returns nullEvent when:
 *   - wne_opt == 1
 *   - sleep == 0
 *   - bulk file I/O (>= 4 KB) occurred within last 100 ms
 *   - < 100 ms since last real WaitNextEvent (10 Hz UI responsiveness)
 *   - OS EventQueue empty, mouse button UP, no keys held
 * ========================================================================= */
    .global _pf_wne_entry
_pf_wne_entry:
#if defined(PANOFAST_PROFILE) && !defined(M68K_QEMU_TEST)
    movem.l %d0-%d2/%a0-%a2, -(%sp)     /* 24 B: +24=ret,+28=rgn,+32=sleep,+36=evt,+40=mask,+42=res */
    PF_LOAD_STATE %a2
    bsr.w   pf_read_us
    move.l  %d0, %d1

    cmpi.l  #1, PNFS_OFF_LAST_KIND(%a2)
    bne.s   .Lwne_nogap
    move.l  %d1, %d0
    sub.l   PNFS_OFF_LAST_END_US(%a2), %d0
    cmpi.l  #500000, %d0
    bhi.s   .Lwne_nogap
    add.l   %d0, PNFS_OFF_GAP_RW_WNE(%a2)
.Lwne_nogap:
    tst.b   PNFS_OFF_WNE_OPT(%a2)
    beq.w   .Lwne_real
    move.l  32(%sp), %d0
    move.l  %d0, PNFS_OFF_WNE_SAMPLE(%a2)
    moveq   #0, %d2
    tst.l   %d0
    beq.s   .Lc1
    ori.l   #1, %d2
.Lc1:
    move.l  %d1, %d0
    sub.l   PNFS_OFF_LAST_IO_US(%a2), %d0
    cmpi.l  #100000, %d0
    bls.s   .Lc2
    ori.l   #2, %d2
.Lc2:
    move.l  %d1, %d0
    sub.l   PNFS_OFF_LAST_WNE_US(%a2), %d0
    cmpi.l  #100000, %d0
    blo.s   .Lc3
    ori.l   #4, %d2
.Lc3:
    tst.l   0x014C.w
    beq.s   .Lc4
    ori.l   #8, %d2
.Lc4:
    btst    #7, 0x0172.w
    bne.s   .Lc5
    ori.l   #16, %d2
.Lc5:
    move.l  0x0174.w, %d0
    or.l    0x0178.w, %d0
    or.l    0x017C.w, %d0
    or.l    0x0180.w, %d0
    beq.s   .Lc8
    ori.l   #32, %d2
.Lc8:
    or.l    %d2, PNFS_OFF_WNE_REJ(%a2)
    tst.l   %d2
    bne.w   .Lwne_real

    movea.l 36(%sp), %a0
    tst.b   0x0CB2.w
    bne.s   1f
    move.l  %a0, %d0
    andi.l  #0x00FFFFFF, %d0
    movea.l %d0, %a0
1:
    move.l  %a0, %d0
    beq.s   .Lwne_real
    clr.w   (%a0)
    clr.l   2(%a0)
    move.l  0x016A.w, 6(%a0)
    move.l  0x0830.w, 10(%a0)
    move.w  #0x0080, 14(%a0)
    addq.l  #1, PNFS_OFF_WNE_FAST(%a2)
    move.l  %d1, PNFS_OFF_LAST_END_US(%a2)
    move.l  #2, PNFS_OFF_LAST_KIND(%a2)
    clr.w   42(%sp)
    movem.l (%sp)+, %d0-%d2/%a0-%a2
    movea.l (%sp)+, %a0
    lea     14(%sp), %sp
    jmp     (%a0)

.Lwne_real:
    addq.l  #1, PNFS_OFF_WNE_CALLS(%a2)
    addq.b  #1, PNFS_OFF_IN_IO(%a2)
    move.l  %d1, -(%sp)
    clr.w   -(%sp)
    move.w  46(%sp), -(%sp)
    move.l  44(%sp), -(%sp)
    move.l  44(%sp), -(%sp)
    move.l  44(%sp), -(%sp)
    movea.l PNFS_OFF_ORIG_WNE(%a2), %a1
    jsr     (%a1)
    move.w  (%sp)+, %d2
    bsr.w   pf_read_us
    move.l  %d0, %d1
    sub.l   (%sp)+, %d0
    PF_LOAD_STATE %a2
    subq.b  #1, PNFS_OFF_IN_IO(%a2)
    add.l   %d0, PNFS_OFF_WNE_US(%a2)
    move.l  %d1, PNFS_OFF_LAST_WNE_US(%a2)
    move.l  %d1, PNFS_OFF_LAST_END_US(%a2)
    move.l  #2, PNFS_OFF_LAST_KIND(%a2)
    move.w  %d2, 42(%sp)
    movem.l (%sp)+, %d0-%d2/%a0-%a2
    movea.l (%sp)+, %a0
    lea     14(%sp), %sp
    jmp     (%a0)
#elif !defined(M68K_QEMU_TEST)
    /* Lean production _WaitNextEvent ($A860) coalescer (tail-jumps on real WNE!)
     * Entry stack: 0=ret, 4=rgn, 8=sleep, 12=evt, 16=mask, 18=BOOLEAN res.
     * Uses only A0, A1, D0, D1 (all scratch in Mac OS Pascal Toolbox ABI).
     */
    PF_LOAD_STATE %a1
    tst.b   PNFS_OFF_WNE_OPT(%a1)
    beq.w   .Lwne_tail_pass
    tst.l   8(%sp)                      /* sleep == 0? */
    bne.w   .Lwne_tail_stamp
    bsr.w   pf_read_us                  /* D0 = now_us */
    move.l  %d0, %d1                    /* D1 = now_us */
    sub.l   PNFS_OFF_LAST_IO_US(%a1), %d0
    cmpi.l  #100000, %d0                /* bulk >=4KB file I/O within last 100 ms? */
    bhi.s   .Lwne_tail_set
    move.l  %d1, %d0
    sub.l   PNFS_OFF_LAST_WNE_US(%a1), %d0
    cmpi.l  #100000, %d0                /* < 100 ms since last real WNE (10 Hz)? */
    bhs.s   .Lwne_tail_set
    tst.l   0x014C.w                    /* EventQueue.qHead == 0? */
    bne.s   .Lwne_tail_set
    btst    #7, 0x0172.w                /* MBState bit 7 == 1 (button UP)? */
    beq.s   .Lwne_tail_set
    move.l  0x0174.w, %d0               /* KeyMap[0..3] == 0? */
    or.l    0x0178.w, %d0
    or.l    0x017C.w, %d0
    or.l    0x0180.w, %d0
    bne.s   .Lwne_tail_set
    movea.l 12(%sp), %a0                /* theEvent */
    tst.b   0x0CB2.w
    bne.s   1f
    move.l  %a0, %d0
    andi.l  #0x00FFFFFF, %d0
    movea.l %d0, %a0
1:
    move.l  %a0, %d0
    beq.s   .Lwne_tail_set
    clr.w   (%a0)                       /* what = nullEvent */
    clr.l   2(%a0)                      /* message = 0 */
    move.l  0x016A.w, 6(%a0)            /* when = Ticks */
    move.l  0x0830.w, 10(%a0)           /* where = Mouse */
    move.w  #0x0080, 14(%a0)            /* modifiers = btnState */
    addq.l  #1, PNFS_OFF_WNE_FAST(%a1)
    clr.w   18(%sp)                     /* return FALSE */
    movea.l (%sp)+, %a0                 /* pop return address */
    lea     14(%sp), %sp                /* pop 14 B Pascal arguments */
    jmp     (%a0)
.Lwne_tail_stamp:
    bsr.w   pf_read_us
    move.l  %d0, %d1
.Lwne_tail_set:
    move.l  %d1, PNFS_OFF_LAST_WNE_US(%a1)
.Lwne_tail_pass:
    movea.l PNFS_OFF_ORIG_WNE(%a1), %a0
    jmp     (%a0)
#else
    PF_LOAD_STATE %a0
    movea.l PNFS_OFF_ORIG_WNE(%a0), %a0
    jmp     (%a0)
#endif

    .global _pf_irq1_entry
_pf_irq1_entry:
#if defined(PANOFAST_PROFILE) && !defined(M68K_QEMU_TEST)
    subq.l  #4, %sp
    movem.l %d0-%d1/%a0-%a1, -(%sp)
    PF_LOAD_STATE %a0
    move.l  PNFS_OFF_ORIG_IRQ1(%a0), 16(%sp)
    tst.b   PNFS_OFF_IN_IO(%a0)
    bne.s   1f
    bsr.w   pf_read_us
    sub.l   PNFS_OFF_LAST_IO_US(%a0), %d0
    cmpi.l  #60000, %d0
    bhi.s   1f
    move.l  PNFS_OFF_PC_CNT(%a0), %d0
    move.l  %d0, %d1
    addq.l  #1, %d0
    move.l  %d0, PNFS_OFF_PC_CNT(%a0)
    andi.l  #15, %d1
    lsl.l   #2, %d1
    lea     PNFS_OFF_PC_BUF(%a0), %a1
    move.l  22(%sp), 0(%a1, %d1.l)
1:
    movem.l (%sp)+, %d0-%d1/%a0-%a1
    rts
#else
    subq.l  #4, %sp
    move.l  %a0, -(%sp)
    PF_LOAD_STATE %a0
    move.l  PNFS_OFF_ORIG_IRQ1(%a0), 4(%sp)
    movea.l (%sp)+, %a0
    rts
#endif
