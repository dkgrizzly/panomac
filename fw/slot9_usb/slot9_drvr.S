/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $9 Macintosh Device Manager Skeleton Driver (.PanoUSB9)
 * Opened during Mac IIci boot when fOpenAtStart is set in Functional sResource.
 */

    .text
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
    .byte   9
    .ascii  ".PanoUSB9"
    .balign 2

drvr_open:
    movem.l %d1/%a1-%a2, -(%sp)
    tst.b   0x0CB2
    bne.s   1f
    movea.l #0x00900000, %a1
    movea.l #0x00FF000C, %a2
    bra.s   2f
1:
    movea.l #0xF9000000, %a1
    movea.l #0x50FF000C, %a2
2:
    move.l  0x030C(%a1), %d0
    cmp.l   #0x504D3931, %d0        /* Expect 'PM91' written by PrimaryInit */
    bne.s   open_fail

    move.l  #0x504D394F, %d0        /* Write 'PM9O' to HC_SCRATCH */
    move.l  %d0, 0x030C(%a1)
    move.l  0x030C(%a1), %d1
    cmp.l   %d0, %d1
    bne.s   open_fail

    move.l  %d0, (%a2)              /* Record 'PM9O' in SYS_SCRATCH */
    movem.l (%sp)+, %d1/%a1-%a2
    moveq   #0, %d0                 /* noErr */
    rts

open_fail:
    move.l  #0xBAD90002, (%a2)
    movem.l (%sp)+, %d1/%a1-%a2
    moveq   #-1, %d0
    rts

drvr_prime:
drvr_ctl:
drvr_status:
    moveq   #0, %d0
    movea.l 0x08FC, %a0             /* JIODone */
    jmp     (%a0)

drvr_close:
    moveq   #0, %d0
    rts
