#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Pack Panologic G1 FPGA bitstream, Mac IIci ROM, Decl ROMs, and optional PMRD ROM disk."""

import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pack_fw import lz4_compress_block  # noqa: E402

PMRM_MAGIC = 0x504D524D  # "PMRM"
PMDR_MAGIC = 0x504D4452  # "PMDR"
PMDR_EXT_SLOTC = 0x504D4331  # "PMC1"
PMDR_EXT_SLOTCD = 0x504D4344  # "PMCD"
PMRD_MAGIC = 0x504D5244  # "PMRD"
PTCF_MAGIC = 0x50544346  # "PTCF"

ROM_OFFSET = 0x0C0000
DECL_OFFSET = 0x116000
PTCF_OFFSET = 0x12A000
BASE_IMAGE_SIZE = 0x130000
ROMDISK_OFFSET = 0x130000
CONFIG_OFFSET = 0x3F0000
FLASH_4MB_SIZE = 4 * 1024 * 1024

MAX_BIT_SIZE = ROM_OFFSET
MAX_ROM_REGION = DECL_OFFSET - ROM_OFFSET
MAX_DECL_REGION = PTCF_OFFSET - DECL_OFFSET


def word_sum_be(data: bytes) -> int:
    padded = data + b"\x00" * ((4 - len(data) % 4) % 4)
    total = 0
    for i in range(0, len(padded), 4):
        total = (total + struct.unpack_from(">I", padded, i)[0]) & 0xFFFFFFFF
    return total


def prep_decl(path: str | None) -> tuple[int, bytes, int]:
    if not path:
        return 0, b"", 0
    with open(path, "rb") as fh:
        data = fh.read()
    if len(data) == 0 or (len(data) % 4) != 0 or len(data) > 65536:
        raise ValueError(f"{path}: Decl ROM size {len(data)} must be 4..65536 bytes (4-byte multiple)")
    return len(data), lz4_compress_block(data), word_sum_be(data)


def main() -> int:
    ap = argparse.ArgumentParser(description="Build 1 MB / 4 MB PanoMac G1 SPI flash images.")
    ap.add_argument("--bit", required=True, help="Compressed FPGA binary (.bin) for 0x000000")
    ap.add_argument("--rom", required=True, help="Raw 512 KB Mac IIci ROM image")
    ap.add_argument("--slot9", default=None, help="Optional Slot $9 Decl ROM binary")
    ap.add_argument("--slotA", default=None, help="Optional Slot $A Decl ROM binary")
    ap.add_argument("--slotC", default=None, help="Optional Slot $C Decl ROM binary")
    ap.add_argument("--slotD", default=None, help="Optional Slot $D Decl ROM binary")
    ap.add_argument("--romdisk", default=None, help="Optional HFS ROM disk image (.dsk/.img) for 0x100000")
    ap.add_argument("--mon-sense", type=int, choices=[2, 6, 10, 11, 12], default=6,
                    help="Display mode (2=512x384@1024x768, 6=640x480 RBV, 10=640x480 SlotC, 11=800x600 SlotC, 12=512x384 SlotC 2x) written to PTCF")
    ap.add_argument("--pad-4mb", action="store_true", help="Pad output with --romdisk to full 4 MB")
    ap.add_argument("-o", "--output", required=True, help="Output SPI flash image path")
    args = ap.parse_args()

    bit_data = open(args.bit, "rb").read()
    if len(bit_data) == 0 or len(bit_data) > MAX_BIT_SIZE:
        print(f"ERROR: bitstream {len(bit_data)} B exceeds 0x{MAX_BIT_SIZE:06X} ({MAX_BIT_SIZE} B)", file=sys.stderr)
        return 1

    rom_raw = open(args.rom, "rb").read()
    if len(rom_raw) == 0 or (len(rom_raw) % 4) != 0:
        print(f"ERROR: ROM size {len(rom_raw)} must be non-zero multiple of 4 bytes", file=sys.stderr)
        return 1

    rom_comp = lz4_compress_block(rom_raw)
    rom_hdr = struct.pack(">IIII", PMRM_MAGIC, len(rom_raw), len(rom_comp), word_sum_be(rom_raw))
    has_decls = any((args.slot9, args.slotA, args.slotC, args.slotD))
    max_rom = MAX_ROM_REGION if has_decls else (PTCF_OFFSET - ROM_OFFSET)
    if len(rom_hdr) + len(rom_comp) > max_rom:
        print(f"ERROR: compressed ROM {len(rom_hdr) + len(rom_comp)} B > {max_rom} B", file=sys.stderr)
        return 1

    image = bytearray(b"\xFF" * BASE_IMAGE_SIZE)
    image[0 : len(bit_data)] = bit_data
    image[ROM_OFFSET : ROM_OFFSET + len(rom_hdr)] = rom_hdr
    image[ROM_OFFSET + len(rom_hdr) : ROM_OFFSET + len(rom_hdr) + len(rom_comp)] = rom_comp

    if has_decls:
        s9_raw, s9_comp, s9_sum = prep_decl(args.slot9)
        sa_raw, sa_comp, sa_sum = prep_decl(args.slotA)
        sc_raw, sc_comp, sc_sum = prep_decl(args.slotC)
        sd_raw, sd_comp, sd_sum = prep_decl(args.slotD)
        s9_pad = s9_comp + b"\x00" * ((4 - len(s9_comp) % 4) % 4)
        sa_pad = sa_comp + b"\x00" * ((4 - len(sa_comp) % 4) % 4)
        has_sc_blk = bool(args.slotC or args.slotD)
        sc_hdr = struct.pack(">III", sc_raw, len(sc_comp), sc_sum) if has_sc_blk else b""
        sc_pad = (sc_comp + b"\x00" * ((4 - len(sc_comp) % 4) % 4)) if args.slotC else b""
        sd_hdr = struct.pack(">III", sd_raw, len(sd_comp), sd_sum) if args.slotD else b""
        sd_pad = (sd_comp + b"\x00" * ((4 - len(sd_comp) % 4) % 4)) if args.slotD else b""
        ext_magic = PMDR_EXT_SLOTCD if args.slotD else (PMDR_EXT_SLOTC if args.slotC else 0)
        decl_hdr = struct.pack(
            ">IIIIIIII",
            PMDR_MAGIC, s9_raw, len(s9_comp), s9_sum, sa_raw, len(sa_comp), sa_sum,
            ext_magic,
        )
        decl_total = len(decl_hdr) + len(s9_pad) + len(sa_pad) + len(sc_hdr) + len(sc_pad) + len(sd_hdr) + len(sd_pad)
        if decl_total > MAX_DECL_REGION:
            print(f"ERROR: Decl ROM container {decl_total} B > {MAX_DECL_REGION} B", file=sys.stderr)
            return 1
        p = DECL_OFFSET
        image[p : p + len(decl_hdr)] = decl_hdr
        p += len(decl_hdr)
        image[p : p + len(s9_pad)] = s9_pad
        p += len(s9_pad)
        image[p : p + len(sa_pad)] = sa_pad
        p += len(sa_pad)
        if has_sc_blk:
            image[p : p + len(sc_hdr)] = sc_hdr
            p += len(sc_hdr)
            image[p : p + len(sc_pad)] = sc_pad
            p += len(sc_pad)
        if args.slotD:
            image[p : p + len(sd_hdr)] = sd_hdr
            p += len(sd_hdr)
            image[p : p + len(sd_pad)] = sd_pad

    ptcf = struct.pack(">II", PTCF_MAGIC, args.mon_sense)
    image[PTCF_OFFSET : PTCF_OFFSET + len(ptcf)] = ptcf

    if args.romdisk:
        rd_raw = open(args.romdisk, "rb").read()
        if len(rd_raw) == 0 or (len(rd_raw) % 512) != 0 or len(rd_raw) > (4 * 1024 * 1024):
            print(f"ERROR: ROM disk size {len(rd_raw)} must be 512 B..4 MB multiple of 512", file=sys.stderr)
            return 1
        rd_comp = lz4_compress_block(rd_raw)
        rd_hdr = struct.pack(">IIII", PMRD_MAGIC, len(rd_raw), len(rd_comp), word_sum_be(rd_raw))
        rd_total = len(rd_hdr) + len(rd_comp)
        if ROMDISK_OFFSET + rd_total > CONFIG_OFFSET:
            print(f"ERROR: compressed ROM disk {rd_total} B overlaps 0x{CONFIG_OFFSET:06X} config sector", file=sys.stderr)
            return 1
        out_len = FLASH_4MB_SIZE if args.pad_4mb else ((ROMDISK_OFFSET + rd_total + 0xFFFF) & ~0xFFFF)
        if not args.pad_4mb and out_len > CONFIG_OFFSET:
            out_len = CONFIG_OFFSET
        image.extend(b"\xFF" * (out_len - len(image)))
        image[ROMDISK_OFFSET : ROMDISK_OFFSET + len(rd_hdr)] = rd_hdr
        image[ROMDISK_OFFSET + len(rd_hdr) : ROMDISK_OFFSET + rd_total] = rd_comp
        print(
            f"Packed {args.output}: bit={len(bit_data)} B, rom={len(rom_comp)} B, "
            f"romdisk={len(rd_raw)}->{len(rd_comp)} B ({100.0 * len(rd_comp) / len(rd_raw):.1f}%), "
            f"total={len(image)} B"
        )
    else:
        print(f"Packed {args.output}: bit={len(bit_data)} B, rom={len(rom_comp)} B, total={len(image)} B")

    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "wb") as fh:
        fh.write(image)
    return 0


if __name__ == "__main__":
    sys.exit(main())
