#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Convert 32x32 PNM (P1-P6) images to Classic Mac 'ICN#' bitmaps and masks."""

import argparse
import os
import struct
import sys
from collections import deque


def _skip_ws_and_comments(data: bytes, pos: int) -> int:
    n = len(data)
    while pos < n:
        b = data[pos]
        if b in (0x20, 0x09, 0x0A, 0x0D, 0x0B, 0x0C):
            pos += 1
        elif b == 0x23:  # '#'
            while pos < n and data[pos] != 0x0A:
                pos += 1
        else:
            break
    return pos


def _read_token(data: bytes, pos: int) -> tuple[str, int]:
    pos = _skip_ws_and_comments(data, pos)
    start = pos
    n = len(data)
    while pos < n and data[pos] not in (0x20, 0x09, 0x0A, 0x0D, 0x0B, 0x0C, 0x23):
        pos += 1
    if pos == start:
        raise ValueError("Unexpected EOF while reading PNM header")
    return data[start:pos].decode("ascii"), pos


def _parse_pnm(path: str) -> tuple[str, int, int, int, list[tuple[int, int, int]]]:
    with open(path, "rb") as fh:
        data = fh.read()

    magic, pos = _read_token(data, 0)
    if magic not in ("P1", "P2", "P3", "P4", "P5", "P6"):
        raise ValueError(f"{path}: unsupported PNM format {magic!r}")

    w_tok, pos = _read_token(data, pos)
    h_tok, pos = _read_token(data, pos)
    w, h = int(w_tok), int(h_tok)
    if w != 32 or h != 32:
        raise ValueError(f"{path}: expected 32x32 image, got {w}x{h}")

    if magic in ("P1", "P4"):
        maxval = 1
    else:
        mv_tok, pos = _read_token(data, pos)
        maxval = int(mv_tok)
        if maxval <= 0 or maxval > 65535:
            raise ValueError(f"{path}: invalid maxval {maxval}")

    pixels: list[tuple[int, int, int]] = []
    if magic == "P1":
        n = len(data)
        while len(pixels) < w * h:
            pos = _skip_ws_and_comments(data, pos)
            if pos >= n:
                raise ValueError(f"{path}: truncated P1 pixel data")
            ch = data[pos]
            pos += 1
            if ch == 0x30:
                pixels.append((0, 0, 0))
            elif ch == 0x31:
                pixels.append((1, 1, 1))
            else:
                raise ValueError(f"{path}: invalid P1 character {chr(ch)!r}")
    elif magic == "P2":
        for _ in range(w * h):
            tok, pos = _read_token(data, pos)
            v = (int(tok) * 255) // maxval
            pixels.append((v, v, v))
    elif magic == "P3":
        for _ in range(w * h):
            rt, pos = _read_token(data, pos)
            gt, pos = _read_token(data, pos)
            bt, pos = _read_token(data, pos)
            r = (int(rt) * 255) // maxval
            g = (int(gt) * 255) // maxval
            b = (int(bt) * 255) // maxval
            pixels.append((r, g, b))
    else:
        if pos >= len(data) or data[pos] not in (0x20, 0x09, 0x0A, 0x0D):
            raise ValueError(f"{path}: missing single whitespace after binary header")
        pos += 1
        if magic == "P4":
            row_bytes = (w + 7) // 8
            need = row_bytes * h
            if pos + need > len(data):
                raise ValueError(f"{path}: truncated P4 data")
            for y in range(h):
                row_off = pos + y * row_bytes
                for x in range(w):
                    bit = (data[row_off + (x >> 3)] >> (7 - (x & 7))) & 1
                    pixels.append((bit, bit, bit))
        elif magic == "P5":
            bps = 2 if maxval > 255 else 1
            need = w * h * bps
            if pos + need > len(data):
                raise ValueError(f"{path}: truncated P5 data")
            for i in range(w * h):
                raw = int.from_bytes(data[pos + i * bps : pos + (i + 1) * bps], "big")
                v = (raw * 255) // maxval
                pixels.append((v, v, v))
        elif magic == "P6":
            bps = 2 if maxval > 255 else 1
            need = w * h * 3 * bps
            if pos + need > len(data):
                raise ValueError(f"{path}: truncated P6 data")
            step = 3 * bps
            for i in range(w * h):
                off = pos + i * step
                r = (int.from_bytes(data[off : off + bps], "big") * 255) // maxval
                g = (int.from_bytes(data[off + bps : off + 2 * bps], "big") * 255) // maxval
                b = (int.from_bytes(data[off + 2 * bps : off + 3 * bps], "big") * 255) // maxval
                pixels.append((r, g, b))

    return magic, w, h, maxval, pixels


def _pbm_flood_mask(bits: list[int]) -> list[int]:
    """Flood-fill exterior white pixels from border to derive a 1bpp mask."""
    ext = [False] * (32 * 32)
    q: deque[tuple[int, int]] = deque()

    def try_push(x: int, y: int) -> None:
        idx = y * 32 + x
        if not ext[idx] and bits[idx] == 0:
            ext[idx] = True
            q.append((x, y))

    for i in range(32):
        try_push(i, 0)
        try_push(i, 31)
        try_push(0, i)
        try_push(31, i)

    while q:
        x, y = q.popleft()
        if x > 0:
            try_push(x - 1, y)
        if x < 31:
            try_push(x + 1, y)
        if y > 0:
            try_push(x, y - 1)
        if y < 31:
            try_push(x, y + 1)

    return [0 if ext[i] else 1 for i in range(32 * 32)]


def _parse_companion_mask(mask_path: str) -> list[int]:
    magic, _, _, _, px = _parse_pnm(mask_path)
    out = []
    if magic in ("P1", "P4"):
        for r, _, _ in px:
            out.append(1 if r else 0)
    else:
        for r, g, b in px:
            lum = (299 * r + 587 * g + 114 * b) // 1000
            out.append(1 if lum < 128 else 0)
    return out


def pnm_to_icn(path: str) -> bytes:
    """Convert a 32x32 PNM file (plus optional *_mask.pnm) into a 256-byte Classic Mac ICN#."""
    magic, _, _, _, pixels = _parse_pnm(path)

    ico_bits = [0] * (32 * 32)
    msk_bits = [0] * (32 * 32)

    if magic in ("P1", "P4"):
        for i, (bit, _, _) in enumerate(pixels):
            ico_bits[i] = 1 if bit else 0
        msk_bits = _pbm_flood_mask(ico_bits)
    elif magic in ("P2", "P5"):
        for i, (v, _, _) in enumerate(pixels):
            if v < 85:
                ico_bits[i] = 1
                msk_bits[i] = 1
            elif v > 170:
                ico_bits[i] = 0
                msk_bits[i] = 1
            else:
                ico_bits[i] = 0
                msk_bits[i] = 0
    else:  # P3 / P6: magenta is transparent; mid-gray is opaque ink/shading
        for i, (r, g, b) in enumerate(pixels):
            if r >= 170 and g <= 85 and b >= 170:
                ico_bits[i] = 0
                msk_bits[i] = 0
            else:
                lum = (299 * r + 587 * g + 114 * b) // 1000
                ico_bits[i] = 1 if lum < 128 else 0
                msk_bits[i] = 1

    stem, _ = os.path.splitext(path)
    for m_ext in (".pnm", ".pbm", ".pgm", ".ppm"):
        mask_path = stem + "_mask" + m_ext
        if os.path.isfile(mask_path):
            msk_bits = _parse_companion_mask(mask_path)
            break

    icon = bytearray(128)
    mask = bytearray(128)
    for y in range(32):
        irow = 0
        mrow = 0
        base = y * 32
        for x in range(32):
            irow = (irow << 1) | ico_bits[base + x]
            mrow = (mrow << 1) | msk_bits[base + x]
        struct.pack_into(">I", icon, y * 4, irow)
        struct.pack_into(">I", mask, y * 4, mrow)
    return bytes(icon + mask)


# Classic Mac standard System 4-bit palette ('clut' ID 4)
_MAC_CLUT_4: tuple[tuple[int, int, int], ...] = (
    (255, 255, 255),  # 0: White
    (252, 243,   5),  # 1: Yellow
    (255, 100,   2),  # 2: Orange
    (221,   8,   6),  # 3: Red
    (242,   8, 132),  # 4: Magenta
    ( 70,   0, 165),  # 5: Purple
    (  0,   0, 212),  # 6: Blue
    (  2, 171, 234),  # 7: Cyan
    ( 31, 183,  20),  # 8: Green
    (  0, 100,  17),  # 9: Dark Green
    ( 86,  44,   5),  # 10: Brown
    (144, 113,  58),  # 11: Tan
    (192, 192, 192),  # 12: Light Gray
    (128, 128, 128),  # 13: Medium Gray
    ( 64,  64,  64),  # 14: Dark Gray
    (  0,   0,   0),  # 15: Black
)


def _build_mac_clut_8() -> tuple[tuple[int, int, int], ...]:
    """Classic Mac standard System 8-bit palette ('clut' ID 8, 256 entries)."""
    lut: list[tuple[int, int, int]] = []
    cube = (255, 204, 153, 102, 51, 0)
    for r in cube:
        for g in cube:
            for b in cube:
                if (r, g, b) != (0, 0, 0):
                    lut.append((r, g, b))
    ramps = (238, 221, 187, 170, 136, 119, 85, 68, 34, 17)
    for v in ramps:
        lut.append((v, 0, 0))
    for v in ramps:
        lut.append((0, v, 0))
    for v in ramps:
        lut.append((0, 0, v))
    for v in ramps:
        lut.append((v, v, v))
    lut.append((0, 0, 0))
    return tuple(lut)


_MAC_CLUT_8: tuple[tuple[int, int, int], ...] = _build_mac_clut_8()


def _nearest_clut_idx(rgb: tuple[int, int, int], clut: tuple[tuple[int, int, int], ...]) -> int:
    r, g, b = rgb
    best_i = 0
    best_d = 1 << 30
    for i, (cr, cg, cb) in enumerate(clut):
        dr = r - cr
        dg = g - cg
        db = b - cb
        d = dr * dr + dg * dg + db * db
        if d < best_d:
            best_d = d
            best_i = i
            if d == 0:
                break
    return best_i


def _pnm_indexed_pixels(path: str, clut: tuple[tuple[int, int, int], ...]) -> list[int]:
    magic, _, _, _, pixels = _parse_pnm(path)
    out = [0] * (32 * 32)
    black_idx = len(clut) - 1
    if magic in ("P1", "P4"):
        for i, (bit, _, _) in enumerate(pixels):
            out[i] = black_idx if bit else 0
    elif magic in ("P2", "P5"):
        for i, (v, _, _) in enumerate(pixels):
            out[i] = 0 if (85 <= v <= 170) else _nearest_clut_idx((v, v, v), clut)
    else:
        for i, (r, g, b) in enumerate(pixels):
            if r >= 170 and g <= 85 and b >= 170:
                out[i] = 0
            else:
                out[i] = _nearest_clut_idx((r, g, b), clut)
    return out


def pnm_to_icl4(path: str) -> bytes:
    """Convert a 32x32 PNM file into a 512-byte Classic Mac 'icl4' resource."""
    idx = _pnm_indexed_pixels(path, _MAC_CLUT_4)
    out = bytearray(512)
    for i in range(0, 1024, 2):
        out[i >> 1] = ((idx[i] & 0x0F) << 4) | (idx[i + 1] & 0x0F)
    return bytes(out)


def pnm_to_icl8(path: str) -> bytes:
    """Convert a 32x32 PNM file into a 1024-byte Classic Mac 'icl8' resource."""
    return bytes(_pnm_indexed_pixels(path, _MAC_CLUT_8))


def icn_to_p3_pnm(icn: bytes, comment: str = "") -> str:
    """Render a 256-byte Classic Mac ICN# as an ASCII P3 32x32 .pnm image."""
    if len(icn) != 256:
        raise ValueError(f"Expected 256-byte ICN#, got {len(icn)} B")
    lines = ["P3", "# SPDX-License-Identifier: GPL-3.0-or-later"]
    if comment:
        for cline in comment.splitlines():
            lines.append(f"# {cline}")
    lines.append("# Color key: 0 0 0 = black, 255 255 255 = white, 255 0 255 = transparent")
    lines.append("32 32")
    lines.append("255")
    for y in range(32):
        irow = struct.unpack_from(">I", icn, y * 4)[0]
        mrow = struct.unpack_from(">I", icn, 128 + y * 4)[0]
        row_px = []
        for x in range(32):
            sh = 31 - x
            ib = (irow >> sh) & 1
            mb = (mrow >> sh) & 1
            if not mb:
                row_px.append("255   0 255")
            elif ib:
                row_px.append("  0   0   0")
            else:
                row_px.append("255 255 255")
        lines.append(" ".join(row_px))
    lines.append("")
    return "\n".join(lines)


def icn_to_c_header(icn: bytes, prefix: str, src_name: str) -> str:
    """Emit a deduplicated C header representing the 32x32 ICN# icon + mask rows."""
    if len(icn) != 256:
        raise ValueError(f"Expected 256-byte ICN#, got {len(icn)} B")
    rows = [struct.unpack_from(">I", icn, i * 4)[0] for i in range(64)]
    nz = [y for y in range(32) if rows[y] != 0 or rows[32 + y] != 0]
    if nz:
        y0 = nz[0]
        yn = nz[-1] - y0 + 1
    else:
        y0 = 0
        yn = 1

    uniq: list[int] = []
    idx_map: dict[int, int] = {}
    for w in rows[y0 : y0 + yn] + rows[32 + y0 : 32 + y0 + yn]:
        if w not in idx_map:
            idx_map[w] = len(uniq)
            uniq.append(w)
    ico_idx = [idx_map[w] for w in rows[y0 : y0 + yn]]
    msk_idx = [idx_map[w] for w in rows[32 + y0 : 32 + y0 + yn]]

    guard = f"{prefix.upper()}_ICON_H"
    macro_prefix = prefix.upper()
    out = [
        "/* SPDX-License-Identifier: GPL-3.0-or-later */",
        f"/* Auto-generated from {src_name} by tools/pnm2icn.py -- do not edit manually. */",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        "#include <stdint.h>",
        "",
        f"#define {macro_prefix}_Y0 {y0}u",
        f"#define {macro_prefix}_YN {yn}u",
        "",
        f"static const uint32_t {prefix}_pat[{len(uniq)}] = {{",
    ]
    for i in range(0, len(uniq), 4):
        chunk = ", ".join(f"0x{w:08X}u" for w in uniq[i : i + 4])
        comma = "," if (i + 4 < len(uniq)) else ""
        out.append(f"    {chunk}{comma}")
    out.append("};")
    out.append("")
    out.append(f"static const uint8_t {prefix}_ico_idx[{yn}] = {{")
    for i in range(0, yn, 8):
        chunk = ", ".join(f"{v:2d}u" for v in ico_idx[i : i + 8])
        comma = "," if (i + 8 < yn) else ""
        out.append(f"    {chunk}{comma}")
    out.append("};")
    out.append("")
    out.append(f"static const uint8_t {prefix}_msk_idx[{yn}] = {{")
    for i in range(0, yn, 8):
        chunk = ", ".join(f"{v:2d}u" for v in msk_idx[i : i + 8])
        comma = "," if (i + 8 < yn) else ""
        out.append(f"    {chunk}{comma}")
    out.append("};")
    out.append("")
    out.append(f"#endif /* {guard} */")
    out.append("")
    return "\n".join(out)


def self_test() -> None:
    import tempfile

    # Construct a 32x32 test ICN#: centered opaque square (4..27) with black frame and white core
    icon = bytearray(128)
    mask = bytearray(128)
    for y in range(4, 28):
        struct.pack_into(">I", mask, y * 4, 0x0FFFFFF0)
        if y in (4, 27):
            struct.pack_into(">I", icon, y * 4, 0x0FFFFFF0)
        else:
            struct.pack_into(">I", icon, y * 4, 0x08000010)
    expected = bytes(icon + mask)

    with tempfile.TemporaryDirectory() as tmp:
        # 1. P3 round-trip
        p3_path = os.path.join(tmp, "t_p3.pnm")
        open(p3_path, "w", encoding="ascii").write(icn_to_p3_pnm(expected, "self-test"))
        assert pnm_to_icn(p3_path) == expected, "P3 round-trip mismatch"

        # 2. P6 round-trip
        p6_path = os.path.join(tmp, "t_p6.pnm")
        p6_body = bytearray()
        for y in range(32):
            ir = struct.unpack_from(">I", expected, y * 4)[0]
            mr = struct.unpack_from(">I", expected, 128 + y * 4)[0]
            for x in range(32):
                sh = 31 - x
                if not ((mr >> sh) & 1):
                    p6_body.extend(b"\xFF\x00\xFF")
                elif (ir >> sh) & 1:
                    p6_body.extend(b"\x00\x00\x00")
                else:
                    p6_body.extend(b"\xFF\xFF\xFF")
        open(p6_path, "wb").write(b"P6\n32 32\n255\n" + bytes(p6_body))
        assert pnm_to_icn(p6_path) == expected, "P6 round-trip mismatch"

        # 3. P2 & P5 PGM round-trip (mid-gray=128 transparent)
        p2_lines = ["P2", "32 32", "255"]
        p5_body = bytearray()
        for y in range(32):
            ir = struct.unpack_from(">I", expected, y * 4)[0]
            mr = struct.unpack_from(">I", expected, 128 + y * 4)[0]
            row = []
            for x in range(32):
                sh = 31 - x
                val = 128 if not ((mr >> sh) & 1) else (0 if ((ir >> sh) & 1) else 255)
                row.append(str(val))
                p5_body.append(val)
            p2_lines.append(" ".join(row))
        p2_path = os.path.join(tmp, "t_p2.pgm")
        p5_path = os.path.join(tmp, "t_p5.pgm")
        open(p2_path, "w", encoding="ascii").write("\n".join(p2_lines) + "\n")
        open(p5_path, "wb").write(b"P5\n32 32\n255\n" + bytes(p5_body))
        assert pnm_to_icn(p2_path) == expected, "P2 round-trip mismatch"
        assert pnm_to_icn(p5_path) == expected, "P5 round-trip mismatch"

        # 4. P1 & P4 PBM round-trip (exterior flood-fill mask)
        p1_lines = ["P1", "32 32"]
        for y in range(32):
            ir = struct.unpack_from(">I", expected, y * 4)[0]
            p1_lines.append("".join(str((ir >> (31 - x)) & 1) for x in range(32)))
        p1_path = os.path.join(tmp, "t_p1.pbm")
        p4_path = os.path.join(tmp, "t_p4.pbm")
        open(p1_path, "w", encoding="ascii").write("\n".join(p1_lines) + "\n")
        open(p4_path, "wb").write(b"P4\n32 32\n" + expected[:128])
        assert pnm_to_icn(p1_path) == expected, "P1 flood-fill mismatch"
        assert pnm_to_icn(p4_path) == expected, "P4 flood-fill mismatch"

        # 5. Companion *_mask.pnm override
        ov_path = os.path.join(tmp, "override.pnm")
        ov_mask = os.path.join(tmp, "override_mask.pnm")
        open(ov_path, "wb").write(b"P4\n32 32\n" + expected[:128])
        open(ov_mask, "wb").write(b"P4\n32 32\n" + (b"\xFF" * 128))
        ov_res = pnm_to_icn(ov_path)
        assert ov_res[:128] == expected[:128] and ov_res[128:] == b"\xFF" * 128

        # 6. Opaque mid-gray in PPM P3 must NOT become transparent, and icl4/icl8 quantize properly
        gray_path = os.path.join(tmp, "gray_ppm.pnm")
        gray_px = ["P3", "32 32", "255"]
        for y in range(32):
            row = []
            for x in range(32):
                if x == 0 and y == 0:
                    row.append("255 0 255")     # transparent
                elif x == 1 and y == 0:
                    row.append("68 68 68")      # opaque dark gray -> black in ICN#, idx 14 / 252
                elif x == 2 and y == 0:
                    row.append("136 136 136")   # opaque mid-gray -> white in ICN#, idx 13 / 249
                else:
                    row.append("255 255 255")
            gray_px.append(" ".join(row))
        open(gray_path, "w", encoding="ascii").write("\n".join(gray_px) + "\n")
        g_icn = pnm_to_icn(gray_path)
        assert (g_icn[0] >> 5) == 0b010, "PPM ICN# top-left ink mismatch"
        assert (g_icn[128] >> 5) == 0b011, "PPM mid-gray must remain opaque in mask"
        g_icl4 = pnm_to_icl4(gray_path)
        g_icl8 = pnm_to_icl8(gray_path)
        assert len(g_icl4) == 512 and len(g_icl8) == 1024
        assert g_icl4[0] == 0x0E and g_icl4[1] == 0xD0, f"Unexpected icl4 nibbles {g_icl4[:2].hex()}"
        assert g_icl8[0] == 0 and g_icl8[1] == 252 and g_icl8[2] == 249, f"Unexpected icl8 {list(g_icl8[:3])}"

        # 7. C header trimming of leading/trailing empty rows
        hdr = icn_to_c_header(expected, "test_ico", "test.pnm")
        assert "#define TEST_ICO_Y0 4u" in hdr, "Missing trimmed Y0 macro"
        assert "#define TEST_ICO_YN 24u" in hdr, "Missing trimmed YN macro"
        assert "test_ico_ico_idx[24]" in hdr, "Missing trimmed ico_idx size"
        assert "test_ico_msk_idx[24]" in hdr, "Missing trimmed msk_idx size"

    print("PASS: pnm2icn self-test (P1-P6 formats, transparency, icl4/icl8, PBM flood-fill, mask override)")


def main() -> int:
    ap = argparse.ArgumentParser(description="Convert 32x32 PNM image to Classic Mac ICN# bitmap+mask.")
    ap.add_argument("input", nargs="?", help="Input 32x32 PNM (.pnm/.pbm/.pgm/.ppm) path")
    ap.add_argument("--icn-out", default=None, help="Output 256-byte raw ICN# binary path")
    ap.add_argument("--c-header", default=None, help="Output deduplicated C header path")
    ap.add_argument("--prefix", default="icon", help="Symbol prefix for --c-header (default: icon)")
    ap.add_argument("--self-test", action="store_true", help="Run built-in converter tests")
    args = ap.parse_args()

    if args.self_test:
        self_test()
        return 0
    if not args.input:
        ap.error("input PNM path is required unless --self-test")

    icn = pnm_to_icn(args.input)
    if args.icn_out:
        os.makedirs(os.path.dirname(os.path.abspath(args.icn_out)), exist_ok=True)
        open(args.icn_out, "wb").write(icn)
    if args.c_header:
        hdr = icn_to_c_header(icn, args.prefix, args.input)
        os.makedirs(os.path.dirname(os.path.abspath(args.c_header)), exist_ok=True)
        open(args.c_header, "w", encoding="ascii").write(hdr)
    if not args.icn_out and not args.c_header:
        ap.error("specify --icn-out and/or --c-header")
    return 0


if __name__ == "__main__":
    sys.exit(main())
