#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Pack a ROM binary into a 1 MB M25P80 SPI flash image with PMRM + LZ4 header."""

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
PTCF_MAGIC = 0x50544346  # "PTCF"
ROM_OFFSET = 0x090000
DECL_OFFSET = 0x0E6000
PTCF_OFFSET = 0x0FA000
FLASH_SIZE = 1024 * 1024
MAX_ROM_REGION = DECL_OFFSET - ROM_OFFSET
MAX_DECL_REGION = PTCF_OFFSET - DECL_OFFSET


def word_sum_be(data: bytes) -> int:
    padded = data + b"\x00" * ((4 - len(data) % 4) % 4)
    total = 0
    for i in range(0, len(padded), 4):
        total = (total + struct.unpack_from(">I", padded, i)[0]) & 0xFFFFFFFF
    return total


def main() -> int:
    ap = argparse.ArgumentParser(description="Pack ROM payload into 1 MB SPI flash image.")
    ap.add_argument("input", help="Input raw ROM binary")
    ap.add_argument("-o", "--output", required=True, help="Output 1 MB SPI flash binary")
    ap.add_argument("--mon-sense", type=int, choices=[2, 6, 10, 11, 12], default=None,
                    help="Optional display mode (2=512x384@1024x768, 6=640x480 RBV, 10=640x480 SlotC, 11=800x600 SlotC, 12=512x384 SlotC 2x) written to PTCF at 0x0FA000")
    ap.add_argument("--slot9", default=None, help="Optional Slot $9 Decl ROM binary")
    ap.add_argument("--slotA", default=None, help="Optional Slot $A Decl ROM binary")
    ap.add_argument("--slotC", default=None, help="Optional Slot $C Decl ROM binary")
    ap.add_argument("--slotD", default=None, help="Optional Slot $D Decl ROM binary")
    args = ap.parse_args()

    with open(args.input, "rb") as fh:
        raw = fh.read()

    if len(raw) == 0 or (len(raw) % 4) != 0:
        print(f"ERROR: input size {len(raw)} must be non-zero multiple of 4 bytes", file=sys.stderr)
        return 1

    comp = lz4_compress_block(raw)
    hdr = struct.pack(">IIII", PMRM_MAGIC, len(raw), len(comp), word_sum_be(raw))
    total_payload = len(hdr) + len(comp)

    has_decls = any((args.slot9, args.slotA, args.slotC, args.slotD))
    max_rom = MAX_ROM_REGION if has_decls else (PTCF_OFFSET - ROM_OFFSET)
    if total_payload > max_rom:
        print(
            f"ERROR: compressed ROM {total_payload} B exceeds 1 MB flash slot ({max_rom} B)",
            file=sys.stderr,
        )
        return 1

    image = bytearray(b"\xFF" * FLASH_SIZE)
    image[ROM_OFFSET : ROM_OFFSET + len(hdr)] = hdr
    image[ROM_OFFSET + len(hdr) : ROM_OFFSET + total_payload] = comp

    if has_decls:
        def prep_decl(path):
            if not path:
                return 0, b"", 0
            d = open(path, "rb").read()
            if len(d) == 0 or (len(d) % 4) != 0 or len(d) > 65536:
                raise ValueError(f"{path}: Decl ROM size {len(d)} must be 4..65536 and multiple of 4")
            return len(d), lz4_compress_block(d), word_sum_be(d)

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

    if args.mon_sense is not None:
        ptcf = struct.pack(">II", PTCF_MAGIC, args.mon_sense)
        image[PTCF_OFFSET : PTCF_OFFSET + len(ptcf)] = ptcf

    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "wb") as fh:
        fh.write(image)

    ratio = 100.0 * len(comp) / len(raw)
    print(
        f"Packed {args.input}: raw={len(raw)} B -> lz4={len(comp)} B ({ratio:.1f}%), "
        f"total={total_payload} / {max_rom} B at 0x{ROM_OFFSET:06X}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
