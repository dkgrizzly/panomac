/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Entry trampoline for standalone System 7+ PanoMac App ('APPL') */

    .section .text.app_entry, "ax", @progbits
    .global _app_entry
_app_entry:
    lea     -4(%a5), %a0            /* &qd.thePort */
    move.l  %a0, -(%sp)
    bsr.w   app_main
    addq.l  #4, %sp
    .short  0xA9F4                  /* _ExitToShell */
