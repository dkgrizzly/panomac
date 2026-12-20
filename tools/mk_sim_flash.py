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
PTCF_MAGIC = 0x50544346  # "PTCF"
ROM_OFFSET = 0x090000
PTCF_OFFSET = 0x0FA000
FLASH_SIZE = 1024 * 1024
MAX_REGION = PTCF_OFFSET - ROM_OFFSET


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
    ap.add_argument("--mon-sense", type=int, choices=[2, 6], default=None,
                    help="Optional Apple monitor sense (2=512x384@1024x768, 6=640x480) written to PTCF at 0x0FA000")
    args = ap.parse_args()

    with open(args.input, "rb") as fh:
        raw = fh.read()

    if len(raw) == 0 or (len(raw) % 4) != 0:
        print(f"ERROR: input size {len(raw)} must be non-zero multiple of 4 bytes", file=sys.stderr)
        return 1

    comp = lz4_compress_block(raw)
    hdr = struct.pack(">IIII", PMRM_MAGIC, len(raw), len(comp), word_sum_be(raw))
    total_payload = len(hdr) + len(comp)

    if total_payload > MAX_REGION:
        print(
            f"ERROR: compressed ROM {total_payload} B exceeds 1 MB flash slot ({MAX_REGION} B)",
            file=sys.stderr,
        )
        return 1

    image = bytearray(b"\xFF" * FLASH_SIZE)
    image[ROM_OFFSET : ROM_OFFSET + len(hdr)] = hdr
    image[ROM_OFFSET + len(hdr) : ROM_OFFSET + total_payload] = comp
    if args.mon_sense is not None:
        ptcf = struct.pack(">II", PTCF_MAGIC, args.mon_sense)
        image[PTCF_OFFSET : PTCF_OFFSET + len(ptcf)] = ptcf

    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "wb") as fh:
        fh.write(image)

    ratio = 100.0 * len(comp) / len(raw)
    print(
        f"Packed {args.input}: raw={len(raw)} B -> lz4={len(comp)} B ({ratio:.1f}%), "
        f"total={total_payload} / {MAX_REGION} B at 0x{ROM_OFFSET:06X}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
