/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script for PanoMath resident SANE engine ('PMTH' resource 129, PIC) */

OUTPUT_FORMAT("elf32-m68k")
OUTPUT_ARCH(m68k)
ENTRY(_pmth_header)

SECTIONS
{
    . = 0x00000000;
    .text : {
        KEEP(*(.text.pmth_hdr))
        *pmth_sane_traps.o(.text .text.* .rodata .rodata.*)
        *pmth_sane_engine.o(.text .text.* .rodata .rodata.*)
        *pmth_fp_math.o(.text .text.* .rodata .rodata.*)
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(2);
    }
    .data : { *(.data .data.*) }
    .bss  : { *(.bss .bss.* COMMON) }

    ASSERT(SIZEOF(.data) == 0, "PMTH resident code must not contain .data")
    ASSERT(SIZEOF(.bss) == 0,  "PMTH resident code must not contain .bss")

    /DISCARD/ : {
        *(.comment*)
        *(.note*)
        *(.eh_frame*)
    }
}