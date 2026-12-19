#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify no private LAN IPs or real hardware MAC addresses exist in the repository."""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SKIP_DIRS = {"build", "obj_dir", ".git", "__pycache__"}
CHECK_EXTS = {
    ".v", ".vh", ".sv", ".c", ".h", ".S", ".py", ".sh", ".md", ".ucf", ".ld", ""
}

FORBIDDEN_RE = [
    ("Private test-bench IPv4", re.compile(r"\b10" + r"\.25\.\d{1,3}\.\d{1,3}\b")),
    ("Hardware G2 MAC", re.compile(r"00:1[cC]:02:00:3[bB]:00")),
    ("Hardware G1 MAC", re.compile(r"00:1[cC]:02:[bB][eE]:[eE][fF]:98")),
]


def main() -> int:
    hits = []
    scanned = 0
    for dirpath, dirnames, filenames in os.walk(ROOT):
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
        for fname in sorted(filenames):
            _, ext = os.path.splitext(fname)
            if ext not in CHECK_EXTS:
                continue
            fpath = os.path.join(dirpath, fname)
            rel = os.path.relpath(fpath, ROOT)
            scanned += 1
            with open(fpath, "r", encoding="utf-8", errors="replace") as f:
                for lineno, line in enumerate(f, 1):
                    for label, rx in FORBIDDEN_RE:
                        if rx.search(line):
                            hits.append(f"{rel}:{lineno}: {label}")
    if hits:
        for h in hits:
            print(f"PRIVACY VIOLATION: {h}", file=sys.stderr)
        return 1
    print(f"Privacy check OK: {scanned} files clean (use RFC 5737 192.0.2.0/24 only).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
