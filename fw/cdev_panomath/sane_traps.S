/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Position-independent 68K Trap Stubs for _FP68K ($A9EB) and _Elems68K ($A9EC) */

    .section .text.pmth_hdr, "ax", @progbits
    .global _pmth_header
_pmth_header:
    .long   0x504D5448                  /* -16 from _pm_fp68k_entry: 'PMTH' magic */
    .long   _pm_elems68k_entry - _pmth_header /* -12: rel offset to _pm_elems68k_entry */
pm_state_ptr:
    .long   0                           /* -8:  patched by INIT to panomath_resident_t * */
    .long   _pm_fp68k_entry - _pmth_header    /* -4:  rel offset to _pm_fp68k_entry (16) */

    .global _pm_fp68k_entry
_pm_fp68k_entry:
    subq.l  #4, %sp
    move.l  %a0, -(%sp)
    movea.l pm_state_ptr(%pc), %a0
    tst.b   36(%a0)                     /* PMTH_OFF_ENABLED */
    bne.s   1f
    move.l  8(%a0), 4(%sp)              /* PMTH_OFF_ORIG_FP */
    movea.l (%sp)+, %a0
    rts
1:
    cmpi.w  #0x0003, 12(%sp)            /* FOGETENV? */
    beq.s   pm_fast_getenv
    cmpi.w  #0x0001, 12(%sp)            /* FOSETENV? */
    beq.s   pm_fast_setenv
    cmpi.w  #0x000D, 12(%sp)            /* FONEG? */
    beq.s   pm_fast_neg
    cmpi.w  #0x000F, 12(%sp)            /* FOABS? */
    beq.s   pm_fast_abs
    movea.l (%sp)+, %a0
    subq.l  #4, %sp                     /* total 8 B pm_trap_result above movem */
    movem.l %d0-%d1/%a0-%a1, -(%sp)     /* pushes 16 B -> sp = pm_trap_frame_t */
    move.l  %sp, -(%sp)
    move.l  pm_state_ptr(%pc), -(%sp)
    bsr.w   pm_handle_fp68k
    addq.l  #8, %sp
    tst.b   22(%sp)                     /* do_fallback */
    beq.w   pm_common_return
    movea.l pm_state_ptr(%pc), %a0
    move.l  8(%a0), 20(%sp)             /* PMTH_OFF_ORIG_FP */
    movem.l (%sp)+, %d0-%d1/%a0-%a1
    addq.l  #4, %sp
    rts

pm_fast_getenv:
    move.l  %a1, 4(%sp)
    tst.b   0x0CB2.w
    bne.s   1f
    clr.b   14(%sp)
1:
    movea.l 14(%sp), %a1
    move.w  42(%a0), (%a1)
    bra.s   pm_fast_done6

pm_fast_setenv:
    move.l  %a1, 4(%sp)
    tst.b   0x0CB2.w
    bne.s   1f
    clr.b   14(%sp)
1:
    movea.l 14(%sp), %a1
    move.w  (%a1), 42(%a0)
    move.w  (%a1), 0x0A4A.w
    bra.s   pm_fast_done6

pm_fast_neg:
    move.l  %a1, 4(%sp)
    tst.b   0x0CB2.w
    bne.s   1f
    clr.b   14(%sp)
1:
    movea.l 14(%sp), %a1
    eori.b  #0x80, (%a1)
    bra.s   pm_fast_done6

pm_fast_abs:
    move.l  %a1, 4(%sp)
    tst.b   0x0CB2.w
    bne.s   1f
    clr.b   14(%sp)
1:
    movea.l 14(%sp), %a1
    andi.b  #0x7F, (%a1)
pm_fast_done6:
    addq.l  #1, 16(%a0)                 /* fp68k_cnt */
    move.l  8(%sp), 14(%sp)             /* relocate ret_pc over popped 6B frame */
    movea.l (%sp)+, %a0
    movea.l (%sp)+, %a1
    addq.l  #6, %sp
    rts

    .global _pm_elems68k_entry
_pm_elems68k_entry:
    subq.l  #4, %sp
    move.l  %a0, -(%sp)
    movea.l pm_state_ptr(%pc), %a0
    tst.b   36(%a0)                     /* PMTH_OFF_ENABLED */
    bne.s   2f
    move.l  12(%a0), 4(%sp)             /* PMTH_OFF_ORIG_ELEM */
    movea.l (%sp)+, %a0
    rts
2:
    movea.l (%sp)+, %a0
    subq.l  #4, %sp
    movem.l %d0-%d1/%a0-%a1, -(%sp)
    move.l  %sp, -(%sp)
    move.l  pm_state_ptr(%pc), -(%sp)
    bsr.w   pm_handle_elems68k
    addq.l  #8, %sp
    tst.b   22(%sp)                     /* do_fallback */
    beq.w   pm_common_return
    movea.l pm_state_ptr(%pc), %a0
    move.l  12(%a0), 20(%sp)            /* PMTH_OFF_ORIG_ELEM */
    movem.l (%sp)+, %d0-%d1/%a0-%a1
    addq.l  #4, %sp
    rts

pm_common_return:
    btst    #1, 23(%sp)                 /* PM_FLAG_WRITE_D0W */
    beq.s   1f
    move.w  20(%sp), 2(%sp)             /* update caller d0.w (low word of d[0]) */
1:
    moveq   #0, %d0
    move.w  16(%sp), %d0                /* pop_bytes (2, 6, 10, 14) */
    move.l  24(%sp), %d1                /* caller ret_pc */
    move.l  %d1, 24(%sp, %d0.w)         /* relocate ret_pc to top of popped frame */
    move.w  %d0, %d1
    lsr.w   #2, %d1                     /* idx 0..3 for 2, 6, 10, 14 */
    btst    #0, 23(%sp)                 /* PM_FLAG_SET_CCR */
    beq.s   2f
    move.w  18(%sp), 22(%sp, %d0.w)     /* new_ccr word directly below ret_pc */
    addq.w  #4, %d1                     /* idx 4..7 for RTR exits */
2:
    add.w   %d1, %d1
    move.w  pm_exit_lut(%pc, %d1.w), %d1
    lea     pm_exit_lut(%pc, %d1.w), %a0
    move.l  %a0, 16(%sp)                /* target for post-movem rts */
    movem.l (%sp)+, %d0-%d1/%a0-%a1
    rts

pm_exit_lut:
    .short  pm_ret_2      - pm_exit_lut
    .short  pm_ret_6      - pm_exit_lut
    .short  pm_ret_10     - pm_exit_lut
    .short  pm_ret_14     - pm_exit_lut
    .short  pm_rtr_2      - pm_exit_lut
    .short  pm_rtr_6      - pm_exit_lut
    .short  pm_rtr_10     - pm_exit_lut
    .short  pm_rtr_14     - pm_exit_lut

pm_ret_2:
    addq.l  #6, %sp
    rts
pm_ret_6:
    lea     10(%sp), %sp
    rts
pm_ret_10:
    lea     14(%sp), %sp
    rts
pm_ret_14:
    lea     18(%sp), %sp
    rts

pm_rtr_2:
    addq.l  #4, %sp
    rtr
pm_rtr_6:
    addq.l  #8, %sp
    rtr
pm_rtr_10:
    lea     12(%sp), %sp
    rtr
pm_rtr_14:
    lea     16(%sp), %sp
    rtr

    .global pm_sync_env_from_rom
pm_sync_env_from_rom:
    link.w  %fp, #-2
    pea     -2(%fp)
    move.w  #0x0003, -(%sp)             /* FOGETENV */
    movea.l 8(%fp), %a0                 /* st */
    movea.l 8(%a0), %a0                 /* st->orig_fp68k */
    jsr     (%a0)
    move.w  -2(%fp), %d0
    andi.l  #0xFFFF, %d0
    movea.l 8(%fp), %a0
    move.w  %d0, 42(%a0)                /* st->sane_env */
    unlk    %fp
    rts

    .global pm_sync_env_to_rom
pm_sync_env_to_rom:
    link.w  %fp, #-2
    movea.l 8(%fp), %a0                 /* st */
    move.w  42(%a0), -2(%fp)            /* st->sane_env */
    pea     -2(%fp)
    move.w  #0x0001, -(%sp)             /* FOSETENV */
    movea.l 8(%a0), %a0                 /* st->orig_fp68k */
    jsr     (%a0)
    unlk    %fp
    rts