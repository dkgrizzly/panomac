/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script for PanoFast resident 'PNFS' 129 engine (PIC, no .data/.bss) */

OUTPUT_FORMAT("elf32-m68k")
OUTPUT_ARCH(m68k)
ENTRY(_pnfs_header)

SECTIONS
{
    . = 0x00000000;
    .text : {
        KEEP(*(.text.pnfs_hdr))
        *(.text*)
        *(.rodata*)
    }
    .data : { *(.data*) }
    .bss  : { *(.bss*) *(COMMON) }

    ASSERT(SIZEOF(.data) == 0, "PNFS engine must not contain .data")
    ASSERT(SIZEOF(.bss) == 0,  "PNFS engine must not contain .bss")

    /DISCARD/ : {
        *(.comment*)
        *(.note*)
        *(.eh_frame*)
    }
}
