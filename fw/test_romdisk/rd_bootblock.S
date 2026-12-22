/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac M9 ROM Disk Boot Block Payload (tests page-crossing R/W without USB) */

    .text
    .global _start
_start:
    .short  0x4C4B                  /* +0:  'LK' boot block magic */
    bra.w   rd_entry                /* +2:  entry from ROM StartBoot */
    .short  0x4418                  /* +6:  bbVersion (System 6/7 new format) */
    .short  0x0000
    .byte   6
    .ascii  "System "
    .balign 2
    .org    0x8A

rd_entry:
    lea     -600(%sp), %sp

    /* 1. Gestalt('fpu ') must report gestalt68882 (2) with zero error */
    move.l  #0x66707520, %d0        /* 'fpu ' */
    .short  0xA1AD                  /* _Gestalt */
    tst.w   %d0
    bne.w   fail_rd
    cmpa.l  #2, %a0
    bne.w   fail_rd

    /* 2. Direct 68882 F-Line instructions (FNOP, FSAVE, FMOVE, FADD, FMUL, FDIV, FSQRT, FMOVEM, FCMP/FBcc) */
    .short  0xF280, 0x0000          /* fnop */
    .short  0xF327                  /* fsave -(%sp) */
    cmpi.w  #0x1F38, (%sp)
    bne.w   fail_rd
    .short  0xF35F                  /* frestore (%sp)+ */

    .short  0xF23C, 0x4000, 0x0000, 0x0064  /* fmove.l #100, %fp0 */
    .short  0xF23C, 0x4080, 0x0000, 0x0019  /* fmove.l #25, %fp1 */
    .short  0xF200, 0x0422                  /* fadd.x %fp1, %fp0 -> 125 */
    .short  0xF23C, 0x5023, 0x0004          /* fmul.w #4, %fp0 -> 500 */
    .short  0xF23C, 0x4020, 0x0000, 0x0005  /* fdiv.l #5, %fp0 -> 100 */
    .short  0xF200, 0x0004                  /* fsqrt.x %fp0, %fp0 -> 10 */
    .short  0xF200, 0x6000                  /* fmove.l %fp0, %d0 */
    cmpi.l  #10, %d0
    bne.w   fail_rd

    .short  0xF227, 0xE003          /* fmovem.x %fp0-%fp1, -(%sp) */
    .short  0xF21F, 0xD00C          /* fmovem.x (%sp)+, %fp2-%fp3 */
    .short  0xF200, 0x0838          /* fcmp.x %fp2, %fp0 */
    .short  0xF28E, fail_fpu - . - 2 /* fbne fail_fpu */

    /* 3. Real Mac IIci ROM PACK 4 (FP881 at 0x40870ACC): FI2X(300)+FI2X(45)->FX2I == 345 */
    move.w  #300, 200(%sp)
    move.w  #45, 202(%sp)
    pea     200(%sp)                /* src_ptr: i16 300 */
    pea     204(%sp)                /* dst_ptr: ext80 x1 */
    move.w  #0x200E, -(%sp)         /* FI2X */
    jsr     0x40870ACC
    pea     202(%sp)                /* src_ptr: i16 45 */
    pea     216(%sp)                /* dst_ptr: ext80 x2 */
    move.w  #0x200E, -(%sp)         /* FI2X */
    jsr     0x40870ACC
    pea     216(%sp)                /* src_ptr: ext80 x2 */
    pea     204(%sp)                /* dst_ptr: ext80 x1 */
    clr.w   -(%sp)                  /* FADDX (0x0000) */
    jsr     0x40870ACC
    pea     204(%sp)                /* src_ptr: ext80 x1 */
    pea     228(%sp)                /* dst_ptr: i16 result */
    move.w  #0x2010, -(%sp)         /* FX2I */
    jsr     0x40870ACC
    cmpi.w  #345, 228(%sp)
    bne.s   fail_fpu
    bra.s   rd_disk_check
fail_fpu:
    bra.w   fail_rd

rd_disk_check:
    move.w  0x0210, %d6             /* BootDrive */
    move.l  0x030A, %a2             /* DrvQHdr.qHead */
1:
    move.l  %a2, %d0
    beq.w   fail_rd
    cmp.w   6(%a2), %d6
    beq.s   2f
    movea.l (%a2), %a2
    bra.s   1b
2:
    move.w  8(%a2), %d7             /* dQRefNum */
    beq.w   fail_rd

    bsr.w   clr_pb
    move.w  %d6, 22(%a0)
    move.w  %d7, 24(%a0)
    move.w  #8, 26(%a0)
    .short  0xA005                  /* _Status */
    tst.w   %d0
    bne.w   fail_rd
    cmp.w   40(%a0), %d6
    bne.w   fail_rd

    lea     72(%sp), %a1
    moveq   #127, %d0
    move.l  #0x52443634, %d1
3:
    move.l  %d1, (%a1)+
    addq.l  #1, %d1
    dbf     %d0, 3b

    bsr.w   clr_pb
    move.w  %d6, 22(%a0)
    move.w  %d7, 24(%a0)
    lea     72(%sp), %a1
    move.l  %a1, 32(%a0)
    move.l  #512, 36(%a0)
    move.w  #1, 44(%a0)
    move.l  #33280, 46(%a0)          /* LBA 65 (rd_page=1, offset=512) */
    .short  0xA003                  /* _Write */
    tst.w   %d0
    bne.w   fail_rd

    lea     72(%sp), %a1
    moveq   #127, %d0
4:
    clr.l   (%a1)+
    dbf     %d0, 4b

    bsr.w   clr_pb
    move.w  %d6, 22(%a0)
    move.w  %d7, 24(%a0)
    lea     72(%sp), %a1
    move.l  %a1, 32(%a0)
    move.l  #512, 36(%a0)
    move.w  #1, 44(%a0)
    move.l  #33280, 46(%a0)
    .short  0xA002                  /* _Read */
    tst.w   %d0
    bne.w   fail_rd

    lea     72(%sp), %a1
    moveq   #127, %d0
    move.l  #0x52443634, %d1
5:
    cmp.l   (%a1)+, %d1
    bne.w   fail_rd
    addq.l  #1, %d1
    dbf     %d0, 5b

    move.l  #0x504D3952, 0x50FF000C /* 'PM9R' */
halt_ok:
    bra.s   halt_ok

fail_rd:
    move.l  #0xBAD90099, 0x50FF000C
    bra.s   halt_ok

clr_pb:
    movea.l %sp, %a0
    addq.l  #4, %a0
    moveq   #15, %d0
6:
    clr.l   (%a0)+
    dbf     %d0, 6b
    lea     4(%sp), %a0
    rts
