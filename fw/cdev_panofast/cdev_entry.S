/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Pascal entry trampoline for PanoFast Classic Mac OS 'cdev' resource (-4064) */

    .section .text.cdev_entry, "ax", @progbits
    .global _cdev_entry
_cdev_entry:
    movem.l %d3-%d7/%a2-%a6, -(%sp) /* 40 bytes pushed */
    lea     44(%sp), %a0            /* 40 + 4(ret_pc) = 44 */

    move.l  (%a0), -(%sp)           /* CPDialog */
    move.l  4(%a0), -(%sp)          /* cdevValue */
    move.l  8(%a0), -(%sp)          /* theEvent */
    move.w  12(%a0), %d0
    ext.l   %d0
    move.l  %d0, -(%sp)             /* CPanelID */
    move.w  14(%a0), %d0
    ext.l   %d0
    move.l  %d0, -(%sp)             /* numItems */
    move.w  16(%a0), %d0
    ext.l   %d0
    move.l  %d0, -(%sp)             /* item */
    move.w  18(%a0), %d0
    ext.l   %d0
    move.l  %d0, -(%sp)             /* message */

    bsr.w   cdev_main
    lea     28(%sp), %sp
    move.l  %d0, 64(%sp)            /* store return result in Pascal long slot */

    movem.l (%sp)+, %d3-%d7/%a2-%a6
    movea.l (%sp)+, %a0             /* return PC */
    lea     20(%sp), %sp            /* pop 20 B of Pascal args */
    jmp     (%a0)
