/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script for PanoMac 4 KB Internal Boot ROM BRAM ($F000_0000) */

OUTPUT_FORMAT("elf32-m68k")
ENTRY(_start)

MEMORY
{
    BOOTROM (rx) : ORIGIN = 0xF0000000, LENGTH = 4K
    SRAM    (rw) : ORIGIN = 0xF0001000, LENGTH = 2K
}

SECTIONS
{
    .text : {
        KEEP(*(.vectors))
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
    } > BOOTROM

    .data : {
        *(.data*)
        . = ALIGN(4);
    } > BOOTROM

    .bss (NOLOAD) : {
        *(.bss*)
        *(COMMON)
    } > SRAM

    /DISCARD/ : {
        *(.comment)
        *(.note*)
    }
}
