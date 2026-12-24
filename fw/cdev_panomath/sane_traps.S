/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Position-independent 68K Trap Stubs & Fast-Paths for _FP68K ($A9EB) and _Elems68K ($A9EC) */

    .equ PMTH_OFF_ORIG_FP,   8
    .equ PMTH_OFF_ORIG_ELEM, 12
    .equ PMTH_OFF_FP68K_CNT, 16
    .equ PMTH_OFF_HW_BASE32, 28
    .equ PMTH_OFF_HW_BASE24, 32
    .equ PMTH_OFF_ENABLED,   36
    .equ PMTH_OFF_HW_BUSY,   37
    .equ PMTH_OFF_SANE_ENV,  42
    .equ PMTH_OFF_HW_EN,     45
    .equ PMTH_OFF_MUL_CNT,   56
    .equ PMTH_OFF_DIV_CNT,   60
    .equ PMTH_OFF_SQRT_CNT,  64

#ifdef M68K_QEMU_TEST
    .data
    .align 4
    .global pm_state_ptr
pm_state_ptr:
    .long   0
#endif

    .section .text.pmth_hdr, "ax", @progbits
    .global _pmth_header
_pmth_header:
    .long   0x504D5448                  /* -16 from _pm_fp68k_entry: 'PMTH' magic */
    .long   _pm_elems68k_entry - _pmth_header /* -12: rel offset to _pm_elems68k_entry */
#ifndef M68K_QEMU_TEST
pm_state_ptr:
    .long   0                           /* -8:  patched by INIT to panomath_resident_t * */
#else
    .long   0                           /* keep 16-byte header alignment under test */
#endif
    .long   _pm_fp68k_entry - _pmth_header    /* -4:  rel offset to _pm_fp68k_entry (16) */

.macro PM_LOAD_STATE reg
#ifdef M68K_QEMU_TEST
    movea.l pm_state_ptr, \reg
#else
    movea.l pm_state_ptr(%pc), \reg
#endif
.endm

.macro PM_CLEAN_PTR reg, tmp
#ifndef M68K_QEMU_TEST
    tst.b   0x0CB2.w
    bne.s   _pm_cln_\@
    move.l  \reg, \tmp
    andi.l  #0x00FFFFFF, \tmp
    movea.l \tmp, \reg
_pm_cln_\@:
#endif
.endm

.macro PM_LOAD_HW_BASE reg
#ifndef M68K_QEMU_TEST
    movea.l PMTH_OFF_HW_BASE32(%a0), \reg
    tst.b   0x0CB2.w
    bne.s   _pm_hwb_\@
    movea.l PMTH_OFF_HW_BASE24(%a0), \reg
_pm_hwb_\@:
#endif
.endm

.macro PM_TRY_HW_LOCK fail_lbl
#ifdef M68K_QEMU_TEST
    tst.b   PMTH_OFF_HW_BUSY(%a0)
    bne.w   \fail_lbl
#endif
    tas     PMTH_OFF_HW_BUSY(%a0)
    bmi.w   \fail_lbl
.endm

.macro PM_HW_MUL64
#ifdef M68K_QEMU_TEST
    subq.l  #4, %sp
    movem.l %d0-%d3/%a0-%a1, -(%sp)
    pea     (%sp)
    jsr     pm_qemu_hw_mul64
    addq.l  #4, %sp
    movem.l (%sp)+, %d0-%d3/%a0-%a1
    addq.l  #4, %sp
#else
    movem.l %d0-%d3, 0x10(%a3)
    move.l  #1, 0x08(%a3)
    movem.l 0x20(%a3), %d0-%d2
    move.l  %d2, %d3
    andi.l  #0x3FFFFFFF, %d3
    bne.s   _pm_mul_skip_r0_\@
    move.l  0x2C(%a3), %d3
    bra.s   _pm_mul_done_\@
_pm_mul_skip_r0_\@:
    moveq   #0, %d3
_pm_mul_done_\@:
#endif
.endm

.macro PM_HW_DIV64
#ifdef M68K_QEMU_TEST
    subq.l  #4, %sp
    movem.l %d0-%d3/%d6/%a0-%a1, -(%sp)
    pea     (%sp)
    jsr     pm_qemu_hw_div64
    addq.l  #4, %sp
    movem.l (%sp)+, %d0-%d3/%d6/%a0-%a1
    addq.l  #4, %sp
#else
    movem.l %d0-%d3, 0x10(%a3)
    move.l  #2, 0x08(%a3)
_pm_div_wait_\@:
    move.l  0x04(%a3), %d6
    btst    #0, %d6
    bne.s   _pm_div_wait_\@
    movem.l 0x20(%a3), %d0-%d1
#endif
.endm

.macro PM_HW_SQRT64
#ifdef M68K_QEMU_TEST
    subq.l  #4, %sp
    movem.l %d0-%d1/%d6/%a0-%a1, -(%sp)
    pea     (%sp)
    jsr     pm_qemu_hw_sqrt64
    addq.l  #4, %sp
    movem.l (%sp)+, %d0-%d1/%d6/%a0-%a1
    addq.l  #4, %sp
#else
    movem.l %d0-%d1, 0x10(%a3)
    move.l  #3, 0x08(%a3)
_pm_sqrt_wait_\@:
    move.l  0x04(%a3), %d6
    btst    #0, %d6
    bne.s   _pm_sqrt_wait_\@
    movem.l 0x20(%a3), %d0-%d1
#endif
.endm

    .global _pm_fp68k_entry
_pm_fp68k_entry:
    subq.l  #4, %sp
    move.l  %a0, -(%sp)
    PM_LOAD_STATE %a0
    tst.b   PMTH_OFF_ENABLED(%a0)
    bne.s   1f
    move.l  PMTH_OFF_ORIG_FP(%a0), 4(%sp)
    movea.l (%sp)+, %a0
    rts
1:
    btst    #0, 13(%sp)                 /* bit 0 of opword (big-endian at 12..13) */
    beq.w   pm_fp_even_op
    cmpi.w  #0x0003, 12(%sp)            /* FOGETENV? */
    beq.s   pm_fast_getenv
    cmpi.w  #0x0001, 12(%sp)            /* FOSETENV? */
    beq.s   pm_fast_setenv
    cmpi.w  #0x000D, 12(%sp)            /* FONEG? */
    beq.s   pm_fast_neg
    cmpi.w  #0x000F, 12(%sp)            /* FOABS? */
    beq.s   pm_fast_abs

pm_slow_fp68k:
    movea.l (%sp)+, %a0
    subq.l  #4, %sp                     /* total 8 B pm_trap_result above movem */
    movem.l %d0-%d1/%a0-%a1, -(%sp)     /* pushes 16 B -> sp = pm_trap_frame_t */
    move.l  %sp, -(%sp)
    PM_LOAD_STATE %a0
    move.l  %a0, -(%sp)
    bsr.w   pm_handle_fp68k
    addq.l  #8, %sp
    tst.b   22(%sp)                     /* do_fallback */
    beq.w   pm_common_return
    PM_LOAD_STATE %a0
    move.l  PMTH_OFF_ORIG_FP(%a0), 20(%sp)
    movem.l (%sp)+, %d0-%d1/%a0-%a1
    addq.l  #4, %sp
    rts

pm_fast_getenv:
    move.l  %a1, 4(%sp)
#ifndef M68K_QEMU_TEST
    tst.b   0x0CB2.w
    bne.s   1f
    clr.b   14(%sp)
1:
#endif
    movea.l 14(%sp), %a1
    move.w  PMTH_OFF_SANE_ENV(%a0), (%a1)
    bra.s   pm_fast_done6

pm_fast_setenv:
    move.l  %a1, 4(%sp)
#ifndef M68K_QEMU_TEST
    tst.b   0x0CB2.w
    bne.s   1f
    clr.b   14(%sp)
1:
#endif
    movea.l 14(%sp), %a1
    move.w  (%a1), PMTH_OFF_SANE_ENV(%a0)
#ifndef M68K_QEMU_TEST
    move.w  (%a1), 0x0A4A.w
#endif
    bra.s   pm_fast_done6

pm_fast_neg:
    move.l  %a1, 4(%sp)
#ifndef M68K_QEMU_TEST
    tst.b   0x0CB2.w
    bne.s   1f
    clr.b   14(%sp)
1:
#endif
    movea.l 14(%sp), %a1
    eori.b  #0x80, (%a1)
    bra.s   pm_fast_done6

pm_fast_abs:
    move.l  %a1, 4(%sp)
#ifndef M68K_QEMU_TEST
    tst.b   0x0CB2.w
    bne.s   1f
    clr.b   14(%sp)
1:
#endif
    movea.l 14(%sp), %a1
    andi.b  #0x7F, (%a1)
pm_fast_done6:
    addq.l  #1, PMTH_OFF_FP68K_CNT(%a0)
    move.l  8(%sp), 14(%sp)             /* relocate ret_pc over popped 6B frame */
    movea.l (%sp)+, %a0
    movea.l (%sp)+, %a1
    addq.l  #6, %sp
    rts

/* -------------------------------------------------------------------------- */
/* Fast-path dispatcher for even _FP68K opcodes                               */
/* Entry SP: (sp)=saved_a0, 4(sp)=scratch, 8(sp)=ret_pc, 12(sp)=opword        */
/* -------------------------------------------------------------------------- */
pm_fp_even_op:
    cmpi.w  #0x0012, 12(%sp)            /* FOSQRT? (1 arg, 6B frame) */
    beq.s   pm_fast_sqrt
    bra.w   pm_fp_2arg

/* === 1-arg FOSQRT ($0012) ================================================= */
pm_fast_sqrt:
    tst.b   PMTH_OFF_HW_EN(%a0)
    beq.w   pm_slow_fp68k
    movem.l %d0-%d6/%a1/%a3, -(%sp)     /* 36 B: 36=a0, 40=scratch, 44=ret, 48=op, 50=dst */
    move.w  PMTH_OFF_SANE_ENV(%a0), %d0
    andi.w  #0x607F, %d0
    bne.w   pm_fast1_fallback
    movea.l 50(%sp), %a1
    PM_CLEAN_PTR %a1, %d0
    move.w  (%a1), %d4
    move.l  2(%a1), %d0
    move.l  6(%a1), %d1
    move.w  %d4, %d2
    andi.w  #0x7FFF, %d2
    cmpi.w  #0x7FFF, %d2
    beq.w   pm_fast1_fallback           /* Inf/NaN */
    tst.w   %d2
    bne.s   1f
    move.l  %d0, %d3
    or.l    %d1, %d3
    bne.w   pm_fast1_fallback           /* subnormal */
    bra.w   pm_fast1_done               /* +/-0.0 exact no-op */
1:
    tst.w   %d4
    bmi.w   pm_fast1_fallback           /* negative finite sqrt -> NaN + INVAL */
    tst.l   %d0
    bpl.w   pm_fast1_fallback           /* unnormal */

    subi.w  #0x3FFF, %d2
    ext.l   %d2                         /* unbiased signed exp */
    btst    #0, %d2
    bne.s   2f
    lsr.l   #1, %d0
    roxr.l  #1, %d1
    bra.s   3f
2:
    subq.l  #1, %d2
3:
    asr.l   #1, %d2
    addi.w  #0x3FFF, %d2                /* biased result exponent */

    PM_LOAD_HW_BASE %a3
    PM_TRY_HW_LOCK pm_fast1_fallback
    PM_HW_SQRT64
    clr.b   PMTH_OFF_HW_BUSY(%a0)
    addq.l  #1, PMTH_OFF_SQRT_CNT(%a0)

    move.w  %d6, %d3
    andi.w  #0x0006, %d3                /* GUARD (bit 1) | STICKY (bit 2) */
    beq.s   4f
    bset    #4, PMTH_OFF_SANE_ENV(%a0)  /* FP_EXC_INEX */
    btst    #1, %d3                     /* GUARD? */
    beq.s   4f
    btst    #2, %d3                     /* STICKY? */
    bne.s   5f
    btst    #0, %d1                     /* odd LSB? */
    beq.s   4f
5:
    addq.l  #1, %d1
    bcc.s   4f
    addq.l  #1, %d0
    bcc.s   4f
    move.l  #0x80000000, %d0
    addq.w  #1, %d2
4:
    move.w  %d2, (%a1)
    move.l  %d0, 2(%a1)
    move.l  %d1, 6(%a1)

pm_fast1_done:
    addq.l  #1, PMTH_OFF_FP68K_CNT(%a0)
    move.l  44(%sp), 50(%sp)
    movem.l (%sp)+, %d0-%d6/%a1/%a3
    movea.l (%sp)+, %a0
    lea     10(%sp), %sp
    rts

pm_fast1_fallback:
    movem.l (%sp)+, %d0-%d6/%a1/%a3
    bra.w   pm_slow_fp68k

/* === 2-arg even ops ($00, $02, $04, $06, $08, $0A, $0E, $10) ============== */
pm_fp_2arg:
    movem.l %d0-%d7/%a1-%a3, -(%sp)     /* 44 B: 44=a0, 48=scr, 52=ret, 56=op, 58=dst, 62=src */
    move.w  56(%sp), %d6                /* opword */
    move.w  %d6, %d0
    andi.w  #0xC7E1, %d0
    bne.w   pm_fast2_fallback
    move.w  %d6, %d7
    lsr.w   #8, %d7
    lsr.w   #3, %d7                     /* fmt 0..7 */
    andi.w  #0x001E, %d6                /* code */

    /* Reject unsupported opcodes early before touching src/dst */
    cmpi.w  #0x0010, %d6
    bhi.w   pm_fast2_fallback
    cmpi.w  #0x000C, %d6                /* FOREM? */
    beq.w   pm_fast2_fallback

    movea.l 58(%sp), %a1                /* dst_ptr */
    PM_CLEAN_PTR %a1, %d0
    movea.l 62(%sp), %a2                /* src_ptr */
    PM_CLEAN_PTR %a2, %d0

    cmpi.w  #0x0010, %d6                /* FOX2Z? */
    beq.w   pm_fast_x2z
    cmpi.w  #0x000E, %d6                /* FOZ2X? */
    beq.w   pm_fast_z2x
    cmpi.w  #0x0008, %d6                /* FOCMP? */
    beq.w   pm_fast_cmp
    cmpi.w  #0x000A, %d6                /* FOCPX? */
    beq.w   pm_fast_cmp

    /* FOADD ($00), FOSUB ($02), FOMUL ($04), FODIV ($06) all require default RN/Ext/no-halts */
    move.w  PMTH_OFF_SANE_ENV(%a0), %d0
    andi.w  #0x607F, %d0
    bne.w   pm_fast2_fallback

    cmpi.w  #0x0004, %d6                /* FOMUL or FODIV? */
    blo.w   pm_fast_addsub
    tst.b   PMTH_OFF_HW_EN(%a0)
    beq.w   pm_fast2_fallback
    cmpi.w  #0x0004, %d6
    beq.w   pm_fast_mul
    bra.w   pm_fast_div

pm_fast2_fallback:
    movem.l (%sp)+, %d0-%d7/%a1-%a3
    bra.w   pm_slow_fp68k

pm_fast2_done:
    addq.l  #1, PMTH_OFF_FP68K_CNT(%a0)
    move.l  52(%sp), 62(%sp)
    movem.l (%sp)+, %d0-%d7/%a1-%a3
    movea.l (%sp)+, %a0
    lea     14(%sp), %sp
    rts

/* Input: %d0.w = CCR word */
pm_fast2_done_ccr:
    addq.l  #1, PMTH_OFF_FP68K_CNT(%a0)
    move.l  52(%sp), 62(%sp)
    move.w  %d0, 60(%sp)
    movem.l (%sp)+, %d0-%d7/%a1-%a3
    movea.l (%sp)+, %a0
    lea     12(%sp), %sp
    rtr

/* -------------------------------------------------------------------------- */
/* Helpers: Load src (%a2, fmt=%d7 -> %d5.w=w0, %d2.l=hi, %d3.l=lo)           */
/* Preserves %a0, %a1, %d6. Clobbers %d0, %d7. Fallbacks on non-normal/denorm.*/
/* -------------------------------------------------------------------------- */
pm_load_src:
    tst.w   %d7
    beq.s   pm_src_ext
    cmpi.w  #1, %d7
    beq.s   pm_src_dbl
    cmpi.w  #2, %d7
    beq.w   pm_src_sgl
    cmpi.w  #4, %d7
    beq.w   pm_src_int
    cmpi.w  #5, %d7
    beq.w   pm_src_lng

pm_load_fail:
    addq.l  #4, %sp                     /* discard bsr return addr */
    bra.w   pm_fast2_fallback

pm_src_ext:
    move.w  (%a2), %d5
    move.l  2(%a2), %d2
    move.l  6(%a2), %d3
    move.w  %d5, %d0
    andi.w  #0x7FFF, %d0
    cmpi.w  #0x7FFF, %d0
    beq.s   pm_load_fail
    tst.w   %d0
    bne.s   1f
    move.l  %d2, %d7
    or.l    %d3, %d7
    bne.s   pm_load_fail                /* subnormal */
    rts
1:
    tst.l   %d2
    bpl.s   pm_load_fail                /* unnormal */
    rts

pm_src_dbl:
    move.l  (%a2), %d2
    move.l  4(%a2), %d3
    move.l  %d2, %d5
    swap    %d5                         /* sign in bit 15, dexp in bits 14..4 */
    move.w  %d5, %d0
    lsr.w   #4, %d0
    andi.w  #0x07FF, %d0
    andi.w  #0x8000, %d5
    cmpi.w  #0x07FF, %d0
    beq.s   pm_load_fail
    tst.w   %d0
    bne.s   1f
    move.l  %d2, %d7
    andi.l  #0x000FFFFF, %d7
    or.l    %d3, %d7
    bne.s   pm_load_fail                /* double subnormal */
    moveq   #0, %d2
    moveq   #0, %d3
    rts
1:
    addi.w  #0x3C00, %d0
    or.w    %d0, %d5
    bfextu  %d3{#0:#11}, %d0
    moveq   #11, %d7
    lsl.l   %d7, %d2
    lsl.l   %d7, %d3
    or.l    %d0, %d2
    bset    #31, %d2
    rts

pm_src_sgl:
    move.l  (%a2), %d2
    move.l  %d2, %d5
    swap    %d5                         /* sign in bit 15, sexp in bits 14..7 */
    move.w  %d5, %d0
    lsr.w   #7, %d0
    andi.w  #0x00FF, %d0
    andi.w  #0x8000, %d5
    cmpi.w  #0x00FF, %d0
    beq.w   pm_load_fail
    tst.w   %d0
    bne.s   1f
    andi.l  #0x7FFFFFFF, %d2
    bne.w   pm_load_fail                /* single subnormal */
    moveq   #0, %d3
    rts
1:
    addi.w  #0x3F80, %d0
    or.w    %d0, %d5
    lsl.l   #8, %d2
    bset    #31, %d2
    moveq   #0, %d3
    rts

pm_src_int:
    move.w  (%a2), %d2
    ext.l   %d2
    bra.s   pm_src_i32_common

pm_src_lng:
    move.l  (%a2), %d2
pm_src_i32_common:
    moveq   #0, %d3
    moveq   #0, %d5
    tst.l   %d2
    beq.s   2f
    bpl.s   1f
    move.w  #0x8000, %d5
    neg.l   %d2
1:
    bfffo   %d2{#0:#32}, %d0
    lsl.l   %d0, %d2
    move.w  #0x401E, %d7
    sub.w   %d0, %d7
    or.w    %d7, %d5
2:
    rts

/* Load dst (%a1 -> %d4.w=w0, %d0.l=hi, %d1.l=lo). Preserves %d5,%d2,%d3,%d6. */
pm_load_dst:
    move.w  (%a1), %d4
    move.l  2(%a1), %d0
    move.l  6(%a1), %d1
    move.w  %d4, %d7
    andi.w  #0x7FFF, %d7
    cmpi.w  #0x7FFF, %d7
    beq.w   pm_load_fail
    tst.w   %d7
    bne.s   1f
    move.l  %d0, %d7
    or.l    %d1, %d7
    bne.w   pm_load_fail                /* subnormal */
    rts
1:
    tst.l   %d0
    bpl.w   pm_load_fail                /* unnormal */
    rts

/* === FOZ2X ($0E) ========================================================== */
pm_fast_z2x:
    bsr.w   pm_load_src
    move.w  %d5, (%a1)
    move.l  %d2, 2(%a1)
    move.l  %d3, 6(%a1)
    bra.w   pm_fast2_done

/* === FOX2Z ($10) ========================================================== */
pm_fast_x2z:
    cmpi.w  #2, %d7
    bhi.w   pm_fast2_fallback
    move.w  PMTH_OFF_SANE_ENV(%a0), %d0
    andi.w  #0x607F, %d0
    bne.w   pm_fast2_fallback
    move.w  %d7, %d4                    /* save dst_fmt */
    bsr.w   pm_src_ext                  /* src is always FFEXT */
    tst.w   %d4
    bne.s   1f
    move.w  %d5, (%a1)
    move.l  %d2, 2(%a1)
    move.l  %d3, 6(%a1)
    bra.w   pm_fast2_done
1:
    cmpi.w  #1, %d4
    bne.w   pm_x2z_sgl

/* FOX2Z -> FFDBL */
    move.w  %d5, %d7
    andi.w  #0x7FFF, %d7
    bne.s   2f
    andi.w  #0x8000, %d5                /* +/-0.0 */
    swap    %d5
    clr.w   %d5
    move.l  %d5, (%a1)
    clr.l   4(%a1)
    bra.w   pm_fast2_done
2:
    subi.w  #0x3C00, %d7
    cmpi.w  #1, %d7
    blt.w   pm_fast2_fallback           /* underflow / subnormal */
    cmpi.w  #0x07FE, %d7
    bgt.w   pm_fast2_fallback           /* overflow */

    move.l  %d3, %d6
    andi.l  #0x000007FF, %d6            /* dropped 11 bits */
    beq.s   4f
    cmpi.l  #0x00000400, %d6
    blo.s   3f
    bhi.s   25f
    btst    #11, %d3
    beq.s   3f
25:
    andi.l  #0xFFFFF800, %d3
    addi.l  #0x00000800, %d3
    bcc.s   3f
    addq.l  #1, %d2
    bcc.s   3f
    move.l  #0x80000000, %d2
    addq.w  #1, %d7
    cmpi.w  #0x07FE, %d7
    bhi.w   pm_fast2_fallback           /* rounding carry overflow BEFORE INEX */
3:
    bset    #4, PMTH_OFF_SANE_ENV(%a0)  /* FP_EXC_INEX */
4:
    moveq   #21, %d0
    move.l  %d2, %d1
    lsl.l   %d0, %d1
    moveq   #11, %d0
    lsr.l   %d0, %d3
    or.l    %d1, %d3
    lsr.l   %d0, %d2
    andi.l  #0x000FFFFF, %d2
    lsl.w   #4, %d7
    andi.w  #0x8000, %d5
    or.w    %d5, %d7
    swap    %d7
    clr.w   %d7
    or.l    %d7, %d2
    move.l  %d2, (%a1)
    move.l  %d3, 4(%a1)
    bra.w   pm_fast2_done

/* FOX2Z -> FFSGL */
pm_x2z_sgl:
    move.w  %d5, %d7
    andi.w  #0x7FFF, %d7
    bne.s   1f
    andi.w  #0x8000, %d5
    swap    %d5
    clr.w   %d5
    move.l  %d5, (%a1)
    bra.w   pm_fast2_done
1:
    subi.w  #0x3F80, %d7
    cmpi.w  #1, %d7
    blt.w   pm_fast2_fallback
    cmpi.w  #0x00FE, %d7
    bgt.w   pm_fast2_fallback

    moveq   #0, %d6
    move.b  %d2, %d6
    move.l  %d6, %d0
    or.l    %d3, %d0
    beq.s   4f
    btst    #7, %d6                     /* GUARD? */
    beq.s   3f
    move.l  %d6, %d0
    andi.b  #0x7F, %d0
    or.l    %d3, %d0                    /* STICKY? */
    bne.s   2f
    btst    #8, %d2                     /* odd LSB? */
    beq.s   3f
2:
    andi.l  #0xFFFFFF00, %d2
    addi.l  #0x00000100, %d2
    bcc.s   3f
    move.l  #0x80000000, %d2
    addq.w  #1, %d7
    cmpi.w  #0x00FE, %d7
    bhi.w   pm_fast2_fallback
3:
    bset    #4, PMTH_OFF_SANE_ENV(%a0)  /* FP_EXC_INEX */
4:
    lsr.l   #8, %d2
    andi.l  #0x007FFFFF, %d2
    lsl.w   #7, %d7
    andi.w  #0x8000, %d5
    or.w    %d5, %d7
    swap    %d7
    clr.w   %d7
    or.l    %d7, %d2
    move.l  %d2, (%a1)
    bra.w   pm_fast2_done

/* === FOCMP ($08) / FOCPX ($0A) ============================================ */
pm_fast_cmp:
    bsr.w   pm_load_src                 /* b -> %d5, %d2, %d3 */
    bsr.w   pm_load_dst                 /* a -> %d4, %d0, %d1 */
    move.w  %d4, %d6
    andi.w  #0x7FFF, %d6                /* exp_a */
    move.w  %d5, %d7
    andi.w  #0x7FFF, %d7                /* exp_b */
    bne.s   1f
    tst.w   %d6
    beq.s   pm_cmp_eq                   /* both zero: +0 == -0 */
    tst.w   %d4                         /* a nonzero, b=0 */
    bmi.s   pm_cmp_lt
    bra.s   pm_cmp_gt
1:
    tst.w   %d6
    bne.s   2f
    tst.w   %d5                         /* a=0, b nonzero */
    bmi.s   pm_cmp_gt
    bra.s   pm_cmp_lt
2:
    move.w  %d4, %d6
    eor.w   %d5, %d6
    bpl.s   3f                          /* same sign */
    tst.w   %d4
    bmi.s   pm_cmp_lt
    bra.s   pm_cmp_gt
3:
    cmp.w   %d5, %d4                    /* same sign: compare exp, hi, lo */
    bhi.s   pm_cmp_a_gt_b
    blo.s   pm_cmp_a_lt_b
    cmp.l   %d2, %d0
    bhi.s   pm_cmp_a_gt_b
    blo.s   pm_cmp_a_lt_b
    cmp.l   %d3, %d1
    bhi.s   pm_cmp_a_gt_b
    blo.s   pm_cmp_a_lt_b
pm_cmp_eq:
    moveq   #0x04, %d0
    bra.w   pm_fast2_done_ccr
pm_cmp_a_gt_b:
    tst.w   %d4
    bmi.s   pm_cmp_lt
pm_cmp_gt:
    moveq   #0x00, %d0
    bra.w   pm_fast2_done_ccr
pm_cmp_a_lt_b:
    tst.w   %d4
    bmi.s   pm_cmp_gt
pm_cmp_lt:
    moveq   #0x19, %d0
    bra.w   pm_fast2_done_ccr

/* === FOMUL ($04) ========================================================== */
pm_fast_mul:
    bsr.w   pm_load_src                 /* b -> %d5, %d2, %d3 */
    bsr.w   pm_load_dst                 /* a -> %d4, %d0, %d1 */
    move.w  %d4, %d6
    eor.w   %d5, %d6
    andi.w  #0x8000, %d6                /* res_sign */
    andi.l  #0x7FFF, %d4                /* exp_a (zero-extended) */
    beq.w   pm_mul_zero
    andi.l  #0x7FFF, %d5                /* exp_b (zero-extended) */
    beq.w   pm_mul_zero
    move.l  %d4, %d7
    add.l   %d5, %d7
    subi.l  #0x3FFE, %d7                /* biased exp assuming bit 127 = 1 */
    cmpi.l  #1, %d7
    blt.w   pm_fast2_fallback
    cmpi.l  #0x7FFF, %d7
    bgt.w   pm_fast2_fallback

    move.w  %d6, %d4                    /* save res_sign in %d4 */
    PM_LOAD_HW_BASE %a3
    PM_TRY_HW_LOCK pm_fast2_fallback
    PM_HW_MUL64                         /* (%d0:%d1) * (%d2:%d3) -> %d0:%d1:%d2:%d3 */
    clr.b   PMTH_OFF_HW_BUSY(%a0)
    addq.l  #1, PMTH_OFF_MUL_CNT(%a0)

    tst.l   %d0
    bmi.s   1f
    add.l   %d3, %d3
    addx.l  %d2, %d2
    addx.l  %d1, %d1
    addx.l  %d0, %d0
    subq.l  #1, %d7
1:
    move.l  %d2, %d5
    or.l    %d3, %d5                    /* inex != 0? */
    beq.s   3f
    tst.l   %d2                         /* GUARD = bit 31 of %d2? */
    bpl.s   2f
    move.l  %d2, %d6
    add.l   %d6, %d6                    /* clear bit 31 -> low 31 bits */
    or.l    %d3, %d6                    /* STICKY? */
    bne.s   15f
    btst    #0, %d1                     /* odd LSB? */
    beq.s   2f
15:
    addq.l  #1, %d1
    bcc.s   2f
    addq.l  #1, %d0
    bcc.s   2f
    move.l  #0x80000000, %d0
    addq.l  #1, %d7
2:
    cmpi.l  #1, %d7
    blt.w   pm_fast2_fallback
    cmpi.l  #0x7FFE, %d7
    bgt.w   pm_fast2_fallback
    bset    #4, PMTH_OFF_SANE_ENV(%a0)  /* FP_EXC_INEX */
    bra.s   4f
3:
    cmpi.l  #1, %d7
    blt.w   pm_fast2_fallback
    cmpi.l  #0x7FFE, %d7
    bgt.w   pm_fast2_fallback
4:
    or.w    %d4, %d7                    /* res_sign | exp */
    move.w  %d7, (%a1)
    move.l  %d0, 2(%a1)
    move.l  %d1, 6(%a1)
    bra.w   pm_fast2_done

pm_mul_zero:
    move.w  %d6, (%a1)
    clr.l   2(%a1)
    clr.l   6(%a1)
    bra.w   pm_fast2_done

/* === FODIV ($06) ========================================================== */
pm_fast_div:
    bsr.w   pm_load_src                 /* b -> %d5, %d2, %d3 */
    bsr.w   pm_load_dst                 /* a -> %d4, %d0, %d1 */
    move.w  %d4, %d6
    eor.w   %d5, %d6
    andi.w  #0x8000, %d6                /* res_sign */
    andi.w  #0x7FFF, %d5                /* exp_b */
    beq.w   pm_fast2_fallback           /* divide by zero -> DZ/INVAL */
    andi.w  #0x7FFF, %d4                /* exp_a */
    beq.s   pm_mul_zero                 /* 0 / finite = res_sign | 0 */
    move.w  %d4, %d7
    ext.l   %d7
    ext.l   %d5
    sub.l   %d5, %d7
    addi.l  #0x3FFF, %d7
    cmpi.l  #1, %d7
    blt.w   pm_fast2_fallback
    cmpi.l  #0x7FFF, %d7
    bgt.w   pm_fast2_fallback

    move.w  %d6, %d4                    /* save res_sign */
    PM_LOAD_HW_BASE %a3
    PM_TRY_HW_LOCK pm_fast2_fallback
    PM_HW_DIV64                         /* (%d0:%d1) / (%d2:%d3) -> %d0:%d1, status=%d6 */
    clr.b   PMTH_OFF_HW_BUSY(%a0)
    addq.l  #1, PMTH_OFF_DIV_CNT(%a0)

    btst    #3, %d6                     /* FP_STAT_DIV_SHIFT? */
    beq.s   1f
    subq.l  #1, %d7
1:
    andi.w  #0x0006, %d6                /* GUARD (bit 1) | STICKY (bit 2) */
    beq.s   3f
    btst    #1, %d6
    beq.s   2f
    btst    #2, %d6
    bne.s   15f
    btst    #0, %d1
    beq.s   2f
15:
    addq.l  #1, %d1
    bcc.s   2f
    addq.l  #1, %d0
    bcc.s   2f
    move.l  #0x80000000, %d0
    addq.l  #1, %d7
2:
    cmpi.l  #1, %d7
    blt.w   pm_fast2_fallback
    cmpi.l  #0x7FFE, %d7
    bgt.w   pm_fast2_fallback
    bset    #4, PMTH_OFF_SANE_ENV(%a0)
    bra.s   4f
3:
    cmpi.l  #1, %d7
    blt.w   pm_fast2_fallback
    cmpi.l  #0x7FFE, %d7
    bgt.w   pm_fast2_fallback
4:
    or.w    %d4, %d7
    move.w  %d7, (%a1)
    move.l  %d0, 2(%a1)
    move.l  %d1, 6(%a1)
    bra.w   pm_fast2_done

/* === FOADD ($00) / FOSUB ($02) ============================================ */
pm_fast_addsub:
    bsr.w   pm_load_src                 /* b -> %d5, %d2, %d3 */
    bsr.w   pm_load_dst                 /* a -> %d4, %d0, %d1 */
    btst    #1, %d6                     /* FOSUB ($02)? */
    beq.s   1f
    eori.w  #0x8000, %d5
1:
    move.w  %d4, %d6
    andi.w  #0x7FFF, %d6                /* exp_a */
    move.w  %d5, %d7
    andi.w  #0x7FFF, %d7                /* exp_b */
    bne.s   2f
    tst.w   %d6
    bne.s   pm_add_ret_a                /* a + (+/-0) = a */
    and.w   %d5, %d4                    /* (+0)+(-0)=+0 in RN */
    move.w  %d4, (%a1)
    clr.l   2(%a1)
    clr.l   6(%a1)
    bra.w   pm_fast2_done
2:
    tst.w   %d6
    bne.s   3f
    move.w  %d5, (%a1)                  /* (+/-0) + b = b */
    move.l  %d2, 2(%a1)
    move.l  %d3, 6(%a1)
    bra.w   pm_fast2_done

3:
    /* Ensure |a| >= |b|: compare (exp, hi, lo) */
    cmp.w   %d7, %d6
    bhi.s   pm_add_ordered
    blo.s   pm_add_swap
    cmp.l   %d2, %d0
    bhi.s   pm_add_ordered
    blo.s   pm_add_swap
    cmp.l   %d3, %d1
    bhs.s   pm_add_ordered
pm_add_swap:
    exg     %d4, %d5
    exg     %d0, %d2
    exg     %d1, %d3
    exg     %d6, %d7

pm_add_ordered:
    sub.w   %d7, %d6                    /* diff = exp_a - exp_b >= 0 */
    cmpi.w  #65, %d6
    blo.s   1f
    bset    #4, PMTH_OFF_SANE_ENV(%a0)  /* diff >= 65: result is a, INEX */
pm_add_ret_a:
    move.w  %d4, (%a1)
    move.l  %d0, 2(%a1)
    move.l  %d1, 6(%a1)
    bra.w   pm_fast2_done

/* Right-shift b (%d2:%d3) by diff (%d6, 0..64) -> gval=(G<<1)|S in %d7 (0..3) */
1:
    moveq   #0, %d7
    tst.w   %d6
    beq.w   pm_add_aligned
    cmpi.w  #32, %d6
    bhi.s   pm_shr_gt32
    beq.s   pm_shr_eq32

/* 1 <= diff <= 31 */
    move.l  %d5, %a2                    /* save %d5 in free %a2 */
    move.w  %d6, %d5
    subq.w  #1, %d5
    btst    %d5, %d3                    /* guard = bit (d-1) of lo */
    beq.s   2f
    moveq   #2, %d7
2:
    move.l  %d3, %d5
    movea.l %d0, %a3                    /* borrow %a3 temporarily */
    moveq   #33, %d0
    sub.w   %d6, %d0
    lsl.l   %d0, %d5                    /* low (d-1) bits (when d=1, shift=32 -> 0) */
    tst.l   %d5
    beq.s   3f
    bset    #0, %d7                     /* sticky */
3:
    move.l  %d2, %d5
    moveq   #32, %d0
    sub.w   %d6, %d0
    lsl.l   %d0, %d5
    move.l  %a3, %d0
    lsr.l   %d6, %d3
    or.l    %d5, %d3
    lsr.l   %d6, %d2
    move.l  %a2, %d5
    bra.s   pm_add_aligned

pm_shr_eq32:
    tst.l   %d3
    bpl.s   1f
    moveq   #2, %d7
1:
    add.l   %d3, %d3                    /* shifts out bit 31 -> low 31 bits */
    beq.s   2f
    bset    #0, %d7
2:
    move.l  %d2, %d3
    moveq   #0, %d2
    bra.s   pm_add_aligned

pm_shr_gt32:
    cmpi.w  #64, %d6
    beq.s   pm_shr_eq64

/* 33 <= diff <= 63 (k = diff - 32 in 1..31) */
    subi.w  #32, %d6
    tst.l   %d3
    beq.s   1f
    moveq   #1, %d7
1:
    move.l  %d5, %a2
    move.w  %d6, %d5
    subq.w  #1, %d5
    btst    %d5, %d2
    beq.s   2f
    bset    #1, %d7
2:
    move.l  %d2, %d5
    movea.l %d0, %a3
    moveq   #33, %d0
    sub.w   %d6, %d0
    lsl.l   %d0, %d5
    move.l  %a3, %d0
    tst.l   %d5
    beq.s   3f
    bset    #0, %d7
3:
    move.l  %d2, %d3
    lsr.l   %d6, %d3
    moveq   #0, %d2
    move.l  %a2, %d5
    bra.s   pm_add_aligned

pm_shr_eq64:
    tst.l   %d2
    bpl.s   1f
    moveq   #2, %d7
1:
    move.l  %d2, %d6
    add.l   %d6, %d6
    or.l    %d3, %d6
    beq.s   2f
    bset    #0, %d7
2:
    moveq   #0, %d2
    moveq   #0, %d3

pm_add_aligned:
    move.w  %d4, %d6
    eor.w   %d5, %d6
    bmi.s   pm_add_diff_sign

/* Same sign: add (%d0:%d1) + (%d2:%d3) */
    add.l   %d3, %d1
    addx.l  %d2, %d0
    bcc.w   pm_add_round
    /* Overflow bit 64: sticky |= guard; guard = sum & 1; sum = (1<<63)|(sum>>1); exp_a++ */
    tst.w   %d7
    sne     %d7
    andi.w  #0x0001, %d7                /* sticky = (old_g | old_s) */
    roxr.l  #1, %d0                     /* X=1 enters bit 31 */
    roxr.l  #1, %d1                     /* old sum[0] enters C/X */
    bcc.s   1f
    bset    #1, %d7                     /* guard = old sum[0] */
1:
    move.w  %d4, %d6
    andi.w  #0x7FFF, %d6
    cmpi.w  #0x7FFE, %d6
    bhs.w   pm_fast2_fallback           /* exp_a overflow BEFORE INEX */
    addq.w  #1, %d4
    bra.w   pm_add_round

/* Opposite signs: |a| >= |b| */
pm_add_diff_sign:
    tst.w   %d7
    beq.s   1f
    /* borrow = 1, %d7 = 4 - gval */
    addq.l  #1, %d3
    bcc.s   1f
    addq.l  #1, %d2
1:
    sub.l   %d3, %d1
    subx.l  %d2, %d0
    tst.w   %d7
    beq.s   2f
    neg.w   %d7
    addq.w  #4, %d7                     /* %d7 = 4 - gval in 1..3 */
2:
    move.l  %d0, %d2
    or.l    %d1, %d2
    bne.s   3f
    tst.w   %d7
    bne.s   25f
    clr.w   (%a1)                       /* exact cancellation -> +0.0 (RN) */
    clr.l   2(%a1)
    clr.l   6(%a1)
    bra.w   pm_fast2_done
25:
    /* res == 0, extra = %d7 (1..3): res = extra << 62, exp -= 64 */
    move.w  %d4, %d6
    andi.w  #0x7FFF, %d6
    cmpi.w  #64, %d6
    ble.w   pm_fast2_fallback           /* exp - 64 <= 0 -> underflow */
    subi.w  #64, %d4
    moveq   #30, %d6
    move.l  %d7, %d0
    lsl.l   %d6, %d0
    moveq   #0, %d1
    moveq   #0, %d7
    bra.w   pm_add_round

3:
    tst.l   %d0
    bmi.s   pm_add_round                /* already normalized (lz == 0) */
    /* Compute lz (1..63) in %d6 */
    tst.l   %d0
    beq.s   4f
    bfffo   %d0{#0:#32}, %d6
    bra.s   5f
4:
    bfffo   %d1{#0:#32}, %d6
    addi.w  #32, %d6
5:
    move.w  %d4, %d5
    andi.w  #0x7FFF, %d5
    cmp.w   %d6, %d5
    ble.w   pm_fast2_fallback           /* exp - lz <= 0 -> underflow */
    sub.w   %d6, %d4

    /* Shift (%d0:%d1) left by %d6 (1..63) */
    cmpi.w  #32, %d6
    blo.s   6f
    move.w  %d6, %d5
    subi.w  #32, %d5
    move.l  %d1, %d0
    lsl.l   %d5, %d0
    moveq   #0, %d1
    bra.s   7f
6:
    move.l  %d1, %d2
    moveq   #32, %d5
    sub.w   %d6, %d5
    lsr.l   %d5, %d2
    lsl.l   %d6, %d0
    lsl.l   %d6, %d1
    or.l    %d2, %d0
7:
    /* Merge extra (%d7 in 0..3) per C fp_add lines 651-658 */
    tst.w   %d7
    beq.s   pm_add_round
    cmpi.w  #1, %d6
    bne.s   8f
    btst    #1, %d7                     /* new_g -> bit 0 of res */
    beq.s   75f
    bset    #0, %d1
75:
    andi.w  #1, %d7                     /* new_g = old new_s, new_s = 0 */
    add.w   %d7, %d7
    bra.s   pm_add_round
8:
    cmpi.w  #34, %d6
    bhs.s   9f
    subq.w  #2, %d6                     /* 0..31 */
    lsl.l   %d6, %d7
    or.l    %d7, %d1
    moveq   #0, %d7
    bra.s   pm_add_round
9:
    subi.w  #34, %d6                    /* 0..29 */
    lsl.l   %d6, %d7
    or.l    %d7, %d0
    moveq   #0, %d7

/* Final RN round of (%d0:%d1) with %d7=(G<<1)|S, %d4=sign|exp */
pm_add_round:
    tst.w   %d7
    beq.s   2f
    btst    #1, %d7                     /* GUARD? */
    beq.s   1f
    btst    #0, %d7                     /* STICKY? */
    bne.s   55f
    btst    #0, %d1                     /* odd LSB? */
    beq.s   1f
55:
    addq.l  #1, %d1
    bcc.s   1f
    addq.l  #1, %d0
    bcc.s   1f
    move.l  #0x80000000, %d0
    move.w  %d4, %d6
    andi.w  #0x7FFF, %d6
    cmpi.w  #0x7FFE, %d6
    bhs.w   pm_fast2_fallback           /* overflow BEFORE INEX */
    addq.w  #1, %d4
1:
    bset    #4, PMTH_OFF_SANE_ENV(%a0)  /* FP_EXC_INEX */
2:
    move.w  %d4, (%a1)
    move.l  %d0, 2(%a1)
    move.l  %d1, 6(%a1)
    bra.w   pm_fast2_done

    .global _pm_elems68k_entry
_pm_elems68k_entry:
    subq.l  #4, %sp
    move.l  %a0, -(%sp)
    PM_LOAD_STATE %a0
    tst.b   PMTH_OFF_ENABLED(%a0)
    bne.s   2f
    move.l  PMTH_OFF_ORIG_ELEM(%a0), 4(%sp)
    movea.l (%sp)+, %a0
    rts
2:
    movea.l (%sp)+, %a0
    subq.l  #4, %sp
    movem.l %d0-%d1/%a0-%a1, -(%sp)
    move.l  %sp, -(%sp)
    PM_LOAD_STATE %a0
    move.l  %a0, -(%sp)
    bsr.w   pm_handle_elems68k
    addq.l  #8, %sp
    tst.b   22(%sp)                     /* do_fallback */
    beq.w   pm_common_return
    PM_LOAD_STATE %a0
    move.l  PMTH_OFF_ORIG_ELEM(%a0), 20(%sp)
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

#ifndef M68K_QEMU_TEST
    .global pm_sync_env_from_rom
pm_sync_env_from_rom:
    link.w  %fp, #-2
    pea     -2(%fp)
    move.w  #0x0003, -(%sp)             /* FOGETENV */
    movea.l 8(%fp), %a0                 /* st */
    movea.l PMTH_OFF_ORIG_FP(%a0), %a0
    jsr     (%a0)
    move.w  -2(%fp), %d0
    andi.l  #0xFFFF, %d0
    movea.l 8(%fp), %a0
    move.w  %d0, PMTH_OFF_SANE_ENV(%a0)
    unlk    %fp
    rts

    .global pm_sync_env_to_rom
pm_sync_env_to_rom:
    link.w  %fp, #-2
    movea.l 8(%fp), %a0                 /* st */
    move.w  PMTH_OFF_SANE_ENV(%a0), -2(%fp)
    pea     -2(%fp)
    move.w  #0x0001, -(%sp)             /* FOSETENV */
    movea.l PMTH_OFF_ORIG_FP(%a0), %a0
    jsr     (%a0)
    unlk    %fp
    rts
#endif
