/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script for position-independent Mac OS NuBus Slot $9 DRVR (.PanoUSB9).
 * Merges .text and .rodata into one contiguous block starting at _drvr_start
 * and forbids .data or .bss so all code runs from any Mac OS System Heap block.
 */

OUTPUT_FORMAT("elf32-m68k")
OUTPUT_ARCH(m68k)

SECTIONS
{
    . = 0x00000000;

    .text : {
        KEEP(*(.text.drvr_hdr))
        *slot9_drvr_s.o(.text .text.* .rodata .rodata.*)
        *slot9_usb_isp1760.o(.text .text.* .rodata .rodata.*)
        *slot9_usb_hid.o(.text .text.* .rodata .rodata.*)
        *slot9_usb_msc.o(.text .text.* .rodata .rodata.*)
        *slot9_usb_scsi_shim.o(.text .text.* .rodata .rodata.*)
        *slot9_usb_floppy_cache.o(.text .text.* .rodata .rodata.*)
        *slot9_usb_ramdisk.o(.text .text.* .rodata .rodata.*)
        *slot9_usb_mac_shim.o(.text .text.* .rodata .rodata.*)
        *slot9_fpu_emu.o(.text .text.* .rodata .rodata.*)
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

    ASSERT(SIZEOF(.data) == 0, "Slot 9 DRVR must not have writable .data")
    ASSERT(SIZEOF(.bss) == 0,  "Slot 9 DRVR must not have .bss")

    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
