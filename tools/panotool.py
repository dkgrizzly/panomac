#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""PanoVNC Ethernet Netboot, Status & Two-Way UDP Console Client (UDP 5054 / 5055)."""

import argparse
import socket
import struct
import sys
import time
import zlib

UDP_PORT_CTRL = 5054
UDP_PORT_BEACON = 5055

CMD_DISCOVER = 0x01
CMD_BOOT_BEGIN = 0x10
CMD_BOOT_DATA = 0x11
CMD_BOOT_EXEC = 0x12
CMD_CONSOLE = 0x20
CMD_REBOOT = 0x34
CMD_VFS_BEG = 0x35
CMD_VFS_DAT = 0x36
CMD_VFS_CMT = 0x37

HDR_FMT = "<2sBBIII"
HDR_SIZE = struct.calcsize(HDR_FMT)


def fmt_ip(u32: int) -> str:
    return ".".join(str((u32 >> s) & 0xFF) for s in (24, 16, 8, 0))


def sys_id_name(sys_id: int) -> str:
    return {
        0x50560001: "G1 (XC3S1600E)",
        0x50560002: "G2 (XC6SLX150)",
        0x50560102: "G2C (XC6SLX100)",
    }.get(sys_id, f"0x{sys_id:08X}")


def parse_discover_payload(pay: bytes) -> dict:
    mac = pay[0:6]
    rd_tap, link, ip, mask, gw, uptime_us, rx_cnt, tx_cnt = struct.unpack("<BBIIIIII", pay[6:32])
    return {
        "mac": ":".join(f"{b:02X}" for b in mac),
        "rd_tap": rd_tap,
        "link": bool(link),
        "ip": fmt_ip(ip),
        "mask": fmt_ip(mask),
        "gw": fmt_ip(gw),
        "uptime_ms": uptime_us / 1000.0,
        "rx_cnt": rx_cnt,
        "tx_cnt": tx_cnt,
    }


def rpc_call(sock: socket.socket, host: str, port: int, cmd: int, arg0: int = 0,
             arg1: int = 0, payload: bytes = b"", seq: int = 1, retries: int = 4,
             timeout_s: float = 0.75) -> tuple[int, int, int, bytes]:
    pkt = struct.pack(HDR_FMT, b"PT", cmd, 0, seq, arg0, arg1) + payload
    for _ in range(retries):
        sock.sendto(pkt, (host, port))
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            sock.settimeout(max(0.05, deadline - time.monotonic()))
            try:
                data, _ = sock.recvfrom(2048)
            except socket.timeout:
                break
            if len(data) < HDR_SIZE:
                continue
            magic, rcmd, status, rseq, rarg0, rarg1 = struct.unpack(HDR_FMT, data[:HDR_SIZE])
            if magic == b"pt" and rcmd == cmd and rseq == seq:
                return status, rarg0, rarg1, data[HDR_SIZE:]
    raise TimeoutError(f"Timeout waiting for cmd=0x{cmd:02X} seq={seq} from {host}:{port}")


def cmd_discover(args: argparse.Namespace) -> int:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.bind(("", UDP_PORT_BEACON if args.listen_beacon else 0))
    pkt = struct.pack(HDR_FMT, b"PT", CMD_DISCOVER, 0, 1, 0, 0)
    if not args.listen_beacon:
        sock.sendto(pkt, ("255.255.255.255", args.port))
    seen = set()
    end = time.monotonic() + args.timeout
    while time.monotonic() < end:
        sock.settimeout(max(0.05, end - time.monotonic()))
        try:
            data, addr = sock.recvfrom(2048)
        except socket.timeout:
            break
        if len(data) < HDR_SIZE + 32:
            continue
        magic, rcmd, _, _, sys_id, rdid = struct.unpack(HDR_FMT, data[:HDR_SIZE])
        if magic == b"pt" and rcmd == CMD_DISCOVER and addr[0] not in seen:
            seen.add(addr[0])
            info = parse_discover_payload(data[HDR_SIZE:HDR_SIZE + 32])
            print(f"{addr[0]}  board={sys_id_name(sys_id)}  mac={info['mac']}  rdid=0x{rdid:06X}  "
                  f"link={info['link']}  tap={info['rd_tap']}  rx={info['rx_cnt']}  tx={info['tx_cnt']}")
    sock.close()
    return 0 if seen else 1


def main() -> int:
    ap = argparse.ArgumentParser(description="PanoVNC Ethernet Netboot & Console CLI")
    ap.add_argument("--host", default=None, help="Target IPv4 address (required except for discover)")
    ap.add_argument("--port", type=int, default=UDP_PORT_CTRL, help="Target UDP control port")
    sub = ap.add_subparsers(dest="subcmd", required=True)

    p_disc = sub.add_parser("discover", help="Broadcast-discover PanoVNC boards")
    p_disc.add_argument("--timeout", type=float, default=2.0)
    p_disc.add_argument("--listen-beacon", action="store_true")

    sub.add_parser("info", help="Query target status and network configuration")

    p_con = sub.add_parser("console", help="Interactive or one-shot two-way UDP console")
    p_con.add_argument("--cmd", default=None, help="Send one command and print reply")

    p_boot = sub.add_parser("boot", help="Upload raw firmware binary into DRAM and jump")
    p_boot.add_argument("file", help="Path to raw RV32 binary (.bin)")

    p_up = sub.add_parser("upload", help="Upload a file into target VFS (SPIFS/USB)")
    p_up.add_argument("file", help="Local file path")
    p_up.add_argument("remote_path", help="Destination VFS path (e.g. /pmods/zrle.pmod)")

    sub.add_parser("reboot", help="Trigger soft reset on target")

    args = ap.parse_args()
    if args.subcmd == "discover":
        return cmd_discover(args)
    if not args.host:
        ap.error("--host is required for this command (run 'discover' to find target IP)")

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    seq = 1
    try:
        if args.subcmd == "info":
            st, sys_id, rdid, pay = rpc_call(sock, args.host, args.port, CMD_DISCOVER, seq=seq)
            if st != 0 or len(pay) < 32:
                print(f"ERROR: status={st}", file=sys.stderr)
                return 1
            info = parse_discover_payload(pay[:32])
            info["board"] = sys_id_name(sys_id)
            info["rdid"] = f"0x{rdid:06X}"
            for k, v in info.items():
                print(f"{k}: {v}")
            return 0

        if args.subcmd == "console":
            if args.cmd is not None:
                b = args.cmd.encode("utf-8")
                st, _, _, pay = rpc_call(sock, args.host, args.port, CMD_CONSOLE, len(b), 0, b, seq=seq)
                sys.stdout.write(pay.decode("utf-8", errors="replace"))
                sys.stdout.flush()
                return 0 if st == 0 else 1
            print(f"Connected to PanoVNC UDP console at {args.host}:{args.port} (type 'quit' to exit)")
            while True:
                try:
                    line = input("panovnc> ")
                except EOFError:
                    break
                if line.strip() in ("quit", "exit"):
                    break
                b = line.encode("utf-8")
                st, _, _, pay = rpc_call(sock, args.host, args.port, CMD_CONSOLE, len(b), 0, b, seq=seq)
                seq += 1
                sys.stdout.write(pay.decode("utf-8", errors="replace"))
                sys.stdout.flush()
            return 0

        if args.subcmd == "boot":
            with open(args.file, "rb") as f:
                data = f.read()
            crc = zlib.crc32(data) & 0xFFFFFFFF
            total = len(data)
            st, _, _, _ = rpc_call(sock, args.host, args.port, CMD_BOOT_BEGIN, total, crc, seq=seq)
            seq += 1
            if st != 0:
                print(f"BOOT_BEGIN failed status={st}", file=sys.stderr)
                return 1
            off = 0
            while off < total:
                chunk = data[off:off + 512]
                st, _, _, _ = rpc_call(sock, args.host, args.port, CMD_BOOT_DATA, off, len(chunk), chunk, seq=seq)
                seq += 1
                if st != 0:
                    print(f"BOOT_DATA failed at off=0x{off:X} status={st}", file=sys.stderr)
                    return 1
                off += len(chunk)
            st, _, _, _ = rpc_call(sock, args.host, args.port, CMD_BOOT_EXEC, crc, 0, seq=seq)
            if st != 0:
                print(f"BOOT_EXEC failed status={st}", file=sys.stderr)
                return 1
            print(f"Netbooted {total} bytes (crc=0x{crc:08X})")
            return 0

        if args.subcmd == "upload":
            with open(args.file, "rb") as f:
                data = f.read()
            crc = zlib.crc32(data) & 0xFFFFFFFF
            total = len(data)
            rpath = args.remote_path.encode("utf-8")
            st, r0, r1, _ = rpc_call(sock, args.host, args.port, CMD_VFS_BEG, total, crc, rpath, seq=seq)
            seq += 1
            if st != 0:
                print(f"VFS_BEG failed status={st} (arg0={r0} arg1={r1})", file=sys.stderr)
                return 1
            off = 0
            while off < total:
                chunk = data[off:off + 512]
                st, _, _, _ = rpc_call(sock, args.host, args.port, CMD_VFS_DAT, off, len(chunk), chunk, seq=seq)
                seq += 1
                if st != 0:
                    print(f"VFS_DAT failed at off=0x{off:X} status={st}", file=sys.stderr)
                    return 1
                off += len(chunk)
            st, r0, _, _ = rpc_call(sock, args.host, args.port, CMD_VFS_CMT, crc, 0, seq=seq, retries=1, timeout_s=30.0)
            if st != 0:
                print(f"VFS_CMT failed status={st} (rc={r0})", file=sys.stderr)
                return 1
            print(f"Uploaded {total} bytes -> {args.remote_path} (crc=0x{crc:08X})")
            return 0

        if args.subcmd == "reboot":
            st, _, _, _ = rpc_call(sock, args.host, args.port, CMD_REBOOT, seq=seq)
            print(f"Reboot requested -> status={st}")
            return 0 if st == 0 else 1
    finally:
        sock.close()
    return 1


if __name__ == "__main__":
    sys.exit(main())
