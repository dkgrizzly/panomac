/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script for position-independent Mac OS NuBus Slot $C Video DRVR (.Display_Video_Pano). */

OUTPUT_FORMAT("elf32-m68k")
OUTPUT_ARCH(m68k)

SECTIONS
{
    . = 0x00000000;

    .text : {
        *(.text.drvr_hdr)
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(2);
    }

    .data : {
        *(.data .data.*)
    }

    .bss : {
        *(.bss .bss.* COMMON)
    }

    ASSERT(SIZEOF(.data) == 0, "Slot C Video DRVR must not have writable .data")
    ASSERT(SIZEOF(.bss) == 0,  "Slot C Video DRVR must not have .bss")

    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
