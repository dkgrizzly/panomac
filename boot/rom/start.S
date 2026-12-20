/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac 68020 Internal BRAM Boot Stub Entry */

    .section .vectors, "ax"
    .global _vectors
    .global _start
_vectors:
    .long 0xF0001800    /* Initial SSP: top of 2 KB Boot SRAM */
    .long _start        /* Initial PC: executed directly from $F000_0008 */

    .text
_start:
    move.w #0x2700, %sr
    lea    0xF0001800, %sp
    jsr    boot_main
halt_loop:
    stop   #0x2700
    bra.s  halt_loop
