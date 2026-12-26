#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Package PanoMac Control Panel ('cdev') and Standalone App ('APPL') into MacBinary II and a 1.44 MB HFS floppy."""

import argparse
import os
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pnm2icn import pnm_to_icn, pnm_to_icl4, pnm_to_icl8  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_CDEV_ICON_BASE = os.path.join(ROOT, "fw", "icons", "panomac_cdev")
DEFAULT_APP_ICON_BASE = os.path.join(ROOT, "fw", "icons", "panomac_app")
DEFAULT_INIT_ICON_BASE = os.path.join(ROOT, "fw", "icons", "panoram_init")
DEFAULT_MATH_ICON_BASE = os.path.join(ROOT, "fw", "icons", "panomath_cdev")
DEFAULT_FAST_CDEV_ICON_BASE = os.path.join(ROOT, "fw", "icons", "panofast_cdev")
DEFAULT_FAST_INIT_ICON_BASE = os.path.join(ROOT, "fw", "icons", "panofast_init")

CDEV_CREATOR = b"PnMc"
CDEV_TYPE = b"cdev"
CDEV_NAME = b"PanoMac"

APP_CREATOR = b"PnMa"
APP_TYPE = b"APPL"
APP_NAME = b"PanoMac App"

INIT_CREATOR = b"PnRm"
INIT_TYPE = b"INIT"
INIT_NAME = b"PanoRAM"

MATH_CREATOR = b"PMTH"
MATH_TYPE = b"cdev"
MATH_NAME = b"PanoMath"

FAST_CREATOR = b"PNFS"
FAST_TYPE = b"cdev"
FAST_NAME = b"PanoFast"

VOL_NAME = b"PanoMac Tools"
MAC_EPOCH_STAMP = 0xA8000000

BINHEX_ALPHABET = "!\"#$%&'()*+,-012345689@ABCDEFGHIJKLMNPQRSTUVXYZ[`abcdefhijklmpqr"
_BINHEX_REV = {ch: idx for idx, ch in enumerate(BINHEX_ALPHABET)}


def crc16_ccitt(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if (crc & 0x8000) else (crc << 1)
            crc &= 0xFFFF
    return crc


def pstr(b: bytes) -> bytes:
    return bytes([len(b)]) + b


def detect_git_rev(repo_dir: str = ROOT) -> str:
    """Return short git tag/commit (with -dirty if modified) or 'nogit'."""
    try:
        out = subprocess.check_output(
            ["git", "-C", repo_dir, "describe", "--tags", "--always", "--dirty"],
            stderr=subprocess.DEVNULL,
            timeout=5,
        )
        rev = out.decode("ascii", errors="ignore").strip()
        return rev[:40] if rev else "nogit"
    except Exception:
        return "nogit"


def _format_version(git_rev: str) -> str:
    return f"1.0 ({git_rev})" if git_rev else "1.0"


def build_ditl(x_offset: int = 0) -> bytes:
    """Build Classic Mac DITL for PanoMac UI items 1..14 (Display, PRAM, RAM Disk, QD Accel, HW Cursor)."""
    items = [
        ((4, 98 + x_offset, 17, 312 + x_offset), 0x88, b"PanoMac Display & PRAM"),
        ((18, 98 + x_offset, 31, 240 + x_offset), 0x88, b"Monitor Resolution:"),
        ((32, 98 + x_offset, 82, 312 + x_offset), 0x00, b""),
        ((84, 98 + x_offset, 98, 312 + x_offset), 0x88, b"Status"),
        ((100, 98 + x_offset, 118, 198 + x_offset), 0x04, b"Save PRAM"),
        ((100, 210 + x_offset, 118, 312 + x_offset), 0x04, b"Restart Now"),
        ((140, 98 + x_offset, 154, 312 + x_offset), 0x88, b"RAM Disk:"),
        ((156, 98 + x_offset, 175, 164 + x_offset), 0x04, b"Mount"),
        ((156, 172 + x_offset, 175, 238 + x_offset), 0x04, b"Erase"),
        ((156, 246 + x_offset, 175, 312 + x_offset), 0x04, b"Reload"),
        ((178, 98 + x_offset, 194, 312 + x_offset), 0x88, b"Changes apply on Restart."),
        ((121, 98 + x_offset, 137, 166 + x_offset), 0x05, b"QD Accel"),
        ((121, 246 + x_offset, 137, 312 + x_offset), 0x05, b"Debug"),
        ((121, 168 + x_offset, 137, 244 + x_offset), 0x05, b"HW Cursor"),
    ]
    out = bytearray(struct.pack(">H", len(items) - 1))
    for rect, kind, text in items:
        out.extend(struct.pack(">IhhhhBB", 0, *rect, kind, len(text)))
        out.extend(text)
        if len(text) & 1:
            out.append(0)
    return bytes(out)


def build_menu(menu_id: int, title: bytes, items: list[tuple[bytes, int]]) -> bytes:
    """Build Classic Mac MENU resource; '-' items are automatically disabled."""
    enable_flags = 0xFFFFFFFF
    body = bytearray()
    for idx, (text, key_eq) in enumerate(items, start=1):
        if text == b"-":
            enable_flags &= ~(1 << idx)
        body.extend(pstr(text))
        body.extend(struct.pack(">BBBB", 0, key_eq & 0xFF, 0, 0))
    body.append(0)
    hdr = struct.pack(">hhhhhI", menu_id, 0, 0, 0, 0, enable_flags)
    return hdr + pstr(title) + bytes(body)


def assemble_rsrc_fork(resources: list[tuple[bytes, int, int, bytes]]) -> bytes:
    """Pack deterministic Classic Mac Resource Fork from (type, id, attrs, payload) tuples."""
    by_type: dict[bytes, list[tuple[int, int, bytes]]] = {}
    for rtype, rid, attrs, payload in resources:
        by_type.setdefault(rtype, []).append((rid, attrs, payload))

    data_sec = bytearray()
    data_offsets: list[int] = []
    for rtype in by_type:
        for _, _, payload in by_type[rtype]:
            data_offsets.append(len(data_sec))
            data_sec.extend(struct.pack(">I", len(payload)))
            data_sec.extend(payload)

    data_off = 256
    map_off = data_off + len(data_sec)
    type_list_off = 28
    ref_cursor = 2 + 8 * len(by_type)
    type_list = bytearray(struct.pack(">H", len(by_type) - 1))
    ref_list = bytearray()

    flat_idx = 0
    for rtype, entries in by_type.items():
        type_list.extend(struct.pack(">4sHH", rtype, len(entries) - 1, ref_cursor))
        for rid, attrs, _ in entries:
            doff = data_offsets[flat_idx]
            flat_idx += 1
            ref_list.extend(struct.pack(">hH", rid, 0xFFFF))
            ref_list.append(attrs)
            ref_list.extend(doff.to_bytes(3, "big"))
            ref_list.extend(struct.pack(">I", 0))
            ref_cursor += 12

    name_list_off = type_list_off + len(type_list) + len(ref_list)
    map_hdr = bytearray(28)
    struct.pack_into(">IIII", map_hdr, 0, data_off, map_off, len(data_sec), 0)
    struct.pack_into(">HH", map_hdr, 24, type_list_off, name_list_off)

    rmap = bytearray(bytes(map_hdr) + bytes(type_list) + bytes(ref_list))
    hdr = bytearray(256)
    struct.pack_into(">IIII", hdr, 0, data_off, map_off, len(data_sec), len(rmap))
    struct.pack_into(">IIII", rmap, 0, data_off, map_off, len(data_sec), len(rmap))
    return bytes(hdr) + bytes(data_sec) + bytes(rmap)


def build_cdev_rsrc_fork(cdev_code: bytes, icon_base: str = DEFAULT_CDEV_ICON_BASE, git_rev: str = "") -> bytes:
    """Assemble Classic Mac Resource Fork for PanoMac Control Panel ('cdev')."""
    nrct = struct.pack(">Hhhhh", 1, -1, 87, 199, 322)
    mach = struct.pack(">HH", 0x0000, 0xFFFF)  # open on all Macs; cdev shows "PanoMac not detected." if absent
    fref = struct.pack(">4sH", CDEV_TYPE, 0) + b"\x00"
    bndl = struct.pack(">4sHH4sHHh4sHHh", CDEV_CREATOR, 0, 1, b"ICN#", 0, 0, -4064, b"FREF", 0, 0, -4064)
    ver_b = _format_version(git_rev).encode("ascii")
    owner = pstr(b"PanoMac " + ver_b)
    vers = struct.pack(">BBBBH", 0x01, 0x00, 0x80, 0x00, 0x0000) + pstr(ver_b) + pstr(b"PanoMac " + ver_b + b" Control Panel")

    return assemble_rsrc_fork([
        (b"cdev", -4064, 0x00, cdev_code),
        (b"DITL", -4064, 0x00, build_ditl(0)),
        (b"nrct", -4064, 0x00, nrct),
        (b"mach", -4064, 0x00, mach),
        (b"ICN#", -4064, 0x20, pnm_to_icn(icon_base + "_icn1.pnm")),
        (b"icl4", -4064, 0x20, pnm_to_icl4(icon_base + "_icn4.pnm")),
        (b"icl8", -4064, 0x20, pnm_to_icl8(icon_base + "_icn8.pnm")),
        (b"FREF", -4064, 0x00, fref),
        (b"BNDL", -4064, 0x00, bndl),
        (CDEV_CREATOR, 0, 0x00, owner),
        (b"vers", 1, 0x00, vers),
    ])


def build_app_rsrc_fork(app_code: bytes, icon_base: str = DEFAULT_APP_ICON_BASE, git_rev: str = "") -> bytes:
    """Assemble Classic Mac Resource Fork for standalone System 7+ PanoMac App ('APPL')."""
    code0 = struct.pack(">IIIIHHHH", 40, 256, 8, 32, 0x0000, 0x3F3C, 0x0001, 0xA9F0)
    code1 = struct.pack(">HH", 0, 1) + app_code
    size_r = struct.pack(">HII", 0x0880, 131072, 65536)  # doesActivateOnFGSwitch | is32BitCompatible

    dlog = struct.pack(">hhhhhBBBBih", 60, 120, 260, 360, 4, 1, 0, 1, 0, 0, 128) + pstr(b"PanoMac")
    alrt = struct.pack(">hhhhhH", 80, 110, 200, 370, 129, 0x5555)
    ver_b = _format_version(git_rev).encode("ascii")
    about_text = b"PanoMac " + ver_b + b"\rPanologic G1 Display & PRAM Utility\rGPL-3.0-or-later"
    ditl_about = bytearray(struct.pack(">H", 1))
    ditl_about.extend(struct.pack(">IhhhhBB", 0, 88, 180, 108, 244, 0x04, 2) + b"OK")
    ditl_about.extend(struct.pack(">IhhhhBB", 0, 12, 16, 76, 244, 0x88, len(about_text)) + about_text)
    if len(about_text) & 1:
        ditl_about.append(0)

    mbar = struct.pack(">HHH", 2, 128, 129)
    menu_apple = build_menu(128, b"\x14", [(b"About PanoMac...", 0), (b"-", 0)])
    menu_file = build_menu(129, b"File", [(b"Close", ord("W")), (b"-", 0), (b"Quit", ord("Q"))])

    fref = struct.pack(">4sH", APP_TYPE, 0) + b"\x00"
    bndl = struct.pack(">4sHH4sHHh4sHHh", APP_CREATOR, 0, 1, b"ICN#", 0, 0, 128, b"FREF", 0, 0, 128)
    owner = pstr(b"PanoMac App " + ver_b)
    vers = struct.pack(">BBBBH", 0x01, 0x00, 0x80, 0x00, 0x0000) + pstr(ver_b) + pstr(b"PanoMac App " + ver_b)

    return assemble_rsrc_fork([
        (b"CODE", 0, 0x00, code0),
        (b"CODE", 1, 0x00, code1),
        (b"SIZE", -1, 0x00, size_r),
        (b"DLOG", 128, 0x00, dlog),
        (b"DITL", 128, 0x00, build_ditl(-85)),
        (b"ALRT", 129, 0x00, alrt),
        (b"DITL", 129, 0x00, bytes(ditl_about)),
        (b"MBAR", 128, 0x00, mbar),
        (b"MENU", 128, 0x00, menu_apple),
        (b"MENU", 129, 0x00, menu_file),
        (b"ICN#", 128, 0x20, pnm_to_icn(icon_base + "_icn1.pnm")),
        (b"icl4", 128, 0x20, pnm_to_icl4(icon_base + "_icn4.pnm")),
        (b"icl8", 128, 0x20, pnm_to_icl8(icon_base + "_icn8.pnm")),
        (b"FREF", 128, 0x00, fref),
        (b"BNDL", 128, 0x00, bndl),
        (APP_CREATOR, 0, 0x00, owner),
        (b"vers", 1, 0x00, vers),
    ])


def build_init_rsrc_fork(init_code: bytes, icon_base: str = DEFAULT_INIT_ICON_BASE, git_rev: str = "") -> bytes:
    """Assemble Classic Mac Resource Fork for PanoRAM System Extension ('INIT')."""
    fref = struct.pack(">4sH", INIT_TYPE, 0) + b"\x00"
    bndl = struct.pack(">4sHH4sHHh4sHHh", INIT_CREATOR, 0, 1, b"ICN#", 0, 0, 128, b"FREF", 0, 0, 128)
    ver_b = _format_version(git_rev).encode("ascii")
    owner = pstr(b"PanoRAM " + ver_b)
    vers = struct.pack(">BBBBH", 0x01, 0x00, 0x80, 0x00, 0x0000) + pstr(ver_b) + pstr(b"PanoRAM " + ver_b + b" 4MB RAM Disk INIT")
    return assemble_rsrc_fork([
        (b"INIT", 128, 0x20, init_code),
        (b"ICN#", 128, 0x20, pnm_to_icn(icon_base + "_icn1.pnm")),
        (b"icl4", 128, 0x20, pnm_to_icl4(icon_base + "_icn4.pnm")),
        (b"icl8", 128, 0x20, pnm_to_icl8(icon_base + "_icn8.pnm")),
        (b"FREF", 128, 0x00, fref),
        (b"BNDL", 128, 0x00, bndl),
        (INIT_CREATOR, 0, 0x00, owner),
        (b"vers", 1, 0x00, vers),
    ])


def build_panomath_ditl() -> bytes:
    """Build Classic Mac DITL (-4064) for PanoMath SANE Accelerator Control Panel items 1..9."""
    items = [
        ((4, 98, 19, 312), 0x88, b"PanoMath SANE Accelerator"),
        ((24, 98, 40, 250), 0x05, b"Enable PanoMath"),
        ((44, 98, 59, 312), 0x88, b"FPU HW: Checking..."),
        ((64, 98, 79, 312), 0x88, b"FP68K: 0"),
        ((82, 98, 97, 312), 0x88, b"Elems68K: 0   ROM: 0"),
        ((106, 98, 126, 200), 0x04, b"Reset Stats"),
        ((106, 208, 126, 312), 0x04, b"Self-Test"),
        ((134, 98, 150, 312), 0x88, b"Ready."),
        ((174, 98, 190, 312), 0x88, b""),
    ]
    out = bytearray(struct.pack(">H", len(items) - 1))
    for rect, kind, text in items:
        out.extend(struct.pack(">IhhhhBB", 0, *rect, kind, len(text)))
        out.extend(text)
        if len(text) & 1:
            out.append(0)
    return bytes(out)


def build_panomath_rsrc_fork(
    cdev_code: bytes,
    init_code: bytes,
    engine_code: bytes,
    icon_base: str = DEFAULT_MATH_ICON_BASE,
    git_rev: str = "",
) -> bytes:
    """Assemble Classic Mac Resource Fork for PanoMath SANE Accelerator ('cdev' + 'INIT')."""
    nrct = struct.pack(">Hhhhh", 1, -1, 87, 199, 322)
    mach = struct.pack(">HH", 0x0000, 0xFFFF)
    fref = struct.pack(">4sH", MATH_TYPE, 0) + b"\x00"
    bndl = struct.pack(">4sHH4sHHh4sHHh", MATH_CREATOR, 0, 1, b"ICN#", 0, 0, -4064, b"FREF", 0, 0, -4064)
    ver_b = _format_version(git_rev).encode("ascii")
    owner = pstr(b"PanoMath " + ver_b)
    vers = struct.pack(">BBBBH", 0x01, 0x00, 0x80, 0x00, 0x0000) + pstr(ver_b) + pstr(b"PanoMath " + ver_b + b" SANE Accelerator")
    pref = struct.pack(">H", 1)
    sysz = struct.pack(">I", 65536)

    return assemble_rsrc_fork([
        (b"cdev", -4064, 0x00, cdev_code),
        (b"DITL", -4064, 0x00, build_panomath_ditl()),
        (b"nrct", -4064, 0x00, nrct),
        (b"mach", -4064, 0x00, mach),
        (b"INIT", 128, 0x20, init_code),
        (MATH_CREATOR, 128, 0x00, pref),
        (MATH_CREATOR, 129, 0x20, engine_code),
        (b"sysz", 0, 0x00, sysz),
        (b"ICN#", -4064, 0x20, pnm_to_icn(icon_base + "_icn1.pnm")),
        (b"icl4", -4064, 0x20, pnm_to_icl4(icon_base + "_icn4.pnm")),
        (b"icl8", -4064, 0x20, pnm_to_icl8(icon_base + "_icn8.pnm")),
        (b"FREF", -4064, 0x00, fref),
        (b"BNDL", -4064, 0x00, bndl),
        (MATH_CREATOR, 0, 0x00, owner),
        (b"vers", 1, 0x00, vers),
    ])


def build_panofast_ditl() -> bytes:
    """Build Classic Mac DITL (-4064) for PanoFast I/O Accelerator Control Panel items 1..10."""
    items = [
        ((4, 98, 19, 312), 0x88, b"PanoFast I/O Accelerator"),
        ((24, 98, 40, 290), 0x05, b"Fast 68020 _BlockMove"),
        ((42, 98, 58, 320), 0x05, b"Coalesce Copy WaitNextEvent"),
        ((64, 98, 79, 312), 0x88, b"Status: Checking..."),
        ((82, 98, 97, 312), 0x88, b"BlockMove: 0"),
        ((98, 98, 113, 312), 0x88, b"WNE Saved: 0"),
        ((120, 98, 140, 200), 0x04, b"Reset Stats"),
        ((120, 208, 140, 312), 0x04, b"Self-Test"),
        ((148, 98, 164, 312), 0x88, b"Ready."),
        ((174, 98, 190, 312), 0x88, b""),
    ]
    out = bytearray(struct.pack(">H", len(items) - 1))
    for rect, kind, text in items:
        out.extend(struct.pack(">IhhhhBB", 0, *rect, kind, len(text)))
        out.extend(text)
        if len(text) & 1:
            out.append(0)
    return bytes(out)


def build_panofast_rsrc_fork(
    cdev_code: bytes,
    init_code: bytes,
    engine_code: bytes,
    cdev_icon_base: str = DEFAULT_FAST_CDEV_ICON_BASE,
    init_icon_base: str = DEFAULT_FAST_INIT_ICON_BASE,
    git_rev: str = "",
) -> bytes:
    """Assemble Classic Mac Resource Fork for PanoFast ('cdev' slider icon -4064, 'INIT' puzzle icon 128)."""
    nrct = struct.pack(">Hhhhh", 1, -1, 87, 199, 322)
    mach = struct.pack(">HH", 0x0000, 0xFFFF)
    fref = struct.pack(">4sH", FAST_TYPE, 0) + b"\x00"
    bndl = struct.pack(">4sHH4sHHh4sHHh", FAST_CREATOR, 0, 1, b"ICN#", 0, 0, -4064, b"FREF", 0, 0, -4064)
    ver_b = _format_version(git_rev).encode("ascii")
    owner = pstr(b"PanoFast " + ver_b)
    vers = struct.pack(">BBBBH", 0x01, 0x00, 0x80, 0x00, 0x0000) + pstr(ver_b) + pstr(b"PanoFast " + ver_b + b" I/O Accelerator")
    pref = struct.pack(">BB", 1, 1)
    sysz = struct.pack(">I", 32768)

    return assemble_rsrc_fork([
        (b"cdev", -4064, 0x00, cdev_code),
        (b"DITL", -4064, 0x00, build_panofast_ditl()),
        (b"nrct", -4064, 0x00, nrct),
        (b"mach", -4064, 0x00, mach),
        (b"INIT", 128, 0x20, init_code),
        (FAST_CREATOR, 128, 0x00, pref),
        (FAST_CREATOR, 129, 0x20, engine_code),
        (b"sysz", 0, 0x00, sysz),
        (b"ICN#", -4064, 0x20, pnm_to_icn(cdev_icon_base + "_icn1.pnm")),
        (b"icl4", -4064, 0x20, pnm_to_icl4(cdev_icon_base + "_icn4.pnm")),
        (b"icl8", -4064, 0x20, pnm_to_icl8(cdev_icon_base + "_icn8.pnm")),
        (b"ICN#", 128, 0x20, pnm_to_icn(init_icon_base + "_icn1.pnm")),
        (b"icl4", 128, 0x20, pnm_to_icl4(init_icon_base + "_icn4.pnm")),
        (b"icl8", 128, 0x20, pnm_to_icl8(init_icon_base + "_icn8.pnm")),
        (b"FREF", -4064, 0x00, fref),
        (b"BNDL", -4064, 0x00, bndl),
        (FAST_CREATOR, 0, 0x00, owner),
        (b"vers", 1, 0x00, vers),
    ])


def build_macbinary2(file_name: bytes, file_type: bytes, creator: bytes, rsrc_fork: bytes) -> bytes:
    hdr = bytearray(128)
    hdr[0] = 0
    hdr[1] = len(file_name)
    hdr[2 : 2 + len(file_name)] = file_name
    hdr[65:69] = file_type
    hdr[69:73] = creator
    hdr[73] = 0x20  # hasBundle
    struct.pack_into(">II", hdr, 83, 0, len(rsrc_fork))
    struct.pack_into(">II", hdr, 91, MAC_EPOCH_STAMP, MAC_EPOCH_STAMP)
    hdr[122] = 129
    hdr[123] = 129
    struct.pack_into(">H", hdr, 124, crc16_ccitt(bytes(hdr[:124])))
    pad = (-len(rsrc_fork)) % 128
    return bytes(hdr) + rsrc_fork + (b"\x00" * pad)


def _binhex_rle_encode(data: bytes) -> bytes:
    """Apply BinHex 4.0 byte-level RLE (0x90 marker) to data."""
    out = bytearray()
    i = 0
    n = len(data)
    while i < n:
        b = data[i]
        run = 1
        while i + run < n and data[i + run] == b and run < 255:
            run += 1
        if run >= 3:
            if b == 0x90:
                out.extend((0x90, 0x00, 0x90, run))
            else:
                out.extend((b, 0x90, run))
        else:
            for _ in range(run):
                if b == 0x90:
                    out.extend((0x90, 0x00))
                else:
                    out.append(b)
        i += run
    return bytes(out)


def _binhex_rle_decode(data: bytes) -> bytes:
    """Decode BinHex 4.0 0x90-escaped RLE byte stream."""
    out = bytearray()
    i = 0
    n = len(data)
    while i < n:
        b = data[i]
        i += 1
        if b != 0x90:
            out.append(b)
        else:
            if i >= n:
                raise ValueError("Truncated BinHex RLE escape")
            cnt = data[i]
            i += 1
            if cnt == 0:
                out.append(0x90)
            else:
                if not out:
                    raise ValueError("BinHex RLE repeat at start of stream")
                prev = out[-1]
                out.extend(bytes([prev]) * (cnt - 1))
    return bytes(out)


def build_binhex4(
    file_name: bytes,
    file_type: bytes,
    creator: bytes,
    rsrc_fork: bytes,
    data_fork: bytes = b"",
    finder_flags: int = 0x2000,
) -> bytes:
    """Encode Classic Mac forks and metadata as a standard BinHex 4.0 (.hqx) file."""
    hdr = (
        bytes([len(file_name)])
        + file_name
        + b"\x00"
        + file_type
        + creator
        + struct.pack(">HII", finder_flags, len(data_fork), len(rsrc_fork))
    )
    raw = (
        hdr
        + struct.pack(">H", crc16_ccitt(hdr))
        + data_fork
        + struct.pack(">H", crc16_ccitt(data_fork))
        + rsrc_fork
        + struct.pack(">H", crc16_ccitt(rsrc_fork))
    )
    rle = _binhex_rle_encode(raw)

    chars = [":"]
    bits = 0
    nbits = 0
    for b in rle:
        bits = (bits << 8) | b
        nbits += 8
        while nbits >= 6:
            nbits -= 6
            chars.append(BINHEX_ALPHABET[(bits >> nbits) & 0x3F])
    if nbits:
        chars.append(BINHEX_ALPHABET[(bits << (6 - nbits)) & 0x3F])
    chars.append(":")

    body = "".join(chars)
    lines = ["(This file must be converted with BinHex 4.0)", ""]
    for off in range(0, len(body), 64):
        lines.append(body[off : off + 64])
    return ("\n".join(lines) + "\n").encode("ascii")


def parse_binhex4(hqx_bytes: bytes) -> tuple[bytes, bytes, bytes, int, bytes, bytes]:
    """Decode and CRC-verify a BinHex 4.0 stream into (name, type, creator, flags, data, rsrc)."""
    text = hqx_bytes.decode("ascii")
    start = text.find(":")
    end = text.rfind(":")
    if start < 0 or end <= start:
        raise ValueError("Missing BinHex ':' delimiters")
    payload_chars = [ch for ch in text[start + 1 : end] if not ch.isspace()]

    raw_rle = bytearray()
    bits = 0
    nbits = 0
    for ch in payload_chars:
        if ch not in _BINHEX_REV:
            raise ValueError(f"Invalid BinHex character {ch!r}")
        bits = (bits << 6) | _BINHEX_REV[ch]
        nbits += 6
        if nbits >= 8:
            nbits -= 8
            raw_rle.append((bits >> nbits) & 0xFF)
    raw = _binhex_rle_decode(bytes(raw_rle))

    nlen = raw[0]
    hdr_len = 1 + nlen + 1 + 4 + 4 + 2 + 4 + 4
    if len(raw) < hdr_len + 6:
        raise ValueError("Truncated BinHex stream")
    hdr = raw[:hdr_len]
    hdr_crc = struct.unpack_from(">H", raw, hdr_len)[0]
    if hdr_crc != crc16_ccitt(hdr):
        raise ValueError(f"BinHex header CRC mismatch: {hdr_crc:#06x} != {crc16_ccitt(hdr):#06x}")

    pos = 1 + nlen
    file_name = raw[1:pos]
    pos += 1  # version byte
    file_type = raw[pos : pos + 4]
    creator = raw[pos + 4 : pos + 8]
    finder_flags, data_len, rsrc_len = struct.unpack_from(">HII", raw, pos + 8)

    d_start = hdr_len + 2
    d_end = d_start + data_len
    data_fork = raw[d_start:d_end]
    d_crc = struct.unpack_from(">H", raw, d_end)[0]
    if d_crc != crc16_ccitt(data_fork):
        raise ValueError("BinHex data fork CRC mismatch")

    r_start = d_end + 2
    r_end = r_start + rsrc_len
    rsrc_fork = raw[r_start:r_end]
    r_crc = struct.unpack_from(">H", raw, r_end)[0]
    if r_crc != crc16_ccitt(rsrc_fork):
        raise ValueError("BinHex resource fork CRC mismatch")

    return file_name, file_type, creator, finder_flags, data_fork, rsrc_fork


def build_btree_node(kind: int, height: int, records: list[bytes], fwd: int = 0, bwd: int = 0) -> bytes:
    node = bytearray(512)
    struct.pack_into(">IIBBH", node, 0, fwd, bwd, kind & 0xFF, height & 0xFF, len(records))
    pos = 14
    offsets = [pos]
    for rec in records:
        if pos + len(rec) > 512 - 2 * (len(records) + 1):
            raise ValueError("B-tree node overflow")
        node[pos : pos + len(rec)] = rec
        pos += len(rec)
        offsets.append(pos)
    for i, off in enumerate(offsets):
        struct.pack_into(">H", node, 512 - 2 * (i + 1), off)
    return bytes(node)


def build_bth_record(depth: int, root: int, nrecs: int, fnode: int, lnode: int,
                     key_len: int, nnodes: int, free_nodes: int) -> bytes:
    bth = bytearray(106)
    struct.pack_into(">HIIIIHHII", bth, 0,
                     depth, root, nrecs, fnode, lnode,
                     512, key_len, nnodes, free_nodes)
    return bytes(bth)


def build_hfs_floppy(cdev_rsrc: bytes, app_rsrc: bytes | None = None, init_rsrc: bytes | None = None) -> bytes:
    """Create a 1.44 MB HFS floppy image with PanoMac Control Panel, PanoMac App, and PanoRAM INIT."""
    total_sectors = 2880
    alblk_size = 1024
    alblk_start = 4
    num_alblks = (total_sectors - 4 - 2) // 2  # 1437 allocation blocks
    xt_alblks = 4   # 4 KB Extents B-Tree (8 nodes)
    ct_alblks = 8 if init_rsrc is not None else 4  # 8 KB when using 2-level Catalog B-Tree

    cdev_start = xt_alblks + ct_alblks
    cdev_alblks = (len(cdev_rsrc) + alblk_size - 1) // alblk_size
    used_alblks = cdev_start + cdev_alblks

    if app_rsrc is not None:
        app_start = used_alblks
        app_alblks = (len(app_rsrc) + alblk_size - 1) // alblk_size
        used_alblks += app_alblks
    else:
        app_start = 0
        app_alblks = 0

    if init_rsrc is not None:
        init_start = used_alblks
        init_alblks = (len(init_rsrc) + alblk_size - 1) // alblk_size
        used_alblks += init_alblks
    else:
        init_start = 0
        init_alblks = 0

    img = bytearray(total_sectors * 512)

    xt_bth = build_bth_record(0, 0, 0, 0, 0, 7, 8, 7)
    xt_map = bytearray(256)
    xt_map[0] = 0x80
    xt_n0 = build_btree_node(0x01, 0, [xt_bth, bytes(128), bytes(xt_map)])
    xt_off = (alblk_start + 0) * 512
    img[xt_off : xt_off + 512] = xt_n0

    def cat_key(par_id: int, name: bytes) -> bytes:
        raw = struct.pack(">BBIB", 6 + len(name), 0, par_id, len(name)) + name
        if len(raw) & 1:
            raw += b"\x00"
        return raw

    def idx_rec(par_id: int, name: bytes, child_node: int) -> bytes:
        slot = bytearray(38)
        slot[0] = 6 + len(name)
        struct.pack_into(">IB", slot, 2, par_id, len(name))
        slot[7 : 7 + len(name)] = name
        return bytes(slot) + struct.pack(">I", child_node)

    def file_rec(cnid: int, name: bytes, ftype: bytes, creator: bytes, start_blk: int,
                 rsrc_bytes: int, rsrc_blks: int) -> bytes:
        frec = bytearray(102)
        frec[0] = 2  # cdrType = file
        frec[4:8] = ftype
        frec[8:12] = creator
        struct.pack_into(">H", frec, 12, 0x2000)  # kHasBundle
        struct.pack_into(">I", frec, 20, cnid)
        struct.pack_into(">HII", frec, 34, start_blk, rsrc_bytes, rsrc_blks * alblk_size)
        struct.pack_into(">II", frec, 44, MAC_EPOCH_STAMP, MAC_EPOCH_STAMP)
        struct.pack_into(">HH", frec, 86, start_blk, rsrc_blks)
        return cat_key(2, name) + bytes(frec)

    def thread_rec(cnid: int, par_id: int, name: bytes, cdr_type: int) -> bytes:
        thd = bytearray(46)
        thd[0] = cdr_type
        struct.pack_into(">IB", thd, 10, par_id, len(name))
        thd[15 : 15 + len(name)] = name
        return cat_key(cnid, b"") + bytes(thd)

    cat_recs = [
        thread_rec(2, 1, VOL_NAME, 3),
        file_rec(16, CDEV_NAME, CDEV_TYPE, CDEV_CREATOR, cdev_start, len(cdev_rsrc), cdev_alblks),
    ]
    nxt_cnid = 17
    file_cnt = 1
    if app_rsrc is not None:
        cat_recs.append(file_rec(nxt_cnid, APP_NAME, APP_TYPE, APP_CREATOR, app_start, len(app_rsrc), app_alblks))
        app_cnid = nxt_cnid
        nxt_cnid += 1
        file_cnt += 1
    else:
        app_cnid = 0
    if init_rsrc is not None:
        cat_recs.append(file_rec(nxt_cnid, INIT_NAME, INIT_TYPE, INIT_CREATOR, init_start, len(init_rsrc), init_alblks))
        init_cnid = nxt_cnid
        nxt_cnid += 1
        file_cnt += 1
    else:
        init_cnid = 0

    cat_recs.append(thread_rec(16, 2, CDEV_NAME, 4))
    if app_cnid:
        cat_recs.append(thread_rec(app_cnid, 2, APP_NAME, 4))
    if init_cnid:
        cat_recs.append(thread_rec(init_cnid, 2, INIT_NAME, 4))

    ct_off = (alblk_start + xt_alblks * 2) * 512
    if init_rsrc is None:
        ct_bth = build_bth_record(1, 1, len(cat_recs), 1, 1, 37, ct_alblks * 2, ct_alblks * 2 - 2)
        ct_map = bytearray(256)
        ct_map[0] = 0xC0
        ct_n0 = build_btree_node(0x01, 0, [ct_bth, bytes(128), bytes(ct_map)])
        ct_n1 = build_btree_node(0xFF, 1, cat_recs)
        img[ct_off : ct_off + 512] = ct_n0
        img[ct_off + 512 : ct_off + 1024] = ct_n1
    else:
        leaf1_recs = cat_recs[: 1 + (2 if app_rsrc is not None else 1)]
        leaf2_recs = cat_recs[len(leaf1_recs) :]
        ct_nnodes = ct_alblks * 2
        ct_bth = build_bth_record(2, 1, len(cat_recs), 2, 3, 37, ct_nnodes, ct_nnodes - 4)
        ct_map = bytearray(256)
        ct_map[0] = 0xF0
        ct_n0 = build_btree_node(0x01, 0, [ct_bth, bytes(128), bytes(ct_map)])
        ct_n1 = build_btree_node(0x00, 2, [idx_rec(2, b"", 2), idx_rec(2, INIT_NAME, 3)])
        ct_n2 = build_btree_node(0xFF, 1, leaf1_recs, fwd=3, bwd=0)
        ct_n3 = build_btree_node(0xFF, 1, leaf2_recs, fwd=0, bwd=2)
        img[ct_off : ct_off + 512] = ct_n0
        img[ct_off + 512 : ct_off + 1024] = ct_n1
        img[ct_off + 1024 : ct_off + 1536] = ct_n2
        img[ct_off + 1536 : ct_off + 2048] = ct_n3

    cdev_off = (alblk_start + cdev_start * 2) * 512
    img[cdev_off : cdev_off + len(cdev_rsrc)] = cdev_rsrc
    if app_rsrc is not None:
        app_off = (alblk_start + app_start * 2) * 512
        img[app_off : app_off + len(app_rsrc)] = app_rsrc
    if init_rsrc is not None:
        init_off = (alblk_start + init_start * 2) * 512
        img[init_off : init_off + len(init_rsrc)] = init_rsrc

    vbm_off = 3 * 512
    for blk in range(used_alblks):
        img[vbm_off + (blk >> 3)] |= 0x80 >> (blk & 7)

    mdb = bytearray(512)
    struct.pack_into(">HIIHHHHHIIHIH", mdb, 0,
                     0x4244, MAC_EPOCH_STAMP, MAC_EPOCH_STAMP,
                     0x0100, file_cnt, 3, used_alblks,
                     num_alblks, alblk_size, alblk_size * 4,
                     alblk_start, nxt_cnid, num_alblks - used_alblks)
    mdb[36] = len(VOL_NAME)
    mdb[37 : 37 + len(VOL_NAME)] = VOL_NAME
    struct.pack_into(">IHIIIHII", mdb, 64, 0, 0, 1, 4096, 4096, 0, file_cnt, 0)
    struct.pack_into(">IHH", mdb, 130, 4096, 0, xt_alblks)
    struct.pack_into(">IHH", mdb, 146, 4096, xt_alblks, ct_alblks)

    img[2 * 512 : 3 * 512] = mdb
    img[2878 * 512 : 2879 * 512] = mdb
    return bytes(img)


def parse_rsrc_fork(data: bytes) -> dict[bytes, list[tuple[int, bytes]]]:
    data_off, map_off, data_len, map_len = struct.unpack_from(">IIII", data, 0)
    if data_len == 0 or map_len < 30 or map_off + map_len > len(data):
        raise ValueError("Invalid resource fork header")
    type_list_off, _ = struct.unpack_from(">HH", data, map_off + 24)
    tpos = map_off + type_list_off
    num_types = struct.unpack_from(">H", data, tpos)[0] + 1
    out: dict[bytes, list[tuple[int, bytes]]] = {}
    for i in range(num_types):
        rtype, cnt_m1, ref_rel = struct.unpack_from(">4sHH", data, tpos + 2 + i * 8)
        rpos = tpos + ref_rel
        entries = []
        for j in range(cnt_m1 + 1):
            rid, _ = struct.unpack_from(">hH", data, rpos + j * 12)
            doff = int.from_bytes(data[rpos + j * 12 + 5 : rpos + j * 12 + 8], "big")
            plen = struct.unpack_from(">I", data, data_off + doff)[0]
            payload = data[data_off + doff + 4 : data_off + doff + 4 + plen]
            entries.append((rid, payload))
        out[rtype] = entries
    return out


def self_test() -> None:
    dummy_cdev = b"\x4e\x75\x00\x00" * 16
    dummy_app = b"\x4e\x75\x4e\x71" * 20
    dummy_init = b"\x4e\x75\x70\x00" * 18

    test_rev = "abc1234"
    cdev_rsrc = build_cdev_rsrc_fork(dummy_cdev, git_rev=test_rev)
    c_parsed = parse_rsrc_fork(cdev_rsrc)
    for req_t in (b"cdev", b"DITL", b"nrct", b"mach", b"ICN#", b"icl4", b"icl8", b"FREF", b"BNDL", CDEV_CREATOR, b"vers"):
        if req_t not in c_parsed:
            raise AssertionError(f"Missing cdev resource {req_t!r}")
    if len(c_parsed[b"ICN#"][0][1]) != 256 or len(c_parsed[b"icl4"][0][1]) != 512 or len(c_parsed[b"icl8"][0][1]) != 1024:
        raise AssertionError("cdev icon resource size mismatch")
    if c_parsed[b"cdev"][0][1] != dummy_cdev:
        raise AssertionError("cdev payload mismatch")
    if struct.unpack_from(">HH", c_parsed[b"mach"][0][1], 0) != (0x0000, 0xFFFF):
        raise AssertionError("cdev mach mask mismatch")
    if b"1.0 (abc1234)" not in c_parsed[b"vers"][0][1] or b"1.0 (abc1234)" not in c_parsed[CDEV_CREATOR][0][1]:
        raise AssertionError("cdev git_rev missing in vers/owner")

    app_rsrc = build_app_rsrc_fork(dummy_app, git_rev=test_rev)
    a_parsed = parse_rsrc_fork(app_rsrc)
    for req_t in (b"CODE", b"SIZE", b"DLOG", b"DITL", b"ALRT", b"MBAR", b"MENU", b"ICN#", b"icl4", b"icl8", b"FREF", b"BNDL", APP_CREATOR, b"vers"):
        if req_t not in a_parsed:
            raise AssertionError(f"Missing app resource {req_t!r}")
    if len(a_parsed[b"ICN#"][0][1]) != 256 or len(a_parsed[b"icl4"][0][1]) != 512 or len(a_parsed[b"icl8"][0][1]) != 1024:
        raise AssertionError("app icon resource size mismatch")
    code_ids = {rid: pl for rid, pl in a_parsed[b"CODE"]}
    if 0 not in code_ids or 1 not in code_ids or code_ids[1][4:] != dummy_app:
        raise AssertionError("app CODE 0/1 mismatch")
    if struct.unpack_from(">HII", a_parsed[b"SIZE"][0][1], 0)[0] != 0x0880:
        raise AssertionError("app SIZE flags mismatch")
    if len(a_parsed[b"MENU"]) != 2:
        raise AssertionError("app MENU count mismatch")
    ditl_ids = {rid: pl for rid, pl in a_parsed[b"DITL"]}
    if (
        b"1.0 (abc1234)" not in a_parsed[b"vers"][0][1]
        or b"1.0 (abc1234)" not in a_parsed[APP_CREATOR][0][1]
        or b"1.0 (abc1234)" not in ditl_ids[129]
    ):
        raise AssertionError("app git_rev missing in vers/owner/DITL 129")

    init_rsrc = build_init_rsrc_fork(dummy_init, git_rev=test_rev)
    i_parsed = parse_rsrc_fork(init_rsrc)
    for req_t in (b"INIT", b"ICN#", b"icl4", b"icl8", b"FREF", b"BNDL", INIT_CREATOR, b"vers"):
        if req_t not in i_parsed:
            raise AssertionError(f"Missing init resource {req_t!r}")
    if len(i_parsed[b"ICN#"][0][1]) != 256 or len(i_parsed[b"icl4"][0][1]) != 512 or len(i_parsed[b"icl8"][0][1]) != 1024:
        raise AssertionError("init icon resource size mismatch")
    if i_parsed[b"INIT"][0][1] != dummy_init:
        raise AssertionError("INIT payload mismatch")
    if b"1.0 (abc1234)" not in i_parsed[b"vers"][0][1] or b"1.0 (abc1234)" not in i_parsed[INIT_CREATOR][0][1]:
        raise AssertionError("init git_rev missing in vers/owner")

    dummy_eng = b"\x50\x4d\x54\x48\x00\x00\x00\x40\x00\x00\x00\x00\x00\x00\x00\x10" + dummy_init
    math_rsrc = build_panomath_rsrc_fork(dummy_cdev, dummy_init, dummy_eng, git_rev=test_rev)
    m_parsed = parse_rsrc_fork(math_rsrc)
    for req_t in (b"cdev", b"DITL", b"nrct", b"mach", b"INIT", b"sysz", b"ICN#", b"icl4", b"icl8", b"FREF", b"BNDL", MATH_CREATOR, b"vers"):
        if req_t not in m_parsed:
            raise AssertionError(f"Missing PanoMath resource {req_t!r}")
    pmth_ids = {rid: pl for rid, pl in m_parsed[MATH_CREATOR]}
    if pmth_ids[128] != b"\x00\x01" or pmth_ids[129] != dummy_eng or b"1.0 (abc1234)" not in pmth_ids[0]:
        raise AssertionError("PanoMath PMTH resource mismatch")
    if struct.unpack_from(">I", m_parsed[b"sysz"][0][1], 0)[0] != 65536:
        raise AssertionError("PanoMath sysz mismatch")
    if b"1.0 (abc1234)" not in m_parsed[b"vers"][0][1]:
        raise AssertionError("PanoMath vers git_rev missing")

    dummy_pnfs = b"\x50\x4e\x46\x53\x00\x00\x00\x20\x00\x00\x00\x00" + dummy_init
    fast_rsrc = build_panofast_rsrc_fork(dummy_cdev, dummy_init, dummy_pnfs, git_rev=test_rev)
    f_parsed = parse_rsrc_fork(fast_rsrc)
    for req_t in (b"cdev", b"DITL", b"nrct", b"mach", b"INIT", b"sysz", b"ICN#", b"icl4", b"icl8", b"FREF", b"BNDL", FAST_CREATOR, b"vers"):
        if req_t not in f_parsed:
            raise AssertionError(f"Missing PanoFast resource {req_t!r}")
    pnfs_ids = {rid: pl for rid, pl in f_parsed[FAST_CREATOR]}
    if pnfs_ids[128] != b"\x01\x01" or pnfs_ids[129] != dummy_pnfs or b"1.0 (abc1234)" not in pnfs_ids[0]:
        raise AssertionError("PanoFast PNFS resource mismatch")
    for icon_t, exp_sz in ((b"ICN#", 256), (b"icl4", 512), (b"icl8", 1024)):
        icon_map = {rid: pl for rid, pl in f_parsed[icon_t]}
        if -4064 not in icon_map or 128 not in icon_map:
            raise AssertionError(f"PanoFast missing {icon_t!r} ID -4064 or 128")
        if len(icon_map[-4064]) != exp_sz or len(icon_map[128]) != exp_sz:
            raise AssertionError(f"PanoFast {icon_t!r} size mismatch")
        if icon_map[-4064] == icon_map[128]:
            raise AssertionError(f"PanoFast {icon_t!r} cdev slider and INIT puzzle icons must differ")
    if struct.unpack_from(">I", f_parsed[b"sysz"][0][1], 0)[0] != 32768:
        raise AssertionError("PanoFast sysz mismatch")
    if b"1.0 (abc1234)" not in f_parsed[b"vers"][0][1]:
        raise AssertionError("PanoFast vers git_rev missing")

    for name, ftype, creator, rsrc in (
        (CDEV_NAME, CDEV_TYPE, CDEV_CREATOR, cdev_rsrc),
        (APP_NAME, APP_TYPE, APP_CREATOR, app_rsrc),
        (INIT_NAME, INIT_TYPE, INIT_CREATOR, init_rsrc),
        (MATH_NAME, MATH_TYPE, MATH_CREATOR, math_rsrc),
        (FAST_NAME, FAST_TYPE, FAST_CREATOR, fast_rsrc),
    ):
        mb = build_macbinary2(name, ftype, creator, rsrc)
        if len(mb) % 128 != 0 or mb[65:73] != ftype + creator:
            raise AssertionError(f"Invalid MacBinary header for {name!r}")
        if struct.unpack_from(">H", mb, 124)[0] != crc16_ccitt(mb[:124]):
            raise AssertionError(f"MacBinary CRC mismatch for {name!r}")

        hqx = build_binhex4(name, ftype, creator, rsrc)
        if not hqx.startswith(b"(This file must be converted with BinHex 4.0)"):
            raise AssertionError(f"Missing BinHex 4.0 banner for {name!r}")
        p_name, p_type, p_creator, p_flags, p_data, p_rsrc = parse_binhex4(hqx)
        if (p_name, p_type, p_creator, p_flags, p_data, p_rsrc) != (name, ftype, creator, 0x2000, b"", rsrc):
            raise AssertionError(f"BinHex 4.0 round-trip mismatch for {name!r}")

    for edge_rsrc in (
        b"\x90",
        b"\x90\x90",
        b"\x90" * 5,
        b"\x00" * 300,
        b"\x01",
        b"\x01\x02",
        b"\x01\x02\x03",
    ):
        edge_hqx = build_binhex4(b"Edge", b"TEST", b"PANO", edge_rsrc, data_fork=edge_rsrc)
        _, _, _, _, ep_data, ep_rsrc = parse_binhex4(edge_hqx)
        if ep_data != edge_rsrc or ep_rsrc != edge_rsrc:
            raise AssertionError(f"BinHex 4.0 RLE/padding edge mismatch for len={len(edge_rsrc)}")

    dsk = build_hfs_floppy(cdev_rsrc, app_rsrc, init_rsrc)
    if len(dsk) != 2880 * 512:
        raise AssertionError("Floppy image must be 1,474,560 bytes")
    mdb_blk = dsk[2 * 512 : 3 * 512]
    if struct.unpack_from(">H", mdb_blk, 0)[0] != 0x4244 or mdb_blk != dsk[2878 * 512 : 2879 * 512]:
        raise AssertionError("HFS MDB mismatch")
    nxt_cnid, free_bks = struct.unpack_from(">IH", mdb_blk, 30)
    cdev_blks = (len(cdev_rsrc) + 1023) // 1024
    app_blks = (len(app_rsrc) + 1023) // 1024
    init_blks = (len(init_rsrc) + 1023) // 1024
    if nxt_cnid != 19 or free_bks != (1437 - 12 - cdev_blks - app_blks - init_blks):
        raise AssertionError(f"MDB counts mismatch nxt_cnid={nxt_cnid} free={free_bks}")
    if struct.unpack_from(">I", mdb_blk, 84)[0] != 3:
        raise AssertionError("MDB drFilCnt must be 3")

    albl_st = struct.unpack_from(">H", mdb_blk, 28)[0]
    ct_start = struct.unpack_from(">H", mdb_blk, 150)[0]
    ct_base = (albl_st + ct_start * 2) * 512
    ct_n1 = dsk[ct_base + 512 : ct_base + 1024]
    ct_n2 = dsk[ct_base + 1024 : ct_base + 1536]
    ct_n3 = dsk[ct_base + 1536 : ct_base + 2048]
    if ct_n1[8] != 0x00 or struct.unpack_from(">H", ct_n1, 10)[0] != 2:
        raise AssertionError("Invalid Catalog index node")
    if ct_n2[8] != 0xFF or struct.unpack_from(">H", ct_n2, 10)[0] != 3 or ct_n3[8] != 0xFF or struct.unpack_from(">H", ct_n3, 10)[0] != 4:
        raise AssertionError("Invalid Catalog leaf node record count")

    for leaf, rec_idx, expected_tc, expected_rsrc in (
        (ct_n2, 1, CDEV_TYPE + CDEV_CREATOR, cdev_rsrc),
        (ct_n2, 2, APP_TYPE + APP_CREATOR, app_rsrc),
        (ct_n3, 0, INIT_TYPE + INIT_CREATOR, init_rsrc),
    ):
        off = struct.unpack_from(">H", leaf, 512 - 2 * (rec_idx + 1))[0]
        klen = leaf[off]
        rec_off = off + 1 + klen + ((1 + klen) & 1)
        if leaf[rec_off + 4 : rec_off + 12] != expected_tc:
            raise AssertionError(f"Catalog record {rec_idx} type/creator mismatch")
        r_st, r_len = struct.unpack_from(">HI", leaf, rec_off + 34)
        r_disk_off = (albl_st + r_st * 2) * 512
        if dsk[r_disk_off : r_disk_off + r_len] != expected_rsrc:
            raise AssertionError(f"HFS resource fork readback mismatch for record {rec_idx}")

    print("PASS: test_cdev_pkg (cdev + APPL + INIT rsrc forks, MacBinary II + BinHex 4.0 CRCs, 1.44MB HFS 3-file readback)")


def _write_output(path: str | None, payload: bytes) -> None:
    if not path:
        return
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(payload)


def main() -> int:
    ap = argparse.ArgumentParser(description="Package PanoMac Control Panel, App, and PanoRAM INIT (.bin, .hqx, and .dsk).")
    ap.add_argument("--cdev-bin", help="Flat compiled 68k cdev code resource")
    ap.add_argument("--macbin-out", help="Output MacBinary II .bin path for cdev")
    ap.add_argument("--cdev-hqx-out", default=None, help="Output BinHex 4.0 .hqx path for cdev")
    ap.add_argument("--app-bin", default=None, help="Flat compiled 68k app CODE 1 binary")
    ap.add_argument("--app-macbin-out", default=None, help="Output MacBinary II .bin path for app")
    ap.add_argument("--app-hqx-out", default=None, help="Output BinHex 4.0 .hqx path for app")
    ap.add_argument("--init-bin", default=None, help="Flat compiled 68k INIT code resource")
    ap.add_argument("--init-macbin-out", default=None, help="Output MacBinary II .bin path for INIT")
    ap.add_argument("--init-hqx-out", default=None, help="Output BinHex 4.0 .hqx path for INIT")
    ap.add_argument("--math-cdev-bin", default=None, help="Flat compiled 68k PanoMath cdev code resource")
    ap.add_argument("--math-init-bin", default=None, help="Flat compiled 68k PanoMath INIT code resource")
    ap.add_argument("--math-engine-bin", default=None, help="Flat compiled 68k PanoMath SANE engine resource")
    ap.add_argument("--math-icon-base", default=DEFAULT_MATH_ICON_BASE, help="Base path for PanoMath _icn{1,4,8}.pnm")
    ap.add_argument("--math-macbin-out", default=None, help="Output MacBinary II .bin path for PanoMath")
    ap.add_argument("--math-hqx-out", default=None, help="Output BinHex 4.0 .hqx path for PanoMath")
    ap.add_argument("--fast-cdev-bin", default=None, help="Flat compiled 68k PanoFast cdev code resource")
    ap.add_argument("--fast-init-bin", default=None, help="Flat compiled 68k PanoFast INIT code resource")
    ap.add_argument("--fast-engine-bin", default=None, help="Flat compiled 68k PanoFast engine resource")
    ap.add_argument("--fast-cdev-icon-base", default=DEFAULT_FAST_CDEV_ICON_BASE, help="Base path for PanoFast cdev _icn{1,4,8}.pnm")
    ap.add_argument("--fast-init-icon-base", default=DEFAULT_FAST_INIT_ICON_BASE, help="Base path for PanoFast INIT _icn{1,4,8}.pnm")
    ap.add_argument("--fast-macbin-out", default=None, help="Output MacBinary II .bin path for PanoFast")
    ap.add_argument("--fast-hqx-out", default=None, help="Output BinHex 4.0 .hqx path for PanoFast")
    ap.add_argument("--cdev-icon-base", default=DEFAULT_CDEV_ICON_BASE, help="Base path for cdev _icn{1,4,8}.pnm")
    ap.add_argument("--app-icon-base", default=DEFAULT_APP_ICON_BASE, help="Base path for app _icn{1,4,8}.pnm")
    ap.add_argument("--init-icon-base", default=DEFAULT_INIT_ICON_BASE, help="Base path for INIT _icn{1,4,8}.pnm")
    ap.add_argument("--git-rev", default=None, help="Git tag/commit string for vers/owner (default: auto-detect)")
    ap.add_argument("--dsk-out", help="Output 1.44 MB HFS floppy .dsk path")
    ap.add_argument("--self-test", action="store_true", help="Run package self-tests and exit")
    args = ap.parse_args()

    if args.self_test:
        self_test()
        return 0
    if not args.cdev_bin or not args.macbin_out or not args.dsk_out:
        ap.error("--cdev-bin, --macbin-out, and --dsk-out are required unless --self-test")

    git_rev = args.git_rev if args.git_rev is not None else detect_git_rev()

    cdev_code = open(args.cdev_bin, "rb").read()
    cdev_rsrc = build_cdev_rsrc_fork(cdev_code, args.cdev_icon_base, git_rev=git_rev)
    cdev_mb = build_macbinary2(CDEV_NAME, CDEV_TYPE, CDEV_CREATOR, cdev_rsrc)
    _write_output(args.cdev_hqx_out, build_binhex4(CDEV_NAME, CDEV_TYPE, CDEV_CREATOR, cdev_rsrc) if args.cdev_hqx_out else b"")

    app_rsrc = None
    if args.app_bin:
        app_code = open(args.app_bin, "rb").read()
        app_rsrc = build_app_rsrc_fork(app_code, args.app_icon_base, git_rev=git_rev)
        _write_output(args.app_macbin_out, build_macbinary2(APP_NAME, APP_TYPE, APP_CREATOR, app_rsrc) if args.app_macbin_out else b"")
        _write_output(args.app_hqx_out, build_binhex4(APP_NAME, APP_TYPE, APP_CREATOR, app_rsrc) if args.app_hqx_out else b"")

    init_rsrc = None
    if args.init_bin:
        init_code = open(args.init_bin, "rb").read()
        init_rsrc = build_init_rsrc_fork(init_code, args.init_icon_base, git_rev=git_rev)
        _write_output(args.init_macbin_out, build_macbinary2(INIT_NAME, INIT_TYPE, INIT_CREATOR, init_rsrc) if args.init_macbin_out else b"")
        _write_output(args.init_hqx_out, build_binhex4(INIT_NAME, INIT_TYPE, INIT_CREATOR, init_rsrc) if args.init_hqx_out else b"")

    math_rsrc = None
    if args.math_cdev_bin and args.math_init_bin and args.math_engine_bin:
        mc = open(args.math_cdev_bin, "rb").read()
        mi = open(args.math_init_bin, "rb").read()
        me = open(args.math_engine_bin, "rb").read()
        math_rsrc = build_panomath_rsrc_fork(mc, mi, me, args.math_icon_base, git_rev=git_rev)
        _write_output(args.math_macbin_out, build_macbinary2(MATH_NAME, MATH_TYPE, MATH_CREATOR, math_rsrc) if args.math_macbin_out else b"")
        _write_output(args.math_hqx_out, build_binhex4(MATH_NAME, MATH_TYPE, MATH_CREATOR, math_rsrc) if args.math_hqx_out else b"")

    fast_rsrc = None
    if args.fast_cdev_bin and args.fast_init_bin and args.fast_engine_bin:
        fc = open(args.fast_cdev_bin, "rb").read()
        fi = open(args.fast_init_bin, "rb").read()
        fe = open(args.fast_engine_bin, "rb").read()
        fast_rsrc = build_panofast_rsrc_fork(
            fc, fi, fe, args.fast_cdev_icon_base, args.fast_init_icon_base, git_rev=git_rev
        )
        _write_output(args.fast_macbin_out, build_macbinary2(FAST_NAME, FAST_TYPE, FAST_CREATOR, fast_rsrc) if args.fast_macbin_out else b"")
        _write_output(args.fast_hqx_out, build_binhex4(FAST_NAME, FAST_TYPE, FAST_CREATOR, fast_rsrc) if args.fast_hqx_out else b"")

    dsk = build_hfs_floppy(cdev_rsrc, app_rsrc, init_rsrc)

    _write_output(args.macbin_out, cdev_mb)
    _write_output(args.dsk_out, dsk)
    extra = f", app_rsrc={len(app_rsrc)} B" if app_rsrc is not None else ""
    extra += f", init_rsrc={len(init_rsrc)} B" if init_rsrc is not None else ""
    extra += f", math_rsrc={len(math_rsrc)} B" if math_rsrc is not None else ""
    extra += f", fast_rsrc={len(fast_rsrc)} B" if fast_rsrc is not None else ""
    print(f"Generated {args.macbin_out} ({len(cdev_mb)} B) and {args.dsk_out} ({len(dsk)} B, cdev_rsrc={len(cdev_rsrc)} B{extra})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
