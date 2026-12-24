/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $D Macintosh Device Manager Header & F-Line Trampolines (.PanoFPU) */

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
    .byte   8
    .ascii  ".PanoFPU"
    .balign 2

drvr_open:
    movem.l %d1-%d7/%a0-%a6, -(%sp)
    pea     vbl_trampoline(%pc)
    pea     fpu_fline_trampoline(%pc)
    move.l  %a1, -(%sp)             /* dce_ptr */
    move.l  %a0, -(%sp)             /* pb_ptr */
    bsr.w   fpu_driver_open
    lea     16(%sp), %sp
    ext.l   %d0
    movem.l (%sp)+, %d1-%d7/%a0-%a6
    rts

vbl_trampoline:
    movem.l %d0-%d7/%a0-%a6, -(%sp)
    move.w  #1, 10(%a0)             /* vblCount = 1 (60 Hz Vector 11 check) */
    move.l  14(%a0), -(%sp)         /* fpu_drvr_state_t *st */
    bsr.w   fpu_vbl_poll
    addq.l  #4, %sp
    movem.l (%sp)+, %d0-%d7/%a0-%a6
    rts

fpu_fline_trampoline:
    /* Quick 5-register fast path for FBcc / FNOP / FMOVE.X / FABS.X / FNEG.X / FTST.X / FCMP.X
     * Entry stack: 0(sp)=ctx, 4(sp)=sr, 6(sp)=pc, 10(sp)=fmt_vec
     * After movem: 20(sp)=ctx, 24(sp)=sr, 26(sp)=pc, 30(sp)=fmt_vec */
    movem.l %d0-%d2/%a0-%a1, -(%sp)
    movea.l 20(%sp), %a0            /* a0 = ctx */
    movea.l 26(%sp), %a1            /* a1 = pc */
    move.w  (%a1), %d0              /* d0.w = op1 */

    move.w  %d0, %d1
    andi.w  #0xFF80, %d1
    cmpi.w  #0xF280, %d1
    beq.s   fpu_fast_fbcc

    move.w  %d0, %d1
    andi.w  #0xFFC0, %d1
    cmpi.w  #0xF200, %d1
    bne.w   fpu_slow_path

    move.w  2(%a1), %d0             /* d0.w = cmd */
    move.w  %d0, %d1
    andi.w  #0xE000, %d1
    bne.w   fpu_slow_path           /* grp != 0 */

    move.w  %d0, %d1
    andi.w  #0x007F, %d1            /* d1.w = op */
    beq.w   fpu_fast_fmove
    cmpi.w  #0x18, %d1
    beq.w   fpu_fast_fabs
    cmpi.w  #0x1A, %d1
    beq.w   fpu_fast_fneg
    cmpi.w  #0x3A, %d1
    beq.w   fpu_fast_ftst
    cmpi.w  #0x38, %d1
    beq.w   fpu_fast_fcmp
    cmpi.w  #0x22, %d1              /* FADD.X */
    beq.w   fpu_fast_alu
    cmpi.w  #0x28, %d1              /* FSUB.X */
    beq.w   fpu_fast_alu
    cmpi.w  #0x23, %d1              /* FMUL.X */
    beq.w   fpu_fast_alu
    cmpi.w  #0x20, %d1              /* FDIV.X */
    beq.w   fpu_fast_alu
    cmpi.w  #0x04, %d1              /* FSQRT.X */
    beq.w   fpu_fast_alu
    bra.w   fpu_slow_path

fpu_fast_fbcc:
    btst    #4, %d0                 /* IEEE-aware predicate? */
    beq.s   1f
    btst    #0, 1236(%a0)           /* FPSR NAN set -> let C raise BSUN */
    bne.w   fpu_slow_path
1:
    moveq   #0, %d1
    move.b  1236(%a0), %d1
    andi.w  #0x000D, %d1            /* idx = (N<<3)|(Z<<2)|NAN */
    move.w  %d0, %d2
    andi.w  #0x000F, %d2
    add.w   %d2, %d2
    move.w  fbcc_lut(%pc,%d2.w), %d2
    move.b  #1, 1256(%a0)           /* ctx->idle = 1 */
    btst    %d1, %d2
    bne.s   2f
    btst    #6, %d0
    bne.s   3f
    addq.l  #4, 26(%sp)             /* FBcc.W not taken (also FNOP) */
    bra.s   fpu_fast_ret
3:
    addq.l  #6, 26(%sp)             /* FBcc.L not taken */
    bra.s   fpu_fast_ret
2:
    btst    #6, %d0
    bne.s   4f
    move.w  2(%a1), %d1
    ext.l   %d1
    lea     2(%a1,%d1.l), %a1
    move.l  %a1, 26(%sp)            /* FBcc.W taken */
    bra.s   fpu_fast_ret
4:
    move.l  2(%a1), %d1
    lea     2(%a1,%d1.l), %a1
    move.l  %a1, 26(%sp)            /* FBcc.L taken */
fpu_fast_ret:
    movem.l (%sp)+, %d0-%d2/%a0-%a1
    addq.l  #4, %sp
    rte

fbcc_lut:
    .short  0x0000, 0xF0F0, 0x0005, 0xF0F5
    .short  0x0500, 0xF5F0, 0x0505, 0x5555
    .short  0xAAAA, 0xFAFA, 0xAAAF, 0xFAFF
    .short  0xAFAA, 0xFFFA, 0x0F0F, 0xFFFF

fpu_fast_fmove:
    move.b  1235(%a0), %d1
    andi.b  #0xC0, %d1              /* require extended FPCR prec == 0 */
    bne.w   fpu_slow_path
    moveq   #0, %d1                 /* d1 = mode 0: FMOVE */
    bra.s   fpu_fast_copy_common

fpu_fast_fabs:
    move.b  1235(%a0), %d1
    andi.b  #0xC0, %d1              /* require extended FPCR prec == 0 */
    bne.w   fpu_slow_path
    moveq   #1, %d1                 /* d1 = mode 1: FABS */
    bra.s   fpu_fast_copy_common

fpu_fast_fneg:
    moveq   #2, %d1                 /* d1 = mode 2: FNEG */

fpu_fast_copy_common:
    /* d0.w = cmd, d1.w = mode (0=FMOVE, 1=FABS, 2=FNEG), a0 = ctx */
    move.w  %d1, -(%sp)             /* save mode temporarily on stack */
    move.w  %d0, %d1
    lsr.w   #6, %d1
    andi.w  #0x70, %d1              /* d1 = src_reg * 16 */
    move.w  %d0, %d2
    lsr.w   #3, %d2
    andi.w  #0x70, %d2              /* d2 = dst_reg * 16 */
    lea     1104(%a0), %a1
    adda.w  %d1, %a1                /* a1 = &ctx->fp[src] */
    move.w  (%sp)+, %d0             /* d0.w = mode (0,1,2) */
    cmpi.w  #2, %d0
    beq.s   2f                      /* FNEG never calls ext_round */
    cmpi.b  #1, 13(%a1)             /* NORM? */
    bne.s   2f
    tst.b   (%a1)                   /* MSB of normalized mantissa must be 1 */
    bpl.w   fpu_slow_path
    cmpi.l  #-16382, 8(%a1)
    blt.w   fpu_slow_path
    cmpi.l  #16383, 8(%a1)
    bgt.w   fpu_slow_path
2:
    lea     1104(%a0), %a0
    adda.w  %d2, %a0                /* a0 = &ctx->fp[dst] */
    move.l  (%a1), (%a0)
    move.l  4(%a1), 4(%a0)
    move.l  8(%a1), 8(%a0)
    move.l  12(%a1), 12(%a0)
    tst.w   %d0
    beq.s   3f                      /* FMOVE */
    cmpi.b  #3, 13(%a0)             /* NAN keeps its sign */
    beq.s   3f
    cmpi.w  #1, %d0
    beq.s   4f
    eori.b  #1, 12(%a0)             /* FNEG */
    bra.s   3f
4:
    clr.b   12(%a0)                 /* FABS */
3:
    move.b  12(%a0), %d1            /* sign */
    moveq   #0, %d2
    move.b  13(%a0), %d2            /* cls */
    movea.l 20(%sp), %a0            /* reload ctx */
    bra.s   fpu_commit_fpcc

fpu_fast_ftst:
    move.w  %d0, %d1
    lsr.w   #6, %d1
    andi.w  #0x70, %d1
    lea     1104(%a0), %a1
    adda.w  %d1, %a1                /* a1 = &ctx->fp[src] */
    move.b  12(%a1), %d1            /* sign */
    moveq   #0, %d2
    move.b  13(%a1), %d2            /* cls */

fpu_commit_fpcc:
    /* d1.b = sign, d2.w = cls (0..3), a0 = ctx */
    move.b  cls_cc_lut(%pc,%d2.w), %d0
    tst.b   %d1
    beq.s   fpu_commit_cc_raw
    ori.b   #0x08, %d0
fpu_commit_cc_raw:
    move.l  26(%sp), 1240(%a0)      /* ctx->fpiar = pc */
    addq.l  #4, 26(%sp)             /* frame.pc = pc + 4 */
    move.b  #1, 1256(%a0)           /* ctx->idle = 1 */
    clr.b   1238(%a0)               /* clear FPSR_EXC_MASK */
    move.b  1236(%a0), %d1
    andi.b  #0xF0, %d1
    or.b    %d0, %d1
    move.b  %d1, 1236(%a0)
    bra.w   fpu_fast_ret

cls_cc_lut:
    .byte   0x04, 0x00, 0x02, 0x01  /* ZERO, NORM, INF, NAN */
    .balign 2

fpu_fast_fcmp:
    move.b  1235(%a0), %d1
    andi.b  #0x30, %d1              /* require RN rounding mode for zero sign consistency */
    bne.w   fpu_slow_path
    move.w  %d0, %d1
    lsr.w   #6, %d1
    andi.w  #0x70, %d1              /* d1 = src * 16 */
    move.w  %d0, %d2
    lsr.w   #3, %d2
    andi.w  #0x70, %d2              /* d2 = dst * 16 */
    lea     1104(%a0), %a1
    adda.w  %d1, %a1                /* a1 = &ctx->fp[src] */
    lea     1104(%a0), %a0
    adda.w  %d2, %a0                /* a0 = &ctx->fp[dst] */
    cmpi.b  #1, 13(%a0)             /* dst NORM? */
    bne.w   fpu_slow_path
    cmpi.b  #1, 13(%a1)             /* src NORM? */
    bne.w   fpu_slow_path
    cmpi.l  #-16318, 8(%a0)
    blt.w   fpu_slow_path
    cmpi.l  #-16318, 8(%a1)
    blt.w   fpu_slow_path

    move.b  12(%a0), %d1            /* d1.b = dst.sign */
    cmp.b   12(%a1), %d1
    beq.s   1f
    tst.b   %d1
    bne.s   fcmp_set_n
    bra.s   fcmp_set_pos
1:
    move.l  8(%a0), %d0
    cmp.l   8(%a1), %d0
    bgt.s   fcmp_mag_gt
    blt.s   fcmp_mag_lt
    move.l  (%a0), %d0
    cmp.l   (%a1), %d0
    bhi.s   fcmp_mag_gt
    blo.s   fcmp_mag_lt
    move.l  4(%a0), %d0
    cmp.l   4(%a1), %d0
    bhi.s   fcmp_mag_gt
    blo.s   fcmp_mag_lt
    moveq   #0x04, %d0              /* Z */
    bra.s   fcmp_commit
fcmp_mag_gt:
    tst.b   %d1
    beq.s   fcmp_set_pos
fcmp_set_n:
    moveq   #0x08, %d0              /* N */
    bra.s   fcmp_commit
fcmp_mag_lt:
    tst.b   %d1
    beq.s   fcmp_set_n
fcmp_set_pos:
    moveq   #0x00, %d0
fcmp_commit:
    movea.l 20(%sp), %a0            /* reload ctx */
    bra.w   fpu_commit_cc_raw

fpu_fast_alu:
    move.l  26(%sp), 1240(%a0)      /* ctx->fpiar = pc */
    addq.l  #4, 26(%sp)             /* frame.pc = pc + 4 */
    move.b  #1, 1256(%a0)           /* ctx->idle = 1 */
    move.l  %a2, -(%sp)             /* save caller a2 on supervisor stack */
    movea.l %sp, %a2                /* save SSP in callee-saved a2 */
    ori.w   #0x0700, %sr            /* mask IRQs while using emu_stack */
    lea     1104(%a0), %sp          /* switch to private ctx->emu_stack */
    andi.l  #0xFFFF, %d0
    move.l  %d0, -(%sp)             /* arg2: (uint32_t)cmd */
    move.l  %a0, -(%sp)             /* arg1: ctx */
    bsr.w   fpu_fast_reg_alu
    movea.l %a2, %sp
    movea.l (%sp)+, %a2
    bra.w   fpu_fast_ret

fpu_slow_path:
    movem.l (%sp)+, %d0-%d2/%a0-%a1
    move.l  %a6, -(%sp)             /* save orig a6; 4(sp)=ctx */
    movea.l 4(%sp), %a6             /* a6 = &st->ctx */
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
    bsr.w   fpu_emulate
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

drvr_prime:
    moveq   #-17, %d0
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
    bsr.w   fpu_driver_ctl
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
    bsr.w   fpu_driver_status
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
    bsr.w   fpu_driver_close
    addq.l  #8, %sp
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
