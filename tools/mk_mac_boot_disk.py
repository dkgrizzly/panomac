#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate Apple Partition Map + HFS test HD and 1.44 MB floppy images for M6."""

import argparse
import os
import struct
import sys


def make_apm_entry(total_entries: int, start: int, count: int, name: str, ptype: str, status: int) -> bytes:
    blk = bytearray(512)
    struct.pack_into(">HHIIII", blk, 0, 0x504D, 0, total_entries, start, count, 0)
    n_bytes = name.encode("ascii")[:31]
    t_bytes = ptype.encode("ascii")[:31]
    blk[16 : 16 + len(n_bytes)] = n_bytes
    blk[48 : 48 + len(t_bytes)] = t_bytes
    struct.pack_into(">III", blk, 80, 0, count, status)
    return bytes(blk)


def main() -> int:
    ap = argparse.ArgumentParser(description="Build M6 Macintosh HD & Floppy test images.")
    ap.add_argument("--bootblock", required=True, help="Flat bootblock binary (<= 1024 bytes)")
    ap.add_argument("--hd-out", required=True, help="Output Apple Partition Map HD image")
    ap.add_argument("--floppy-out", required=True, help="Output 1.44 MB HFS floppy image")
    args = ap.parse_args()

    bb = open(args.bootblock, "rb").read()
    if len(bb) > 1024:
        print(f"ERROR: bootblock {len(bb)} > 1024 bytes", file=sys.stderr)
        return 1

    # ------------------------------------------------------------------
    # 1. Apple Partition Map Hard Drive Image (256 sectors = 128 KB)
    # ------------------------------------------------------------------
    hd_blocks = 256
    hd = bytearray(hd_blocks * 512)

    # LBA 0: Driver Descriptor Map ('ER', 512-byte blocks)
    struct.pack_into(">HHI", hd, 0, 0x4552, 512, hd_blocks)

    # LBA 1: Apple_partition_map
    hd[512:1024] = make_apm_entry(2, 1, 3, "Apple", "Apple_partition_map", 0x33)

    # LBA 2: Apple_HFS partition starting at LBA 4
    hd[1024:1536] = make_apm_entry(2, 4, hd_blocks - 4, "MacHD", "Apple_HFS", 0x73)

    # LBA 4..5: Boot Blocks (1024 bytes)
    hd[4 * 512 : 4 * 512 + len(bb)] = bb

    # LBA 6: Minimal HFS Master Directory Block ('BD' signature)
    struct.pack_into(">HI", hd, 6 * 512, 0x4244, 0)

    # ------------------------------------------------------------------
    # 2. 1.44 MB USB UFI Floppy Image (2880 sectors = 1,474,560 bytes)
    # ------------------------------------------------------------------
    fl_blocks = 2880
    fl = bytearray(fl_blocks * 512)
    struct.pack_into(">HI", fl, 2 * 512, 0x4244, 0)

    os.makedirs(os.path.dirname(os.path.abspath(args.hd_out)), exist_ok=True)
    open(args.hd_out, "wb").write(hd)
    open(args.floppy_out, "wb").write(fl)
    print(f"Generated {args.hd_out} ({len(hd)} B) and {args.floppy_out} ({len(fl)} B)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
