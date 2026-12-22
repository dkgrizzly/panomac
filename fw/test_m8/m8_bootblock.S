/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac M8 Boot Block Test Payload
 * Dynamically discovers Ethernet sResource (Category 4, CType 1) via
 * Slot Manager, opens .ENET via _OpenSlot, checks EGetInfo MAC, sends a
 * 60-byte ARP frame via EWrite (WDS), receives it back via ERead over MII
 * loopback, and marks SYS_SCRATCH = 'PMA8' (0x504D4138).
 */

    .text
    .global _start
_start:
    .short  0x4C4B                  /* +0:  'LK' boot block magic */
    bra.w   m8_entry                /* +2:  entry from ROM StartBoot */
    .short  0x4418                  /* +6:  bbVersion (System 6/7 format) */
    .short  0x0000
    .byte   6
    .ascii  "System "
    .balign 2
    .org    0x8A

m8_entry:
    /* Stack workspace (offsets relative to %a6 = %sp):
     *   0..255  : name_buf (256 B)
     * 256..279  : local_se (24 B)
     * 280..335  : sp_blk / io_pb (56 B)
     * 336..355  : info_buf / tx_hdr (20 B)
     * 356..419  : rx_buf (64 B)
     * 420..483  : tx_pay (64 B)
     * 484..511  : wds (3 entries * 6 B = 18 B -> padded 28 B)
     */
    lea     -512(%sp), %sp
    movea.l %sp, %a6

    /* 1. Dynamically find Network/Ethernet card via _SGetTypeSRsrc (d0=21) */
    lea     280(%a6), %a0
    bsr.w   clr_56
    move.w  #0x0004, 40(%a0)        /* spCategory = catNetwork (4) */
    move.w  #0x0001, 42(%a0)        /* spCType    = typeEtherNet (1) */
    clr.w   44(%a0)                 /* spDrvrSW   = 0 (wildcard) */
    clr.w   46(%a0)                 /* spDrvrHW   = 0 (wildcard) */
    move.b  #0x03, 48(%a0)          /* spTBMask   = ignore DrvrHW & DrvrSW */
    clr.b   49(%a0)                 /* spSlot     = 0 (start search) */
    clr.b   50(%a0)                 /* spId       = 0 */
    clr.b   51(%a0)                 /* spExtDev   = 0 */
    moveq   #21, %d0                /* _SGetTypeSRsrc */
    .short  0xA06E
    tst.w   %d0
    bne.w   fail_sgettype

    move.b  49(%a0), %d4            /* discovered slot */
    move.b  50(%a0), %d5            /* discovered sRsrcId */

    /* 2. _SReadDrvrName (d0=25) */
    move.l  %a6, 0(%a0)             /* spResult = name_buf */
    moveq   #25, %d0
    .short  0xA06E
    tst.w   %d0
    bne.w   fail_sname

    /* 3. _OpenSlot (0xA200) */
    lea     256(%a6), %a2           /* local_se */
    movea.l %a2, %a0
    clr.l   (%a0)+
    clr.l   (%a0)+
    clr.l   (%a0)+
    clr.l   (%a0)+
    clr.l   (%a0)+
    clr.l   (%a0)+
    move.b  %d4, 0(%a2)             /* seSlot */
    move.b  %d5, 1(%a2)             /* seRsrcId */
    move.l  %a6, 12(%a2)            /* seDevice name ptr */
    clr.b   16(%a2)

    lea     280(%a6), %a0           /* io_pb */
    bsr.w   clr_56
    move.l  %a6, 18(%a0)            /* ioNamePtr = name_buf */
    clr.b   27(%a0)                 /* ioPermssn = 0 */
    clr.l   28(%a0)                 /* ioMix = 0 */
    move.w  #0x0001, 32(%a0)        /* ioFlags = fMulti */
    move.l  %a2, 34(%a0)            /* ioSEBlkPtr = local_se */
    .short  0xA200                  /* _OpenSlot */
    tst.w   %d0
    bne.w   fail_open
    move.w  24(%a0), %d6            /* %d6 = .ENET ioRefNum */

    /* 4. EGetInfo (csCode=252) -> verify MAC 02:50:4D:00:00:01 */
    lea     280(%a6), %a0
    bsr.w   clr_56
    move.w  %d6, 24(%a0)            /* ioRefNum */
    move.w  #252, 26(%a0)           /* csCode = CS_EGETINFO */
    lea     336(%a6), %a1
    move.l  %a1, 30(%a0)            /* ePointer (+30) = buf */
    move.w  #18, 34(%a0)            /* eBuffSize (+34) = size */
    .short  0xA004                  /* _Control */
    tst.w   %d0
    bne.w   fail_egetinfo

    lea     336(%a6), %a1
    cmp.l   #0x02504D00, 0(%a1)
    bne.w   fail_mac
    cmp.w   #0x0001, 4(%a1)
    bne.w   fail_mac

    /* 5. Build 60-byte ARP frame in 2 WDS segments (14B hdr + 46B payload) */
    /* tx_hdr at 336(%a6): dst=02:50:4D:00:00:01, src=zero (driver fills), type=0806 */
    lea     336(%a6), %a1
    move.l  #0x02504D00, 0(%a1)
    move.w  #0x0001, 4(%a1)
    clr.l   6(%a1)
    clr.w   10(%a1)
    move.w  #0x0806, 12(%a1)

    /* tx_pay at 420(%a6): 46 bytes starting with 'M8OK' */
    lea     420(%a6), %a1
    move.l  #0x4D384F4B, (%a1)+     /* 'M8OK' */
    moveq   #41, %d0
    moveq   #0x21, %d1
1:
    move.b  %d1, (%a1)+
    addq.b  #1, %d1
    dbf     %d0, 1b

    /* WDS at 484(%a6) */
    lea     484(%a6), %a2
    move.w  #14, 0(%a2)
    lea     336(%a6), %a1
    move.l  %a1, 2(%a2)
    move.w  #46, 6(%a2)
    lea     420(%a6), %a1
    move.l  %a1, 8(%a2)
    clr.w   12(%a2)                 /* end of WDS */

    /* EWrite (csCode=249) */
    lea     280(%a6), %a0
    bsr.w   clr_56
    move.w  %d6, 24(%a0)
    move.w  #249, 26(%a0)           /* csCode = CS_EWRITE */
    move.l  %a2, 30(%a0)            /* ePointer (+30) = WDS ptr */
    .short  0xA004
    tst.w   %d0
    bne.w   fail_ewrite

    /* 6. Poll ERead (csCode=250) until loopback frame arrives */
    move.w  #2000, %d7
poll_rx:
    lea     280(%a6), %a0
    bsr.w   clr_56
    move.w  %d6, 24(%a0)
    move.w  #250, 26(%a0)           /* csCode = CS_EREAD */
    lea     356(%a6), %a1
    move.l  %a1, 30(%a0)            /* ePointer (+30) = rx_buf */
    move.w  #64, 34(%a0)            /* eBuffSize (+34) = buf_size */
    .short  0xA004
    tst.w   %d0
    bne.w   fail_eread
    lea     280(%a6), %a0
    cmp.w   #60, 36(%a0)
    bge.s   got_rx
    dbf     %d7, poll_rx
    bra.w   fail_rx_timeout

got_rx:
    lea     356(%a6), %a1
    cmp.w   #0x0806, 12(%a1)
    bne.w   fail_rx_data
    cmp.l   #0x4D384F4B, 14(%a1)    /* 'M8OK' */
    bne.w   fail_rx_data

    /* Check 24-bit vs 32-bit SYS_SCRATCH alias */
    tst.b   0x0CB2
    bne.s   2f
    move.l  #0x504D4138, 0x00FF000C /* 'PMA8' */
    bra.s   halt_ok
2:
    move.l  #0x504D4138, 0x50FF000C /* 'PMA8' */
halt_ok:
    bra.s   halt_ok

fail_sgettype:
    move.l  #0xBADA0001, %d0
    bra.s   fail_store
fail_sname:
    move.l  #0xBADA0002, %d0
    bra.s   fail_store
fail_open:
    move.l  #0xBADA0003, %d0
    bra.s   fail_store
fail_egetinfo:
    move.l  #0xBADA0004, %d0
    bra.s   fail_store
fail_mac:
    move.l  #0xBADA0005, %d0
    bra.s   fail_store
fail_ewrite:
    move.l  #0xBADA0006, %d0
    bra.s   fail_store
fail_eread:
    move.l  #0xBADA0007, %d0
    bra.s   fail_store
fail_rx_timeout:
    move.l  #0xBADA0008, %d0
    bra.s   fail_store
fail_rx_data:
    move.l  #0xBADA0009, %d0
fail_store:
    tst.b   0x0CB2
    bne.s   3f
    move.l  %d0, 0x00FF000C
    bra.w   halt_ok
3:
    move.l  %d0, 0x50FF000C
    bra.w   halt_ok

clr_56:
    movea.l %a0, %a1
    moveq   #13, %d1
4:
    clr.l   (%a1)+
    dbf     %d1, 4b
    rts
