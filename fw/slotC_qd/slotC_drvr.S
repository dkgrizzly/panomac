/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $C Macintosh Device Manager Header & QuickDraw Trap Trampolines */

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
    .byte   7
    .ascii  ".PanoQD"
    .balign 2

drvr_open:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    pea     qd_trap_line(%pc)
    pea     qd_trap_line_to(%pc)
    pea     qd_trap_frame_rect(%pc)
    pea     qd_trap_obscure_cursor(%pc)
    pea     qd_trap_shield_cursor(%pc)
    pea     qd_trap_show_cursor(%pc)
    pea     qd_trap_hide_cursor(%pc)
    pea     qd_trap_set_cursor(%pc)
    pea     qd_trap_init_cursor(%pc)
    pea     qd_trap_copy_bits(%pc)
    pea     qd_trap_scroll_rect(%pc)
    pea     qd_trap_fill_rect(%pc)
    pea     qd_trap_invert_rect(%pc)
    pea     qd_trap_paint_rect(%pc)
    pea     qd_trap_erase_rect(%pc)
    pea     qd_jcrsrtask_tramp(%pc)
    pea     vbl_trampoline(%pc)
    move.l  %a1, -(%sp)             /* dce_ptr */
    move.l  %a0, -(%sp)             /* pb_ptr */
    bsr.w   qd_driver_open
    lea     76(%sp), %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts

vbl_trampoline:
    movem.l %d0-%d7/%a0-%a6, -(%sp)
    move.w  #60, 10(%a0)            /* vblCount = 60 (1 Hz PTCH check) */
    move.l  14(%a0), -(%sp)         /* qd_state_t *st */
    bsr.w   qd_vbl_poll
    addq.l  #4, %sp
    movem.l (%sp)+, %d0-%d7/%a0-%a6
    rts

qd_jcrsrtask_tramp:
    move.l  %a0, -(%sp)
    movea.l 4(%sp), %a0             /* st */
    tst.b   14(%a0)                 /* st->hwcur_active */
    beq.s   1f
    movea.l (%sp)+, %a0
    movem.l %d0-%d7/%a0-%a6, -(%sp)
    move.l  60(%sp), -(%sp)         /* st */
    bsr.w   qd_jcrsrtask_poll
    addq.l  #4, %sp
    movem.l (%sp)+, %d0-%d7/%a0-%a6
    addq.l  #4, %sp                 /* pop st */
    rts
1:
    move.l  24(%a0), 4(%sp)         /* orig_jcrsrtask */
    movea.l (%sp)+, %a0
    rts

/* Drawing trap entry via per-trap System Heap stub:
 *   0(%sp) = st (4 B)
 *   4(%sp) = ret_pc (4 B)
 *   8(%sp) = Pascal arguments (arg_bytes B)
 */
.macro QD_TRAMP name, idx, arg_bytes, c_fn
\name:
    move.l  %a0, -(%sp)
    movea.l 4(%sp), %a0             /* st */
    tst.b   8(%a0)                  /* st->enabled */
    beq.s   1f
    tst.b   9(%a0)                  /* st->in_blit */
    bne.s   1f
    tst.b   0x08CD                  /* CrsrBusy */
    bne.s   1f
    movea.l (%sp)+, %a0
    movem.l %d0-%d2/%a0-%a1, -(%sp) /* 20 B saved caller-clobbered C ABI regs */
    pea     28(%sp)                 /* args_ptr */
    move.l  24(%sp), -(%sp)         /* st (shifted +4 after pea) */
    bsr.w   \c_fn
    addq.l  #8, %sp
    tst.l   %d0
    beq.s   2f
    /* Handled in hardware: copy ret_pc over top of Pascal arg block and return cleanly */
    move.l  24(%sp), (24 + \arg_bytes)(%sp)
    movem.l (%sp)+, %d0-%d2/%a0-%a1
    lea     (4 + \arg_bytes)(%sp), %sp
    rts
2:
    /* Fallback: overwrite st slot at 20(sp) with st->orig_trap[idx], restore regs, jump via rts */
    movea.l 20(%sp), %a0
    move.l  (28 + \idx * 4)(%a0), 20(%sp)
    movem.l (%sp)+, %d0-%d2/%a0-%a1
    rts
1:
    move.l  (28 + \idx * 4)(%a0), 4(%sp)
    movea.l (%sp)+, %a0
    rts
.endm

/* Cursor trap entry: active only when st->hwcur_active != 0 */
.macro QD_CUR_TRAMP name, idx, arg_bytes, c_fn
\name:
    move.l  %a0, -(%sp)
    movea.l 4(%sp), %a0             /* st */
    tst.b   14(%a0)                 /* st->hwcur_active */
    beq.s   1f
    movea.l (%sp)+, %a0
    movem.l %d0-%d2/%a0-%a1, -(%sp)
    pea     28(%sp)
    move.l  24(%sp), -(%sp)
    bsr.w   \c_fn
    addq.l  #8, %sp
    tst.l   %d0
    beq.s   2f
    move.l  24(%sp), (24 + \arg_bytes)(%sp)
    movem.l (%sp)+, %d0-%d2/%a0-%a1
    lea     (4 + \arg_bytes)(%sp), %sp
    rts
2:
    movea.l 20(%sp), %a0
    move.l  (28 + \idx * 4)(%a0), 20(%sp)
    movem.l (%sp)+, %d0-%d2/%a0-%a1
    rts
1:
    move.l  (28 + \idx * 4)(%a0), 4(%sp)
    movea.l (%sp)+, %a0
    rts
.endm

    QD_TRAMP     qd_trap_erase_rect,     0,  4, qd_handle_erase_rect
    QD_TRAMP     qd_trap_paint_rect,     1,  4, qd_handle_paint_rect
    QD_TRAMP     qd_trap_invert_rect,    2,  4, qd_handle_invert_rect
    QD_TRAMP     qd_trap_fill_rect,      3,  8, qd_handle_fill_rect
    QD_TRAMP     qd_trap_scroll_rect,    4, 12, qd_handle_scroll_rect
    QD_TRAMP     qd_trap_copy_bits,      5, 22, qd_handle_copy_bits
    QD_CUR_TRAMP qd_trap_init_cursor,    6,  0, qd_cur_init
    QD_CUR_TRAMP qd_trap_set_cursor,     7,  4, qd_cur_set
    QD_CUR_TRAMP qd_trap_hide_cursor,    8,  0, qd_cur_hide
    QD_CUR_TRAMP qd_trap_show_cursor,    9,  0, qd_cur_show
    QD_CUR_TRAMP qd_trap_shield_cursor, 10,  8, qd_cur_shield
    QD_CUR_TRAMP qd_trap_obscure_cursor,11,  0, qd_cur_obscure
    QD_TRAMP     qd_trap_frame_rect,    12,  4, qd_handle_frame_rect
    QD_TRAMP     qd_trap_line_to,       13,  4, qd_handle_line_to
    QD_TRAMP     qd_trap_line,          14,  4, qd_handle_line

drvr_prime:
    moveq   #-17, %d0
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
    bsr.w   qd_driver_ctl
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
    bsr.w   qd_driver_status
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
    bsr.w   qd_driver_close
    addq.l  #8, %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts
