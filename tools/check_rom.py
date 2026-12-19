#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify presence, size, and checksums of build/mac_iici.rom."""

import argparse
import hashlib
import os
import struct
import sys
import zlib

EXPECTED_SIZE = 524288
EXPECTED_MAC_CHECKSUM = 0x368CADFE
EXPECTED_CRC32 = 0x46ADBF74
DEFAULT_ROM = os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
    "build",
    "mac_iici.rom",
)


def check_rom(rom_path: str) -> int:
    if not os.path.isfile(rom_path):
        print(
            f"ERROR: Missing Mac IIci ROM image at {rom_path}.\n"
            f"Please supply {rom_path} ({EXPECTED_SIZE} bytes, "
            f"expected Apple ROM checksum 0x{EXPECTED_MAC_CHECKSUM:08X}, "
            f"expected CRC32 0x{EXPECTED_CRC32:08X}).",
            file=sys.stderr,
        )
        return 1

    with open(rom_path, "rb") as f:
        data = f.read()

    if len(data) != EXPECTED_SIZE:
        print(
            f"ERROR: Invalid ROM size for {rom_path}: "
            f"got {len(data)} bytes, expected {EXPECTED_SIZE} bytes.",
            file=sys.stderr,
        )
        return 1

    stored_sum = struct.unpack(">I", data[:4])[0]
    calc_sum = sum(struct.unpack(f">{len(data[4:]) // 2}H", data[4:])) & 0xFFFFFFFF
    crc = zlib.crc32(data) & 0xFFFFFFFF
    sha256 = hashlib.sha256(data).hexdigest()

    mac_ok = (stored_sum == EXPECTED_MAC_CHECKSUM) and (calc_sum == EXPECTED_MAC_CHECKSUM)
    crc_ok = (crc == EXPECTED_CRC32)

    print(f"ROM found: {rom_path}")
    print(f"  Size:    {len(data)} bytes (OK)")
    print(
        f"  Mac Sum: hdr=0x{stored_sum:08X} calc=0x{calc_sum:08X} "
        f"(expected 0x{EXPECTED_MAC_CHECKSUM:08X}) [{'OK' if mac_ok else 'MISMATCH'}]"
    )
    print(
        f"  CRC32:   0x{crc:08X} "
        f"(expected 0x{EXPECTED_CRC32:08X}) [{'OK' if crc_ok else 'MISMATCH'}]"
    )
    print(f"  SHA256:  {sha256}")

    if not mac_ok or not crc_ok:
        print(
            "WARNING: ROM checksum/CRC32 does not match expected standard Mac IIci ROM "
            f"(Apple Sum 0x{EXPECTED_MAC_CHECKSUM:08X}, CRC32 0x{EXPECTED_CRC32:08X}); "
            "continuing with user-supplied ROM.",
            file=sys.stderr,
        )

    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Check Mac IIci ROM presence and checksums.")
    parser.add_argument(
        "rom",
        nargs="?",
        default=None,
        help="Path to Mac IIci ROM image (default: build/mac_iici.rom)",
    )
    parser.add_argument(
        "--rom",
        dest="rom_flag",
        default=None,
        help="Path to Mac IIci ROM image (default: build/mac_iici.rom)",
    )
    args = parser.parse_args()
    rom_path = args.rom_flag or args.rom or DEFAULT_ROM
    return check_rom(rom_path)


if __name__ == "__main__":
    sys.exit(main())
