/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Entry trampoline for Classic Mac OS 'INIT' extension PanoRAM */

    .section .text.init_entry, "ax", @progbits
    .global _init_entry
_init_entry:
    movem.l %d0-%d7/%a0-%a6, -(%sp)
    bsr.w   panoram_init_main
    movem.l (%sp)+, %d0-%d7/%a0-%a6
    rts
