/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac M1 Verification Payload ($4080_0000)
 * Exercises:
 *   1. ROM write-protection at $4080_0000
 *   2. L1 cache hits, conflict misses ($0001_0000/$0001_4000/$0001_8000),
 *      write-through coherence against uncached reads, and cache flush
 *   3. 68030 PMMU stub (PFLUSHA, PMOVE (A0),TC, PMOVE (A0),CRP,
 *      PMOVE 8(A0),TC, PTEST) -> SYS_PMMU_CNT == 5
 *   4. 24-bit <-> 32-bit translation via $50FF_0000 / $FF_0000 alias
 *      (Bank A $0002_0000 alias, $80_0004 ROM mirror, Bank B $0102_0000 intact)
 */

    .text
    .global _m1_entry
_m1_entry:
    move.w  #0x2700, %sr
    lea     0x00100000, %sp     /* Stack in Bank A RAM */

    /* 1. Verify ROM Write Protection at $4080_0000 */
    move.l  0x40800000, %d2
    move.l  #0xDEADBEEF, 0x40800000
    move.l  0x40800000, %d3
    cmp.l   %d2, %d3
    bne     fail_wp

    /* 2. Verify L1 Cache conflict misses & write-through coherence */
    move.l  #0x11112222, 0x00010000
    move.l  #0x33334444, 0x00014000
    move.l  #0x55556666, 0x00018000
    /* Read back forcing L1 replacements */
    cmp.l   #0x11112222, 0x00010000
    bne     fail_cache
    cmp.l   #0x33334444, 0x00014000
    bne     fail_cache
    cmp.l   #0x55556666, 0x00018000
    bne     fail_cache

    /* Write-through check: write cached, disable cache, read LPDDR directly */
    move.l  #0xCAFEBABE, 0x00010004
    move.l  0xF0010000, %d0
    andi.l  #0xFFFFFFEF, %d0    /* clear SYS_CACHE_EN (bit 4) */
    move.l  %d0, 0xF0010000
    cmp.l   #0xCAFEBABE, 0x00010004
    bne     fail_wt
    ori.l   #0x00000030, %d0    /* re-enable cache + flush (bits 4 & 5) */
    move.l  %d0, 0xF0010000
wait_flush:
    move.l  0xF0010000, %d0
    btst    #17, %d0
    bne.s   wait_flush

    /* 3. Verify 68030 PMMU Stub intercepts all 5 opcodes as NOPs */
    lea     0x00020100, %a0
    .word   0xF000, 0x2400              /* pflusha */
    .word   0xF010, 0x4000              /* pmove (%a0), %tc */
    .word   0xF010, 0x4C00              /* pmove (%a0), %crp */
    .word   0xF028, 0x4000, 0x0008      /* pmove 8(%a0), %tc */
    .word   0xF039, 0x9F00, 0x0000, 0x0100 /* ptest #0, (0x00000100).l, #7 */
    cmpi.l  #5, 0xF0010008              /* SYS_PMMU_CNT == 5 */
    bne     fail_pmmu

    /* 4. Verify 24-bit <-> 32-bit Address Translation */
    move.l  #0xAA550001, 0x00020000     /* Bank A ($0002_0000) */
    move.l  #0xBB660002, 0x04020000     /* Bank B ($0402_0000) */

    /* Switch to 24-bit mode via $50FF_0000 (clear bit 3 = mmu_32bit) */
    move.l  0x50FF0000, %d0
    andi.l  #0xFFFFFFF7, %d0
    move.l  %d0, 0x50FF0000

    /* In 24-bit mode, upper byte $AA is masked off -> $0002_0000 Bank A */
    cmpi.l  #0xAA550001, 0xAA020000
    bne     fail_24a

    /* In 24-bit mode, $80_0004 aliases $4080_0004 ROM entry vector */
    move.l  0x00800004, %d1
    lea     _m1_entry, %a1
    cmp.l   %a1, %d1
    bne     fail_24rom

    /* Restore 32-bit mode via 24-bit $FF_0000 (-> $50FF_0000) */
    move.l  0x00FF0000, %d0
    ori.l   #0x00000008, %d0
    move.l  %d0, 0x00FF0000

    /* Verify Bank B ($0402_0000) is still intact */
    cmpi.l  #0xBB660002, 0x04020000
    bne     fail_32b

    /* Print M1_SOC_PASS\r\n and write 0x600DF00D to SYS_SCRATCH */
    lea     pass_msg(%pc), %a2
    bsr.w   print_str
    move.l  #0x600DF00D, 0xF001000C
done_loop:
    stop    #0x2700
    bra.s   done_loop

fail_wp:
    move.l  #0xBAD00001, 0xF001000C
    bra.s   fail_print
fail_cache:
    move.l  #0xBAD00002, 0xF001000C
    bra.s   fail_print
fail_wt:
    move.l  #0xBAD00003, 0xF001000C
    bra.s   fail_print
fail_pmmu:
    move.l  #0xBAD00004, 0xF001000C
    bra.s   fail_print
fail_24a:
    move.l  0x00FF0000, %d0
    ori.l   #0x00000008, %d0
    move.l  %d0, 0x00FF0000
    move.l  #0xBAD00005, 0xF001000C
    bra.s   fail_print
fail_24rom:
    move.l  0x00FF0000, %d0
    ori.l   #0x00000008, %d0
    move.l  %d0, 0x00FF0000
    move.l  #0xBAD00006, 0xF001000C
    bra.s   fail_print
fail_32b:
    move.l  #0xBAD00007, 0xF001000C
fail_print:
    lea     fail_msg(%pc), %a2
    bsr.s   print_str
    bra.w   done_loop

print_str:
    move.b  (%a2)+, %d0
    beq.s   print_done
print_wait:
    move.l  0xF0011014, %d1
    btst    #0, %d1
    bne.s   print_wait
    andi.l  #0xFF, %d0
    move.l  %d0, 0xF0011010
    bra.s   print_str
print_done:
    rts

pass_msg:
    .asciz  "M1_SOC_PASS\r\n"
fail_msg:
    .asciz  "M1_SOC_FAIL\r\n"
