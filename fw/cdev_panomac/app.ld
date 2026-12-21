/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script for standalone System 7+ PanoMac App 'CODE' 1 resource (PIC, no .data/.bss) */

OUTPUT_FORMAT("elf32-m68k")
OUTPUT_ARCH(m68k)
ENTRY(_app_entry)

SECTIONS
{
    . = 0x00000000;
    .text : {
        *(.text.app_entry)
        *(.text*)
        *(.rodata*)
    }
    .data : { *(.data*) }
    .bss  : { *(.bss*) *(COMMON) }

    ASSERT(SIZEOF(.data) == 0, "app CODE 1 resource must not contain .data")
    ASSERT(SIZEOF(.bss) == 0, "app CODE 1 resource must not contain .bss")

    /DISCARD/ : {
        *(.comment*)
        *(.note*)
        *(.eh_frame*)
    }
}
