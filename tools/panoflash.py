#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unified Network Flash & Discovery Utility for PanoVNC (G1 & G2 Rev A/B/C).

Supports:
  1. Panologic factory TNP/EP0 UDP protocol (:8320 source -> :8321 DGRAM discovery,
     :8321 reliable stream) for backing up factory images and initial G1 installs.
  2. Native PanoVNC UDP :5054 flash protocol (zero HTTP server) for upgrading
     gateware and/or application firmware (.ptfw) with strict MultiBoot & G2
     Golden/Factory-MAC protected-sector enforcement.
"""

from __future__ import annotations

import argparse
import hashlib
import pathlib
import select
import socket
import struct
import sys
import time
import zlib

# PanoVNC UDP :5054 constants (matches fw/net/net_ctrl.h)
PV_UDP_PORT = 5054
PV_CMD_DISCOVER = 0x01
PV_CMD_FLASH_READ = 0x30
PV_CMD_FLASH_BEG = 0x31
PV_CMD_FLASH_DAT = 0x32
PV_CMD_FLASH_CMT = 0x33
PV_CMD_REBOOT = 0x34
PV_HDR_FMT = "<2sBBIII"
PV_HDR_SIZE = struct.calcsize(PV_HDR_FMT)

SYS_ID_G1 = 0x50560001
SYS_ID_G2 = 0x50560002
SYS_ID_G2C = 0x50560102

BOARD_SLOTS = {
    "g1": {
        "sys_id": SYS_ID_G1,
        "name": "G1 (XC3S1600E)",
        "gw_off": 0x000000, "gw_max": 0x0C0000,
        "app_off": 0x0C0000, "app_max": 0x030000,
        "ptcf_off": 0x0F0000,
    },
    "g2": {
        "sys_id": SYS_ID_G2,
        "name": "G2 Rev A/B (XC6SLX150)",
        "gw_off": 0x480000, "gw_max": 0x440000,
        "app_off": 0x900000, "app_max": 0x040000,
        "ptcf_off": 0x940000,
    },
    "g2c": {
        "sys_id": SYS_ID_G2C,
        "name": "G2 Rev C (XC6SLX100)",
        "gw_off": 0x280000, "gw_max": 0x330000,
        "app_off": 0x5B0000, "app_max": 0x040000,
        "ptcf_off": 0x5F0000,
    },
}

# Panologic factory TNP / EP0 constants (:8320 source -> :8321 target)
TNP_DISCOVER_SRC_PORT = 8320
TNP_STREAM_PORT = 8321
TNP_DISCOVER_PORT = TNP_STREAM_PORT

TNP_FLAG_SYN = 0x80
TNP_FLAG_ACK = 0x40
TNP_FLAG_NACK = 0x20
TNP_FLAG_RST = 0x10
TNP_FLAG_DGRAM = 0x08

EP0_OP_CFG_READ = 0
EP0_OP_CFG_WRITE = 1
EP0_OP_CFG_READ_RESP = 2
EP0_OP_MEM_READ = 3
EP0_OP_MEM_WRITE = 4
EP0_OP_MEM_READ_RESP = 5

PTFW_MAGIC = 0x57465450  # "PTFW"
PTFW_HEADER_SIZE = 32
PTCF_MAGIC = 0x46435450  # "PTCF"
PTCF_VERSION = 1


def board_from_sys_id(sys_id: int) -> str:
    if sys_id == SYS_ID_G2:
        return "g2"
    if sys_id == SYS_ID_G2C:
        return "g2c"
    return "g1"


def validate_protected_write(board: str, offset: int, size: int) -> None:
    if board not in BOARD_SLOTS:
        raise ValueError(f"Unknown board {board!r}")
    if size <= 0:
        raise ValueError("Write size must be positive")
    s = BOARD_SLOTS[board]
    if offset == s["gw_off"] and size <= s["gw_max"]:
        return
    if offset == s["app_off"] and size <= s["app_max"]:
        return
    raise ValueError(
        f"Refusing protected flash write for {s['name']}: offset=0x{offset:06X} size=0x{size:X} "
        f"(allowed: gateware @ 0x{s['gw_off']:06X}..0x{s['gw_off']+s['gw_max']-1:06X}, "
        f"app @ 0x{s['app_off']:06X}..0x{s['app_off']+s['app_max']-1:06X})"
    )


def fmt_ip(u32: int) -> str:
    return ".".join(str((u32 >> s) & 0xFF) for s in (24, 16, 8, 0))


def parse_mac_str(s: str) -> bytes:
    parts = s.strip().replace("-", ":").split(":")
    if len(parts) != 6:
        raise ValueError(f"Invalid MAC address: {s!r}")
    out = bytes(int(p, 16) for p in parts)
    if (out[0] & 0x01) != 0 or out == b"\x00" * 6:
        raise ValueError(f"Invalid unicast non-zero MAC address: {s!r}")
    return out


def fmt_mac(b: bytes) -> str:
    return ":".join(f"{x:02X}" for x in b[:6])


def validate_gateware(data: bytes, max_bytes: int = BOARD_SLOTS["g1"]["gw_max"]) -> None:
    if len(data) < 64 or len(data) > max_bytes:
        raise ValueError(f"Gateware size {len(data)} out of range [64, {max_bytes}]")
    if b"\xaa\x99\x55\x66" not in data[:256]:
        raise ValueError("Gateware image missing Xilinx sync word 0xAA995566 (pass build/gateware*.bin, not .bit)")


def _lz4_decompress_block(src: bytes, expected_len: int) -> bytes:
    out = bytearray()
    i = 0
    n = len(src)
    while i < n:
        token = src[i]
        i += 1
        lit_len = token >> 4
        if lit_len == 15:
            while True:
                b = src[i]
                i += 1
                lit_len += b
                if b != 255:
                    break
        out.extend(src[i:i + lit_len])
        i += lit_len
        if i >= n:
            break
        offset = struct.unpack_from("<H", src, i)[0]
        i += 2
        if offset == 0 or offset > len(out):
            raise ValueError(f"Invalid LZ4 offset {offset}")
        match_len = (token & 0x0F) + 4
        if (token & 0x0F) == 15:
            while True:
                b = src[i]
                i += 1
                match_len += b
                if b != 255:
                    break
        for _ in range(match_len):
            out.append(out[-offset])
    if len(out) != expected_len:
        raise ValueError(f"PTFW LZ4 size mismatch: got {len(out)}, expected {expected_len}")
    return bytes(out)


def validate_ptfw(data: bytes, max_bytes: int = BOARD_SLOTS["g1"]["app_max"]) -> tuple[int, int]:
    if len(data) < PTFW_HEADER_SIZE or len(data) > max_bytes:
        raise ValueError(f"App image size {len(data)} out of range [{PTFW_HEADER_SIZE}, {max_bytes}]")
    magic, ver, flags, comp_sz, uncomp_sz, load_addr, entry_addr, pay_crc, hdr_crc = struct.unpack(
        "<IHHIIIIII", data[:PTFW_HEADER_SIZE]
    )
    if magic != PTFW_MAGIC or ver != 1:
        raise ValueError(f"Invalid PTFW magic/version (0x{magic:08X} v{ver})")
    if (zlib.crc32(data[:PTFW_HEADER_SIZE - 4]) & 0xFFFFFFFF) != hdr_crc:
        raise ValueError("PTFW header CRC32 mismatch")
    if comp_sz == 0 or PTFW_HEADER_SIZE + comp_sz != len(data):
        raise ValueError(f"PTFW length mismatch (hdr comp_size={comp_sz}, file={len(data)})")
    if uncomp_sz == 0 or uncomp_sz > 0x100000 or (load_addr & 3) != 0 or entry_addr < load_addr:
        raise ValueError("Invalid PTFW uncomp_size/load/entry metadata")
    payload = data[PTFW_HEADER_SIZE:]
    raw = _lz4_decompress_block(payload, uncomp_sz) if (flags & 1) else payload
    if (zlib.crc32(raw) & 0xFFFFFFFF) != pay_crc:
        raise ValueError("PTFW decompressed payload CRC32 mismatch")
    return comp_sz, uncomp_sz


def build_ptcf_v1(mac: bytes, flags: int = 0, ip: int = 0, mask: int = 0, gw: int = 0) -> bytes:
    if len(mac) != 6 or (mac[0] & 0x01) != 0 or mac == b"\x00" * 6:
        raise ValueError("Invalid MAC for PTCF")
    head = struct.pack("<IHH6sHIII", PTCF_MAGIC, PTCF_VERSION, flags, mac, 0, ip, mask, gw)
    crc = zlib.crc32(head) & 0xFFFFFFFF
    return head + struct.pack("<I", crc)


# ---------------------------------------------------------------------------
# Panologic TNP / EP0 Codec (:8320 / :8321)
# ---------------------------------------------------------------------------
def tnp_pack_hdr(flags: int, seq: int, ack: int, param: int = 0) -> bytes:
    w1 = ((seq & 0xFFF) << 4) | ((ack >> 8) & 0xF)
    w2 = ((ack & 0xFF) << 8) | ((param >> 16) & 0xFF)
    w3 = param & 0xFFFF
    return struct.pack(">BBHHH", 1, flags & 0xFF, w1, w2, w3)


def tnp_unpack_hdr(pkt: bytes) -> tuple[int, int, int, int, bytes]:
    if len(pkt) < 8:
        raise ValueError("Short TNP packet")
    ver, flags, w1, w2, w3 = struct.unpack(">BBHHH", pkt[:8])
    if ver != 1:
        raise ValueError(f"Unsupported TNP version {ver}")
    seq = (w1 >> 4) & 0xFFF
    ack = ((w1 & 0xF) << 8) | ((w2 >> 8) & 0xFF)
    param = ((w2 & 0xFF) << 16) | w3
    return flags, seq, ack, param, pkt[8:]


def tnp_seq_sub(a: int, b: int) -> int:
    d = (a - b) & 0xFFF
    return d - 0x1000 if d > 0x7FF else d


def tnp_pack_ep_msg(ep: int, payload: bytes) -> bytes:
    hdr = ((ep & 0x1F) << 11) | (len(payload) & 0x7FF)
    return struct.pack(">H", hdr) + payload


def tnp_unpack_ep_msgs(buf: bytes) -> list[tuple[int, bytes]]:
    out = []
    pos = 0
    while pos + 2 <= len(buf):
        hdr = struct.unpack(">H", buf[pos:pos + 2])[0]
        pos += 2
        ep = (hdr >> 11) & 0x1F
        mlen = hdr & 0x7FF
        if pos + mlen > len(buf):
            break
        out.append((ep, buf[pos:pos + mlen]))
        pos += mlen
    return out


def ep0_pack_msg(op: int, addr: int, tid: int, words: list[int] | None = None) -> bytes:
    nwords = len(words) if words else 1
    if nwords < 1 or nwords > 16:
        raise ValueError("EP0 nwords must be 1..16")
    b0 = ((op & 0xF) << 4) | ((nwords - 1) & 0xF)
    hdr = struct.pack(">BBBBH", b0, (addr >> 16) & 0xFF, (addr >> 8) & 0xFF, addr & 0xFF, tid & 0xFFFF)
    if words and op in (EP0_OP_CFG_WRITE, EP0_OP_MEM_WRITE):
        hdr += struct.pack(f">{len(words)}I", *(w & 0xFFFFFFFF for w in words))
    return hdr


def ep0_unpack_msg(msg: bytes) -> tuple[int, int, int, list[int]]:
    if len(msg) < 6:
        raise ValueError("Short EP0 message")
    b0, a2, a1, a0, tid = struct.unpack(">BBBBH", msg[:6])
    op = (b0 >> 4) & 0xF
    nwords = (b0 & 0xF) + 1
    addr = (a2 << 16) | (a1 << 8) | a0
    words: list[int] = []
    pos = 6
    while len(words) < nwords and pos + 4 <= len(msg):
        words.append(struct.unpack(">I", msg[pos:pos + 4])[0])
        pos += 4
    return op, addr, tid, words


class FactoryTnpClient:
    """Clean-room Panologic TNP stream + EP0 register client (UDP :8321)."""

    def __init__(self, host: str, port: int = TNP_STREAM_PORT, timeout: float = 2.0):
        self.host = host
        self.port = port
        self.timeout = timeout
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(0.25)
        self.tx_seq = 0
        self.rx_seq = 0
        self.tid = 1
        self.connected = False
        self._stash: list[tuple[int, bytes]] = []

    def close(self) -> None:
        if self.connected:
            try:
                self.sock.sendto(tnp_pack_hdr(TNP_FLAG_RST, self.tx_seq, self.rx_seq), (self.host, self.port))
            except OSError:
                pass
            self.connected = False
        self.sock.close()

    def connect(self) -> None:
        deadline = time.monotonic() + self.timeout
        syn_seq = self.tx_seq
        while time.monotonic() < deadline:
            self.sock.sendto(tnp_pack_hdr(TNP_FLAG_SYN, syn_seq, 0), (self.host, self.port))
            try:
                raw, _ = self.sock.recvfrom(2048)
            except socket.timeout:
                continue
            try:
                flags, rseq, _rack, _, _ = tnp_unpack_hdr(raw)
            except ValueError:
                continue
            if (flags & (TNP_FLAG_SYN | TNP_FLAG_ACK)) == (TNP_FLAG_SYN | TNP_FLAG_ACK):
                self.tx_seq = (syn_seq + 1) & 0xFFF
                self.rx_seq = rseq
                self.sock.sendto(tnp_pack_hdr(TNP_FLAG_ACK, self.tx_seq, self.rx_seq), (self.host, self.port))
                self.connected = True
                return
            if flags & TNP_FLAG_RST:
                raise RuntimeError("Peer rejected TNP connection (RST)")
            self.sock.sendto(tnp_pack_hdr(TNP_FLAG_RST, syn_seq, 0), (self.host, self.port))
        raise TimeoutError(f"TNP SYN timeout connecting to {self.host}:{self.port}")

    def _recv_tnp_step(self, pkt_seq: int, acked: bool, wait_until: float) -> tuple[bool, list[tuple[int, bytes]]]:
        self.sock.settimeout(max(0.02, wait_until - time.monotonic()))
        raw, _ = self.sock.recvfrom(2048)
        flags, rseq, rack, _, payload = tnp_unpack_hdr(raw)
        if flags & TNP_FLAG_RST:
            self.connected = False
            raise RuntimeError("Peer sent TNP RST")
        if not acked and (flags & TNP_FLAG_ACK) and tnp_seq_sub(rack, pkt_seq) >= 0:
            acked = True
        if not payload:
            return acked, []
        diff = tnp_seq_sub(rseq, self.rx_seq)
        if diff == 1:
            self.rx_seq = rseq
            self.sock.sendto(tnp_pack_hdr(TNP_FLAG_ACK, self.tx_seq, self.rx_seq), (self.host, self.port))
            return acked, tnp_unpack_ep_msgs(payload)
        if diff <= 0:
            self.sock.sendto(tnp_pack_hdr(TNP_FLAG_ACK, self.tx_seq, self.rx_seq), (self.host, self.port))
        else:
            self.sock.sendto(
                tnp_pack_hdr(TNP_FLAG_NACK, self.tx_seq, (self.rx_seq + 1) & 0xFFF), (self.host, self.port)
            )
        return acked, []

    def _ep0_tx_rx(self, op: int, addr: int, words: list[int] | None = None, want_resp: bool = False) -> list[int]:
        if not self.connected:
            raise RuntimeError("Not connected")
        tid = self.tid
        self.tid = (self.tid + 1) & 0xFFFF
        req = ep0_pack_msg(op, addr, tid, words)
        seq = self.tx_seq
        self.tx_seq = (seq + 1) & 0xFFF
        pkt = tnp_pack_hdr(TNP_FLAG_ACK, seq, self.rx_seq) + tnp_pack_ep_msg(0, req)

        deadline = time.monotonic() + self.timeout
        acked = False
        matched_rwords: list[int] | None = None
        while time.monotonic() < deadline:
            if not acked:
                self.sock.sendto(pkt, (self.host, self.port))
            wait_until = min(deadline, time.monotonic() + 0.25)
            while time.monotonic() < wait_until:
                if want_resp:
                    if matched_rwords is None:
                        for idx, (ep, emsg) in enumerate(self._stash):
                            if ep != 0:
                                continue
                            rop, _raddr, rtid, rwords = ep0_unpack_msg(emsg)
                            if rtid == tid and rop in (EP0_OP_CFG_READ_RESP, EP0_OP_MEM_READ_RESP):
                                self._stash.pop(idx)
                                matched_rwords = rwords
                                break
                    if acked and matched_rwords is not None:
                        return matched_rwords
                elif acked:
                    return []
                try:
                    acked, msgs = self._recv_tnp_step(seq, acked, wait_until)
                except (socket.timeout, ValueError):
                    break
                for ep, emsg in msgs:
                    if ep != 0:
                        self._stash.append((ep, emsg))
                        continue
                    rop, _raddr, rtid, rwords = ep0_unpack_msg(emsg)
                    if want_resp and matched_rwords is None and rtid == tid and rop in (
                        EP0_OP_CFG_READ_RESP, EP0_OP_MEM_READ_RESP
                    ):
                        matched_rwords = rwords
                    else:
                        self._stash.append((ep, emsg))
                if want_resp and acked and matched_rwords is not None:
                    return matched_rwords
                if not want_resp and acked:
                    return []
        raise TimeoutError(f"EP0 timeout op={op} addr=0x{addr:X} tid={tid}")

    def cfg_read(self, reg: int) -> int:
        res = self._ep0_tx_rx(EP0_OP_CFG_READ, reg, want_resp=True)
        return res[0] if res else 0

    def mem_read(self, addr: int) -> int:
        res = self._ep0_tx_rx(EP0_OP_MEM_READ, addr, want_resp=True)
        return res[0] if res else 0

    def mem_write(self, addr: int, val: int) -> None:
        self._ep0_tx_rx(EP0_OP_MEM_WRITE, addr, [val & 0xFFFFFFFF], want_resp=False)

    def get_mac(self) -> bytes:
        hi = self.cfg_read(0x10)
        lo = self.cfg_read(0x11)
        return struct.pack(">HI", hi & 0xFFFF, lo & 0xFFFFFFFF)

    def spi_read_word(self, word_addr: int) -> int:
        self.mem_write(0x5001, 0x80000000 | (word_addr & 0xFFFFFF))
        return self.mem_read(0x5000)

    def spi_read_words(self, start_word: int, count: int, batch: int = 32) -> list[int]:
        if not self.connected:
            raise RuntimeError("Not connected")
        batch = max(1, min(64, int(batch)))
        out: list[int] = []
        pos = 0
        while pos < count:
            n = min(batch, count - pos)
            tid_to_idx: dict[int, int] = {}
            ep_chunks = bytearray()
            for i in range(n):
                waddr = 0x80000000 | ((start_word + pos + i) & 0xFFFFFF)
                tid_w = self.tid
                self.tid = (self.tid + 1) & 0xFFFF
                tid_r = self.tid
                self.tid = (self.tid + 1) & 0xFFFF
                tid_to_idx[tid_r] = i
                ep_chunks.extend(tnp_pack_ep_msg(0, ep0_pack_msg(EP0_OP_MEM_WRITE, 0x5001, tid_w, [waddr])))
                ep_chunks.extend(tnp_pack_ep_msg(0, ep0_pack_msg(EP0_OP_MEM_READ, 0x5000, tid_r, None)))
            seq = self.tx_seq
            self.tx_seq = (seq + 1) & 0xFFF
            pkt = tnp_pack_hdr(TNP_FLAG_ACK, seq, self.rx_seq) + bytes(ep_chunks)
            results: list[int | None] = [None] * n
            remaining = n
            deadline = time.monotonic() + max(self.timeout, 3.0)
            acked = False
            while (remaining > 0 or not acked) and time.monotonic() < deadline:
                if not acked:
                    self.sock.sendto(pkt, (self.host, self.port))
                wait_until = min(deadline, time.monotonic() + 0.25)
                while (remaining > 0 or not acked) and time.monotonic() < wait_until:
                    try:
                        acked, msgs = self._recv_tnp_step(seq, acked, wait_until)
                    except (socket.timeout, ValueError):
                        break
                    for ep, emsg in msgs:
                        if ep != 0:
                            self._stash.append((ep, emsg))
                            continue
                        rop, _raddr, rtid, rwords = ep0_unpack_msg(emsg)
                        if rop == EP0_OP_MEM_READ_RESP and rtid in tid_to_idx and rwords:
                            ridx = tid_to_idx[rtid]
                            if results[ridx] is None:
                                results[ridx] = rwords[0]
                                remaining -= 1
                        else:
                            self._stash.append((ep, emsg))
            if remaining > 0:
                raise TimeoutError(f"Batched SPI read timeout at word 0x{start_word + pos:06X}")
            out.extend(int(x) for x in results)  # type: ignore[arg-type]
            pos += n
        return out

    def spi_write_word(self, word_addr: int, word_val: int) -> None:
        tid_w = self.tid
        self.tid = (self.tid + 1) & 0xFFFF
        tid_d = self.tid
        self.tid = (self.tid + 1) & 0xFFFF
        chunks = (
            tnp_pack_ep_msg(0, ep0_pack_msg(EP0_OP_MEM_WRITE, 0x5001, tid_w, [0x80000000 | (word_addr & 0xFFFFFF)]))
            + tnp_pack_ep_msg(0, ep0_pack_msg(EP0_OP_MEM_WRITE, 0x5000, tid_d, [word_val & 0xFFFFFFFF]))
        )
        seq = self.tx_seq
        self.tx_seq = (seq + 1) & 0xFFF
        pkt = tnp_pack_hdr(TNP_FLAG_ACK, seq, self.rx_seq) + chunks
        deadline = time.monotonic() + self.timeout
        acked = False
        while not acked and time.monotonic() < deadline:
            self.sock.sendto(pkt, (self.host, self.port))
            wait_until = min(deadline, time.monotonic() + 0.25)
            while not acked and time.monotonic() < wait_until:
                try:
                    acked, msgs = self._recv_tnp_step(seq, acked, wait_until)
                except (socket.timeout, ValueError):
                    break
                if msgs:
                    self._stash.extend(msgs)
        if not acked:
            raise TimeoutError("EP0 SPI write timeout")

    def spi_erase_sector(self, word_addr: int, wait_s: float = 6.0) -> None:
        self.mem_write(0x5001, 0x80000000 | (word_addr & 0xFFFFFF))
        self.mem_write(0x5002, 0x00000000)
        time.sleep(0.02 if self.host == "127.0.0.1" else 3.0)
        deadline = time.monotonic() + wait_s
        while time.monotonic() < deadline:
            if self.spi_read_word(word_addr) == 0xFFFFFFFF:
                return
            time.sleep(0.1)
        raise TimeoutError(f"Factory SPI erase timeout at word 0x{word_addr:06X}")


# ---------------------------------------------------------------------------
# PanoVNC UDP :5054 Native RPC Helpers
# ---------------------------------------------------------------------------
def pv_udp_call(sock: socket.socket, host: str, port: int, cmd: int,
                arg0: int = 0, arg1: int = 0, payload: bytes = b"",
                seq: int = 1, retries: int = 4, timeout_s: float = 1.0) -> tuple[int, int, int, bytes]:
    pkt = struct.pack(PV_HDR_FMT, b"PT", cmd, 0, seq, arg0, arg1) + payload
    for _ in range(retries):
        sock.sendto(pkt, (host, port))
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            sock.settimeout(max(0.05, deadline - time.monotonic()))
            try:
                data, _ = sock.recvfrom(2048)
            except socket.timeout:
                break
            if len(data) < PV_HDR_SIZE:
                continue
            magic, rcmd, status, rseq, rarg0, rarg1 = struct.unpack(PV_HDR_FMT, data[:PV_HDR_SIZE])
            if magic == b"pt" and rcmd == cmd and rseq == seq:
                return status, rarg0, rarg1, data[PV_HDR_SIZE:]
    raise TimeoutError(f"PanoVNC UDP timeout cmd=0x{cmd:02X} host={host}:{port}")


def probe_panovnc(host: str, port: int = PV_UDP_PORT, timeout: float = 1.5) -> dict | None:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        st, sys_id, rdid, pay = pv_udp_call(
            sock, host, port, PV_CMD_DISCOVER, seq=1, retries=2, timeout_s=timeout / 2.0
        )
        if st != 0 or len(pay) < 32:
            return None
        mac = fmt_mac(pay[0:6])
        rd_tap, link, ip, mask, gw, uptime_us, rx_cnt, tx_cnt = struct.unpack("<BBIIIIII", pay[6:32])
        board = board_from_sys_id(sys_id)
        return {
            "proto": "panovnc",
            "board": board,
            "board_name": BOARD_SLOTS[board]["name"],
            "sys_id": sys_id,
            "rdid": rdid,
            "mac": mac,
            "rd_tap": rd_tap,
            "link": bool(link),
            "ip": fmt_ip(ip),
            "mask": fmt_ip(mask),
            "gw": fmt_ip(gw),
            "uptime_ms": uptime_us / 1000.0,
            "rx_cnt": rx_cnt,
            "tx_cnt": tx_cnt,
        }
    except Exception:
        return None
    finally:
        sock.close()


def _probe_factory_strict(host: str, port: int = TNP_STREAM_PORT, timeout: float = 2.0) -> dict:
    cli = FactoryTnpClient(host, port=port, timeout=timeout)
    try:
        cli.connect()
        board_id = cli.cfg_read(0)
        fpga_rev = cli.cfg_read(1)
        mac = cli.get_mac()
        spi0 = cli.spi_read_word(0)
        return {
            "proto": "factory",
            "board_id": board_id,
            "fpga_rev": fpga_rev,
            "mac": fmt_mac(mac),
            "spi0": spi0,
        }
    finally:
        cli.close()


def probe_factory(host: str, port: int = TNP_STREAM_PORT, timeout: float = 2.0) -> dict | None:
    try:
        return _probe_factory_strict(host, port=port, timeout=timeout)
    except Exception:
        return None


# ---------------------------------------------------------------------------
# Subcommands
# ---------------------------------------------------------------------------
def cmd_discover(args: argparse.Namespace) -> int:
    pv_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    tnp_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    tnp_sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    if args.tnp_discover_src_port > 0 and args.broadcast != "127.0.0.1":
        try:
            tnp_sock.bind(("", args.tnp_discover_src_port))
        except OSError:
            pass
    for s in (pv_sock, tnp_sock):
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        s.settimeout(0.05)

    pv_pkt = struct.pack(PV_HDR_FMT, b"PT", PV_CMD_DISCOVER, 0, 1, 0, 0)
    tnp_pkt = tnp_pack_hdr(TNP_FLAG_DGRAM, 0x123, 0) + tnp_pack_ep_msg(0, b"\x00\x00\x00\x00\x00\x01")

    seen_pv: set[str] = set()
    seen_factory: set[str] = set()
    now = time.monotonic()
    end = now + args.timeout
    next_probe = now
    while now < end:
        if now >= next_probe:
            pv_sock.sendto(pv_pkt, (args.broadcast, args.udp_port))
            tnp_sock.sendto(tnp_pkt, (args.broadcast, args.tnp_discover_port))
            next_probe = now + 0.5
        wait_s = min(0.05, max(0.005, end - now))
        readable, _, _ = select.select([pv_sock, tnp_sock], [], [], wait_s)
        for sock in readable:
            try:
                data, addr = sock.recvfrom(2048)
            except OSError:
                continue
            ip = addr[0]
            if sock is pv_sock and len(data) >= PV_HDR_SIZE + 32 and data[:2] == b"pt" and ip not in seen_pv:
                _, _, _, _, sys_id, rdid = struct.unpack(PV_HDR_FMT, data[:PV_HDR_SIZE])
                mac = fmt_mac(data[PV_HDR_SIZE:PV_HDR_SIZE + 6])
                board = board_from_sys_id(sys_id)
                seen_pv.add(ip)
                print(f"{ip:15s}  proto=panovnc  board={board}  mac={mac}  rdid=0x{rdid:06X}")
            elif sock is tnp_sock and ip not in seen_factory:
                try:
                    flags, _seq, _ack, _p, pay = tnp_unpack_hdr(data)
                except ValueError:
                    continue
                if not (flags & TNP_FLAG_DGRAM):
                    continue
                for ep, emsg in tnp_unpack_ep_msgs(pay):
                    if ep == 0:
                        try:
                            rop, _raddr, _rtid, rwords = ep0_unpack_msg(emsg)
                        except ValueError:
                            continue
                        if rop == EP0_OP_CFG_READ_RESP:
                            seen_factory.add(ip)
                            bid = f", board_id=0x{rwords[0]:08X}" if rwords else ""
                            print(f"{ip:15s}  proto=factory   (TNP :8321{bid})")
                            break
        now = time.monotonic()

    pv_sock.close()
    tnp_sock.close()
    return 0 if (seen_pv or seen_factory) else 1


def cmd_probe(args: argparse.Namespace) -> int:
    mode = args.proto
    if mode in ("auto", "panovnc"):
        res = probe_panovnc(args.host, args.udp_port)
        if res is not None:
            print(f"Protocol: PanoVNC (UDP :{args.udp_port})")
            print(f"  Board: {res['board_name']} (SYS_ID=0x{res['sys_id']:08X})")
            print(f"  MAC:   {res['mac']}")
            print(f"  RDID:  0x{res['rdid']:06X}  Link={res['link']}  TAP={res['rd_tap']}")
            return 0
        if mode == "panovnc":
            print(f"ERROR: {args.host}:{args.udp_port} did not respond to PanoVNC UDP discover", file=sys.stderr)
            return 1
    if mode in ("auto", "factory"):
        res_fac = probe_factory(args.host, args.tnp_port)
        if res_fac is not None:
            print("Protocol: Panologic Factory TNP (:8321)")
            print(f"  Board ID: 0x{res_fac['board_id']:08X}  FPGA Rev: 0x{res_fac['fpga_rev']:08X}")
            print(f"  MAC:      {res_fac['mac']}")
            print(f"  SPI[0]:   0x{res_fac['spi0']:08X}")
            return 0
    print(f"ERROR: {args.host} unreachable via PanoVNC UDP :{args.udp_port} or Factory TNP :{args.tnp_port}",
          file=sys.stderr)
    return 1


def detect_proto(args: argparse.Namespace) -> str:
    if args.proto != "auto":
        return args.proto
    if probe_panovnc(args.host, args.udp_port, timeout=1.0) is not None:
        return "panovnc"
    if probe_factory(args.host, args.tnp_port, timeout=1.5) is not None:
        return "factory"
    raise RuntimeError(f"{args.host} unreachable via PanoVNC UDP or Factory TNP")


def _write_backup_report(out_path: pathlib.Path, data: bytes, host: str, mac: str, proto: str) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(data)
    crc = zlib.crc32(data) & 0xFFFFFFFF
    sha = hashlib.sha256(data).hexdigest()
    print(f"\n[{host}] Backup saved ({proto}): {out_path} ({len(data)} B, MAC={mac})")
    print(f"[{host}]   CRC32=0x{crc:08X}  SHA256={sha}")


def backup_via_panovnc(args: argparse.Namespace, out_path: pathlib.Path, offset: int, size: int) -> int:
    info = probe_panovnc(args.host, args.udp_port)
    if info is None:
        raise RuntimeError(f"{args.host}:{args.udp_port} unreachable")
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    buf = bytearray()
    seq = 1
    try:
        while len(buf) < size:
            chunk = min(512, size - len(buf))
            st, _, _, pay = pv_udp_call(
                sock, args.host, args.udp_port, PV_CMD_FLASH_READ, offset + len(buf), chunk, seq=seq
            )
            seq += 1
            if st != 0 or len(pay) != chunk:
                raise RuntimeError(f"FLASH_READ failed at 0x{offset + len(buf):06X}: status={st} len={len(pay)}")
            buf.extend(pay)
    finally:
        sock.close()
    _write_backup_report(out_path, bytes(buf), args.host, info["mac"], f"panovnc UDP:{args.udp_port}")
    return 0


def backup_via_factory(args: argparse.Namespace, out_path: pathlib.Path,
                       offset: int, size: int, batch: int) -> int:
    if (offset % 4) != 0 or (size % 4) != 0:
        raise ValueError("Factory SPI backup requires 4-byte aligned offset and size")
    cli = FactoryTnpClient(args.host, port=args.tnp_port, timeout=3.0)
    try:
        cli.connect()
        mac = fmt_mac(cli.get_mac())
        cli.mem_write(0xFC, 0)
        buf = bytearray()
        word_off = offset >> 2
        total_words = size >> 2
        done = 0
        chunk_words = max(1, min(64, batch)) * 16
        while done < total_words:
            nwords = min(chunk_words, total_words - done)
            for w in cli.spi_read_words(word_off + done, nwords, batch=batch):
                buf.extend(struct.pack(">I", w))
            done += nwords
        _write_backup_report(out_path, bytes(buf), args.host, mac, "factory TNP")
        return 0
    finally:
        cli.close()


def _flash_region_panovnc(sock: socket.socket, host: str, port: int,
                          offset: int, blob: bytes, seq: int) -> int:
    crc = zlib.crc32(blob) & 0xFFFFFFFF
    st, _, _, _ = pv_udp_call(sock, host, port, PV_CMD_FLASH_BEG, offset, len(blob), seq=seq)
    seq += 1
    if st != 0:
        raise RuntimeError(f"FLASH_BEGIN rejected (offset=0x{offset:06X}, status={st})")
    pos = 0
    while pos < len(blob):
        chunk = blob[pos:pos + 512]
        st, _, _, _ = pv_udp_call(sock, host, port, PV_CMD_FLASH_DAT, pos, len(chunk), chunk, seq=seq)
        seq += 1
        if st != 0:
            raise RuntimeError(f"FLASH_DATA failed at +0x{pos:X} (status={st})")
        pos += len(chunk)
    st, _, _, _ = pv_udp_call(sock, host, port, PV_CMD_FLASH_CMT, crc, 0, seq=seq, retries=1, timeout_s=90.0)
    seq += 1
    if st != 0:
        raise RuntimeError(f"FLASH_COMMIT failed at 0x{offset:06X} (status={st})")
    return seq


def flash_via_panovnc(args: argparse.Namespace, board: str,
                      gw_data: bytes | None, app_data: bytes | None) -> int:
    s = BOARD_SLOTS[board]
    if args.dry_run:
        print(f"[{args.host}] Dry run OK ({s['name']} UDP :{args.udp_port})")
        return 0
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    seq = 1
    try:
        if gw_data is not None:
            print(f"[{args.host}] Flashing gateware ({len(gw_data)} B) -> 0x{s['gw_off']:06X}...")
            seq = _flash_region_panovnc(sock, args.host, args.udp_port, s["gw_off"], gw_data, seq)
        if app_data is not None:
            print(f"[{args.host}] Flashing PTFW app ({len(app_data)} B) -> 0x{s['app_off']:06X}...")
            seq = _flash_region_panovnc(sock, args.host, args.udp_port, s["app_off"], app_data, seq)
        if args.reboot and gw_data is None:
            st, _, _, _ = pv_udp_call(sock, args.host, args.udp_port, PV_CMD_REBOOT, seq=seq)
            print(f"[{args.host}] Soft reboot -> status={st}")
        elif gw_data is not None:
            print(f"[{args.host}] Gateware updated — power-cycle device to reload FPGA configuration.")
        return 0
    finally:
        sock.close()


def _pad_words_ff(data: bytes) -> bytes:
    rem = len(data) % 4
    return data if rem == 0 else data + (b"\xFF" * (4 - rem))


def flash_via_factory(args: argparse.Namespace, gw_data: bytes | None, app_data: bytes | None) -> int:
    cli = FactoryTnpClient(args.host, port=args.tnp_port, timeout=3.0)
    try:
        cli.connect()
        fpga_rev = cli.cfg_read(1)
        if fpga_rev <= 0x3000C:
            raise RuntimeError(f"Unsupported legacy FPGA rev 0x{fpga_rev:08X}")
        mac_bytes = parse_mac_str(args.mac) if args.mac else cli.get_mac()
        ptcf_data = build_ptcf_v1(mac_bytes) if args.write_ptcf else None
        if args.dry_run:
            print(f"[{args.host}] Dry run OK (factory TNP): MAC={fmt_mac(mac_bytes)}")
            return 0
        s = BOARD_SLOTS["g1"]
        regions: list[tuple[int, bytes, str]] = []
        if gw_data is not None:
            regions.append((s["gw_off"], gw_data, "gateware"))
        if app_data is not None:
            regions.append((s["app_off"], app_data, "app"))
        if ptcf_data is not None:
            regions.append((s["ptcf_off"], ptcf_data, "ptcf"))
        cli.mem_write(0xFC, 1)
        try:
            for byte_off, blob, label in regions:
                padded = _pad_words_ff(blob)
                start_sec = byte_off & ~0xFFFF
                end_sec = (byte_off + len(padded) - 1) & ~0xFFFF
                for sec in range(start_sec, end_sec + 1, 0x10000):
                    cli.spi_erase_sector(sec >> 2)
                for idx in range(len(padded) // 4):
                    w = struct.unpack_from(">I", padded, idx * 4)[0]
                    cli.spi_write_word((byte_off >> 2) + idx, w)
        finally:
            cli.mem_write(0xFC, 0)
        for byte_off, blob, label in regions:
            padded = _pad_words_ff(blob)
            got = cli.spi_read_words(byte_off >> 2, len(padded) // 4, batch=args.batch)
            for idx, gv in enumerate(got):
                exp = struct.unpack_from(">I", padded, idx * 4)[0]
                if gv != exp:
                    raise RuntimeError(f"Verify mismatch {label} word 0x{(byte_off>>2)+idx:06X}")
        return 0
    finally:
        cli.close()


def cmd_backup(args: argparse.Namespace) -> int:
    mode = detect_proto(args)
    offset = int(args.offset, 0)
    size = int(args.size, 0)
    out_path = pathlib.Path(args.output)
    return (backup_via_panovnc(args, out_path, offset, size)
            if mode == "panovnc"
            else backup_via_factory(args, out_path, offset, size, args.batch))


def cmd_flash(args: argparse.Namespace) -> int:
    if not args.gateware and not args.app:
        print("ERROR: pass at least one of --gateware or --app", file=sys.stderr)
        return 1
    mode = detect_proto(args)
    board = args.board
    if board == "auto":
        if mode == "panovnc":
            info = probe_panovnc(args.host, args.udp_port)
            board = info["board"] if info else "g1"
        else:
            board = "g1"

    slot = BOARD_SLOTS[board]
    gw_data = pathlib.Path(args.gateware).read_bytes() if args.gateware else None
    app_data = pathlib.Path(args.app).read_bytes() if args.app else None
    if gw_data is not None:
        validate_gateware(gw_data, slot["gw_max"])
        validate_protected_write(board, slot["gw_off"], len(gw_data))
    if app_data is not None:
        validate_ptfw(app_data, slot["app_max"])
        validate_protected_write(board, slot["app_off"], len(app_data))

    if mode == "panovnc":
        return flash_via_panovnc(args, board, gw_data, app_data)
    if board != "g1":
        print("ERROR: Factory TNP (:8321) initial install is only for G1; G2 uses JTAG Golden + MultiBoot", file=sys.stderr)
        return 1
    return flash_via_factory(args, gw_data, app_data)


def main() -> int:
    ap = argparse.ArgumentParser(description="PanoVNC Unified Network Flash & Discovery Utility")
    ap.add_argument("--udp-port", type=int, default=PV_UDP_PORT, help="PanoVNC UDP port (default 5054)")
    ap.add_argument("--tnp-port", type=int, default=TNP_STREAM_PORT, help="Factory TNP stream port (default 8321)")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_disc = sub.add_parser("discover", help="Discover PanoVNC and stock Factory Pano boards")
    p_disc.add_argument("--timeout", type=float, default=2.0)
    p_disc.add_argument("--broadcast", default="255.255.255.255")
    p_disc.add_argument("--tnp-discover-port", type=int, default=TNP_DISCOVER_PORT)
    p_disc.add_argument("--tnp-discover-src-port", type=int, default=TNP_DISCOVER_SRC_PORT)

    p_prb = sub.add_parser("probe", help="Inspect board status via PanoVNC UDP or Factory TNP")
    p_prb.add_argument("host")
    p_prb.add_argument("--proto", choices=("auto", "factory", "panovnc"), default="auto")

    p_bak = sub.add_parser("backup", help="Backup SPI flash to local file")
    p_bak.add_argument("host")
    p_bak.add_argument("output")
    p_bak.add_argument("--proto", choices=("auto", "factory", "panovnc"), default="auto")
    p_bak.add_argument("--offset", default="0x000000")
    p_bak.add_argument("--size", default="0x100000")
    p_bak.add_argument("--batch", type=int, default=32)

    p_fl = sub.add_parser("flash", help="Flash gateware and/or PTFW application image")
    p_fl.add_argument("host")
    p_fl.add_argument("--proto", choices=("auto", "factory", "panovnc"), default="auto")
    p_fl.add_argument("--board", choices=("auto", "g1", "g2", "g2c"), default="auto")
    p_fl.add_argument("--gateware", help="Path to build/gateware*.bin")
    p_fl.add_argument("--app", help="Path to build/vnc_app.ptfw")
    p_fl.add_argument("--mac", help="Factory PTCF MAC override (AA:BB:CC:DD:EE:FF)")
    p_fl.add_argument("--write-ptcf", action="store_true", help="Write PTCF v1 during factory install")
    p_fl.add_argument("--reboot", action="store_true", help="Soft reboot after app-only upgrade")
    p_fl.add_argument("--batch", type=int, default=32)
    p_fl.add_argument("--dry-run", action="store_true")

    args = ap.parse_args()
    if args.cmd == "discover":
        return cmd_discover(args)
    if args.cmd == "probe":
        return cmd_probe(args)
    if args.cmd == "backup":
        return cmd_backup(args)
    if args.cmd == "flash":
        return cmd_flash(args)
    return 1


if __name__ == "__main__":
    sys.exit(main())
