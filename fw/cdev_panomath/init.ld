/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script for PanoMath 'INIT' 128 code resource (PIC, no .data/.bss) */

OUTPUT_FORMAT("elf32-m68k")
OUTPUT_ARCH(m68k)
ENTRY(_init_entry)

SECTIONS
{
    . = 0x00000000;
    .text : {
        *(.text.init_entry)
        *(.text*)
        *(.rodata*)
        . = ALIGN(2);
    }
    .data : { *(.data*) }
    .bss  : { *(.bss*) *(COMMON) }

    ASSERT(SIZEOF(.data) == 0, "INIT resource must not contain .data")
    ASSERT(SIZEOF(.bss) == 0,  "INIT resource must not contain .bss")

    /DISCARD/ : {
        *(.comment*)
        *(.note*)
        *(.eh_frame*)
    }
}