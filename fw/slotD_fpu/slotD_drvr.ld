/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script for position-independent Mac OS NuBus Slot $D DRVR (.PanoFPU). */

OUTPUT_FORMAT("elf32-m68k")
OUTPUT_ARCH(m68k)

SECTIONS
{
    . = 0x00000000;

    .text : {
        KEEP(*(.text.drvr_hdr))
        *slotD_drvr_s.o(.text .text.* .rodata .rodata.*)
        *slotD_fpu_drvr.o(.text .text.* .rodata .rodata.*)
        *slotD_fpu_emu.o(.text .text.* .rodata .rodata.*)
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

    ASSERT(SIZEOF(.data) == 0, "Slot D DRVR must not have writable .data")
    ASSERT(SIZEOF(.bss) == 0,  "Slot D DRVR must not have .bss")

    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
