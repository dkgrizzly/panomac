#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build an Apple NuBus Declaration ROM binary with valid sResources and FHeader CRC."""

import argparse
import os
import struct
import subprocess
import sys


def detect_git_rev() -> str:
    """Return short git tag/commit (with -dirty if modified) or 'nogit'."""
    repo_dir = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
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


def apple_decl_crc(data: bytearray) -> int:
    crc = 0
    for b in data:
        crc = ((crc << 1) | (crc >> 31)) & 0xFFFFFFFF
        crc = (crc + b) & 0xFFFFFFFF
    return crc


def make_exec_block(code: bytes) -> bytes:
    padded = code + (b"\x00" * ((2 - len(code) % 2) % 2))
    sb_size = 12 + len(padded)
    # sBlock header (sbSize), seRevision=2, seCPUId=2 (68020), seReserved=0, seCodeOffset=4
    return struct.pack(">IBBHI", sb_size, 2, 2, 0, 4) + padded


def make_slist_entry(sid: int, target_off: int, entry_off: int) -> bytes:
    rel = (target_off - entry_off) & 0xFFFFFF
    return struct.pack(">I", ((sid & 0xFF) << 24) | rel)


def make_imm_entry(sid: int, val16: int) -> bytes:
    return struct.pack(">I", ((sid & 0xFF) << 24) | (val16 & 0xFFFF))


def align4(buf: bytearray) -> None:
    while len(buf) % 4 != 0:
        buf.append(0)


def cstr(s: str) -> bytes:
    b = s.encode("ascii") + b"\x00"
    if len(b) % 2 != 0:
        b += b"\x00"
    return b


def make_gamma_sblock(drhw: int) -> bytes:
    """Build Apple sGammaDir linear 8-bit 1-channel GammaTbl sBlock."""
    name = b"PanoMac Linear\x00\x00"  # 16 B, even-aligned
    hdr = struct.pack(">h16sHHHHHH", 0, name, 0, drhw & 0xFFFF, 0, 1, 256, 8)
    payload = hdr + bytes(range(256))
    if len(payload) & 1:
        payload += b"\x00"
    return struct.pack(">I", 4 + len(payload)) + payload


def make_vpblock_sblock(width: int, height: int, rowbytes: int, bpp: int) -> bytes:
    """Build 46-byte Apple mVidParams sBlock (4-byte sbSize + 42-byte VPBlock)."""
    pix_type = 16 if bpp == 16 else 0
    cmp_cnt = 3 if bpp == 16 else 1
    cmp_sz = 5 if bpp == 16 else bpp
    vp = struct.pack(
        ">IHhhhhhhIIIHHHHI",
        0x00008000, rowbytes,
        0, 0, height, width,
        0, 0, 0,
        0x00480000, 0x00480000,
        pix_type, bpp, cmp_cnt, cmp_sz, 0,
    )
    return struct.pack(">I", 4 + len(vp)) + vp


def append_video_func_sresource(
    buf: bytearray,
    width: int,
    height: int,
    rowbytes_list: tuple[int, ...],
    vid_type_off: int,
    vid_name_off: int,
    vid_drvr_dir_off: int,
    minor_base_off: int,
    minor_len_off: int,
    gamma_dir_off: int,
) -> int:
    """Append a video functional sResource (640x480 or 800x600) with 1/2/4/8/16bpp modes."""
    align4(buf)
    bpps = (1, 2, 4, 8, 16)
    mode_offs = []
    for bpp, rb in zip(bpps, rowbytes_list):
        align4(buf)
        moff = len(buf)
        buf.extend(b"\x00" * 16)  # 0x01 mVidParams, 0x03 mPageCnt, 0x04 mDevType, 0xFF end
        vp_off = len(buf)
        buf.extend(make_vpblock_sblock(width, height, rb, bpp))
        dev_type = 2 if bpp == 16 else 0
        buf[moff : moff + 4] = make_slist_entry(0x01, vp_off, moff)
        buf[moff + 4 : moff + 8] = make_imm_entry(0x03, 1)
        buf[moff + 8 : moff + 12] = make_imm_entry(0x04, dev_type)
        buf[moff + 12 : moff + 16] = make_imm_entry(0xFF, 0)
        mode_offs.append(moff)

    align4(buf)
    fentries = [0x01, 0x02, 0x04, 0x07, 0x08, 0x0A, 0x0B, 0x40, 0x80, 0x81, 0x82, 0x83, 0x84, 0xFF]
    foff = len(buf)
    buf.extend(b"\x00" * (4 * len(fentries)))
    p = foff
    for sid in fentries:
        if sid == 0x01:
            buf[p : p + 4] = make_slist_entry(0x01, vid_type_off, p)
        elif sid == 0x02:
            buf[p : p + 4] = make_slist_entry(0x02, vid_name_off, p)
        elif sid == 0x04:
            buf[p : p + 4] = make_slist_entry(0x04, vid_drvr_dir_off, p)
        elif sid == 0x07:
            buf[p : p + 4] = make_imm_entry(0x07, 0x0006)
        elif sid == 0x08:
            buf[p : p + 4] = make_imm_entry(0x08, 1)
        elif sid == 0x0A:
            buf[p : p + 4] = make_slist_entry(0x0A, minor_base_off, p)
        elif sid == 0x0B:
            buf[p : p + 4] = make_slist_entry(0x0B, minor_len_off, p)
        elif sid == 0x40:
            buf[p : p + 4] = make_slist_entry(0x40, gamma_dir_off, p)
        elif 0x80 <= sid <= 0x84:
            buf[p : p + 4] = make_slist_entry(sid, mode_offs[sid - 0x80], p)
        elif sid == 0xFF:
            buf[p : p + 4] = make_imm_entry(0xFF, 0)
        p += 4
    return foff


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate Apple NuBus Declaration ROM binary.")
    ap.add_argument("--board-name", default="PanoLogic G1 NuBus USB Host")
    ap.add_argument("--board-id", default="0x9100")
    ap.add_argument("--vendor", default="PanoMac Project")
    ap.add_argument("--rev", default=None, help="Board revision string (default: 'Rev 1.0 (<git rev>)')")
    ap.add_argument("--part", default="PANO-G1-USB9")
    ap.add_argument("--func-name", default="PanoUSB9")
    ap.add_argument("--cat", default="0x0001")
    ap.add_argument("--ctype", default="0x0000")
    ap.add_argument("--drsw", default="0x0101")
    ap.add_argument("--drhw", default="0x0101")
    ap.add_argument("--flags", default="0x0006")
    ap.add_argument("--minor-len", default="0x80000")
    ap.add_argument("--primary", default=None, help="68020 PrimaryInit flat binary")
    ap.add_argument("--secondary", default=None, help="68020 SecondaryInit flat binary")
    ap.add_argument("--driver", default=None, help="68020 Mac OS DRVR flat binary")
    ap.add_argument("--bootrec", default=None, help="68020 sRsrcBootRec flat binary")
    ap.add_argument("--vid-driver", default=None, help="68020 Apple Video DRVR flat binary (Slot C)")
    ap.add_argument("--vid-drhw", default="0xC100", help="Video functional drHw ID")
    ap.add_argument("-o", "--output", required=True, help="Output Decl ROM binary")
    args = ap.parse_args()

    board_id = int(args.board_id, 0)
    rev_str = args.rev if args.rev is not None else f"Rev 1.0 ({detect_git_rev()})"
    cat = int(args.cat, 0)
    ctype = int(args.ctype, 0)
    drsw = int(args.drsw, 0)
    drhw = int(args.drhw, 0)
    flags = int(args.flags, 0)
    minor_len = int(args.minor_len, 0)
    vid_drhw = int(args.vid_drhw, 0)

    primary_code = open(args.primary, "rb").read() if args.primary else b""
    secondary_code = open(args.secondary, "rb").read() if args.secondary else b""
    driver_bin = open(args.driver, "rb").read() if args.driver else b""
    bootrec_code = open(args.bootrec, "rb").read() if args.bootrec else b""
    vid_driver_bin = open(args.vid_driver, "rb").read() if args.vid_driver else b""

    buf = bytearray()

    # ------------------------------------------------------------------
    # Reserve sRsrcDir at offset 0: [0x01=Board, 0x80..0x83=Funcs, 0xFF=End]
    # ------------------------------------------------------------------
    srsrc_dir_off = 0
    dir_count = 6 if vid_driver_bin else 3
    buf.extend(b"\x00" * (4 * dir_count))

    # ------------------------------------------------------------------
    # Board sResource (id = 0x01)
    # ------------------------------------------------------------------
    board_entries = [0x01, 0x02, 0x20]
    if primary_code:
        board_entries.append(0x22)
    board_entries.append(0x24)
    if secondary_code:
        board_entries.append(0x26)
    board_entries.append(0xFF)

    board_off = len(buf)
    buf.extend(b"\x00" * (4 * len(board_entries)))

    board_type_off = len(buf)
    buf.extend(struct.pack(">HHHH", 0x0001, 0x0000, 0x0000, 0x0000))

    board_name_off = len(buf)
    buf.extend(cstr(args.board_name))

    primary_off = 0
    if primary_code:
        align4(buf)
        primary_off = len(buf)
        buf.extend(make_exec_block(primary_code))

    # VendorInfo sList (0x01 vendor, 0x03 rev, 0x04 part, 0xFF end)
    align4(buf)
    vendor_list_off = len(buf)
    buf.extend(b"\x00" * 16)
    v_id_off = len(buf)
    buf.extend(cstr(args.vendor))
    v_rev_off = len(buf)
    buf.extend(cstr(rev_str))
    v_part_off = len(buf)
    buf.extend(cstr(args.part))
    buf[vendor_list_off : vendor_list_off + 4] = make_slist_entry(0x01, v_id_off, vendor_list_off)
    buf[vendor_list_off + 4 : vendor_list_off + 8] = make_slist_entry(0x03, v_rev_off, vendor_list_off + 4)
    buf[vendor_list_off + 8 : vendor_list_off + 12] = make_slist_entry(0x04, v_part_off, vendor_list_off + 8)
    buf[vendor_list_off + 12 : vendor_list_off + 16] = make_imm_entry(0xFF, 0)

    secondary_off = 0
    if secondary_code:
        align4(buf)
        secondary_off = len(buf)
        buf.extend(make_exec_block(secondary_code))

    # Populate Board sResource list
    p = board_off
    for sid in board_entries:
        if sid == 0x01:
            buf[p : p + 4] = make_slist_entry(0x01, board_type_off, p)
        elif sid == 0x02:
            buf[p : p + 4] = make_slist_entry(0x02, board_name_off, p)
        elif sid == 0x20:
            buf[p : p + 4] = make_imm_entry(0x20, board_id)
        elif sid == 0x22:
            buf[p : p + 4] = make_slist_entry(0x22, primary_off, p)
        elif sid == 0x24:
            buf[p : p + 4] = make_slist_entry(0x24, vendor_list_off, p)
        elif sid == 0x26:
            buf[p : p + 4] = make_slist_entry(0x26, secondary_off, p)
        elif sid == 0xFF:
            buf[p : p + 4] = make_imm_entry(0xFF, 0)
        p += 4

    # ------------------------------------------------------------------
    # Functional sResource (id = 0x80)
    # ------------------------------------------------------------------
    align4(buf)
    func_entries = [0x01, 0x02]
    if driver_bin:
        func_entries.append(0x04)
    if bootrec_code:
        func_entries.append(0x06)
    func_entries.extend([0x07, 0x08, 0x0A, 0x0B, 0xFF])

    func_off = len(buf)
    buf.extend(b"\x00" * (4 * len(func_entries)))

    func_type_off = len(buf)
    buf.extend(struct.pack(">HHHH", cat, ctype, drsw, drhw))

    func_name_off = len(buf)
    buf.extend(cstr(args.func_name))

    drvr_dir_off = 0
    if driver_bin:
        align4(buf)
        drvr_dir_off = len(buf)
        buf.extend(b"\x00" * 8)  # [0x02=sMacOS68020, 0xFF=End]
        drvr_sblock_off = len(buf)
        drvr_pad = driver_bin + (b"\x00" * ((2 - len(driver_bin) % 2) % 2))
        buf.extend(struct.pack(">I", 4 + len(drvr_pad)))
        buf.extend(drvr_pad)
        buf[drvr_dir_off : drvr_dir_off + 4] = make_slist_entry(0x02, drvr_sblock_off, drvr_dir_off)
        buf[drvr_dir_off + 4 : drvr_dir_off + 8] = make_imm_entry(0xFF, 0)

    bootrec_off = 0
    if bootrec_code:
        align4(buf)
        bootrec_off = len(buf)
        buf.extend(make_exec_block(bootrec_code))

    align4(buf)
    minor_base_off = len(buf)
    buf.extend(struct.pack(">I", 0))
    minor_len_off = len(buf)
    buf.extend(struct.pack(">I", minor_len))

    p = func_off
    for sid in func_entries:
        if sid == 0x01:
            buf[p : p + 4] = make_slist_entry(0x01, func_type_off, p)
        elif sid == 0x02:
            buf[p : p + 4] = make_slist_entry(0x02, func_name_off, p)
        elif sid == 0x04:
            buf[p : p + 4] = make_slist_entry(0x04, drvr_dir_off, p)
        elif sid == 0x06:
            buf[p : p + 4] = make_slist_entry(0x06, bootrec_off, p)
        elif sid == 0x07:
            buf[p : p + 4] = make_imm_entry(0x07, flags)
        elif sid == 0x08:
            buf[p : p + 4] = make_imm_entry(0x08, 1)
        elif sid == 0x0A:
            buf[p : p + 4] = make_slist_entry(0x0A, minor_base_off, p)
        elif sid == 0x0B:
            buf[p : p + 4] = make_slist_entry(0x0B, minor_len_off, p)
        elif sid == 0xFF:
            buf[p : p + 4] = make_imm_entry(0xFF, 0)
        p += 4

    # Populate sRsrcDir (when --vid-driver is given: 0x80=640x480, 0x81=800x600, 0x82=.PanoQD, 0x83=512x384)
    if vid_driver_bin:
        align4(buf)
        vid_type_off = len(buf)
        buf.extend(struct.pack(">HHHH", 0x0003, 0x0001, 0x0001, vid_drhw))
        vid_name_off = len(buf)
        buf.extend(cstr("Display_Video_Pano"))

        align4(buf)
        vid_drvr_dir_off = len(buf)
        buf.extend(b"\x00" * 8)
        vid_sblock_off = len(buf)
        vid_pad = vid_driver_bin + (b"\x00" * ((2 - len(vid_driver_bin) % 2) % 2))
        buf.extend(struct.pack(">I", 4 + len(vid_pad)))
        buf.extend(vid_pad)
        buf[vid_drvr_dir_off : vid_drvr_dir_off + 4] = make_slist_entry(0x02, vid_sblock_off, vid_drvr_dir_off)
        buf[vid_drvr_dir_off + 4 : vid_drvr_dir_off + 8] = make_imm_entry(0xFF, 0)

        align4(buf)
        vid_minor_base_off = len(buf)
        buf.extend(struct.pack(">I", 0))
        vid_minor_len_off = len(buf)
        buf.extend(struct.pack(">I", 0x00100000))

        align4(buf)
        gamma_dir_off = len(buf)
        buf.extend(b"\x00" * 8)
        gamma_sblock_off = len(buf)
        buf.extend(make_gamma_sblock(vid_drhw))
        buf[gamma_dir_off : gamma_dir_off + 4] = make_slist_entry(0x80, gamma_sblock_off, gamma_dir_off)
        buf[gamma_dir_off + 4 : gamma_dir_off + 8] = make_imm_entry(0xFF, 0)

        vid640_off = append_video_func_sresource(
            buf, 640, 480, (80, 160, 320, 640, 1280),
            vid_type_off, vid_name_off, vid_drvr_dir_off,
            vid_minor_base_off, vid_minor_len_off, gamma_dir_off,
        )
        vid800_off = append_video_func_sresource(
            buf, 800, 600, (112, 208, 400, 800, 1600),
            vid_type_off, vid_name_off, vid_drvr_dir_off,
            vid_minor_base_off, vid_minor_len_off, gamma_dir_off,
        )
        vid512_off = append_video_func_sresource(
            buf, 512, 384, (64, 128, 256, 512, 1024),
            vid_type_off, vid_name_off, vid_drvr_dir_off,
            vid_minor_base_off, vid_minor_len_off, gamma_dir_off,
        )

        buf[0:4] = make_slist_entry(0x01, board_off, 0)
        buf[4:8] = make_slist_entry(0x80, vid640_off, 4)
        buf[8:12] = make_slist_entry(0x81, vid800_off, 8)
        buf[12:16] = make_slist_entry(0x82, func_off, 12)
        buf[16:20] = make_slist_entry(0x83, vid512_off, 16)
        buf[20:24] = make_imm_entry(0xFF, 0)
    else:
        buf[0:4] = make_slist_entry(0x01, board_off, 0)
        buf[4:8] = make_slist_entry(0x80, func_off, 4)
        buf[8:12] = make_imm_entry(0xFF, 0)

    # ------------------------------------------------------------------
    # Align and append 20-byte Apple FHeader at very end of Decl ROM
    # ------------------------------------------------------------------
    align4(buf)
    fh_off = len(buf)
    total_len = fh_off + 20
    if vid_driver_bin and total_len > 32768:
        print(f"ERROR: Slot C Decl ROM size {total_len} B exceeds 32768 B 24-bit window", file=sys.stderr)
        return 1
    dir_rel = (srsrc_dir_off - fh_off) & 0xFFFFFF
    buf.extend(struct.pack(">IIIBBIBB", dir_rel, total_len, 0, 1, 1, 0x5A932BC7, 0, 0x0F))

    crc = apple_decl_crc(buf)
    buf[fh_off + 8 : fh_off + 12] = struct.pack(">I", crc)

    # Self-verify CRC
    verify = bytearray(buf)
    verify[fh_off + 8 : fh_off + 12] = b"\x00\x00\x00\x00"
    if apple_decl_crc(verify) != crc:
        print("ERROR: Decl ROM CRC self-check failed", file=sys.stderr)
        return 1

    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "wb") as fh:
        fh.write(buf)

    print(f"Generated {args.output}: {total_len} bytes, dir_rel=0x{dir_rel:06X}, fhCRC=0x{crc:08X}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
