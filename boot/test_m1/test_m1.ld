/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script for M1 SoC Verification Payload loaded into $4080_0000 */

OUTPUT_FORMAT("elf32-m68k")
ENTRY(_m1_entry)

MEMORY
{
    MACROM (rx) : ORIGIN = 0x40800000, LENGTH = 512K
}

SECTIONS
{
    .text : {
        . = 0x0;
        LONG(0x504D5431);       /* Magic word at +0 */
        LONG(_m1_entry);        /* Reset PC vector at +4 */
        *(.text*)
        *(.rodata*)
        *(.data*)
        . = ALIGN(4);
    } > MACROM

    /DISCARD/ : {
        *(.comment)
        *(.note*)
    }
}
