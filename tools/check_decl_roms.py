#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Verify that NuBus Decl ROM drivers derive slot addresses dynamically and
# do not hard-code fixed NuBus slot base addresses ($Fs000000 / $00s00000).

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TARGET_GLOBS = ("fw/slot*/*.c", "fw/slot*/*.S", "fw/slot*/*.h")

FORBIDDEN_RE = re.compile(
    r"0x(?:F[9A-Ea-e]00_?0000|00[9A-Ea-e]0_?0000)\b",
    re.IGNORECASE,
)


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//.*", "", text)
    return text


def main() -> int:
    hits = []
    checked = 0
    for pattern in TARGET_GLOBS:
        for path in sorted(ROOT.glob(pattern)):
            checked += 1
            cleaned = strip_comments(path.read_text(encoding="utf-8"))
            for lineno, line in enumerate(cleaned.splitlines(), 1):
                m = FORBIDDEN_RE.search(line)
                if m:
                    rel = path.relative_to(ROOT)
                    hits.append(f"{rel}:{lineno}: hardcoded NuBus slot address {m.group(0)}")

    if hits:
        print("FAIL: hardcoded NuBus slot base address(es) found in Decl ROM firmware:", file=sys.stderr)
        for h in hits:
            print(f"  {h}", file=sys.stderr)
        print("Use SEBlock.seSlot (PrimaryInit) or AuxDCE.dCtlSlot (offset 40 in Open).", file=sys.stderr)
        return 1

    print(f"Decl ROM slot-independence check OK: {checked} files verified.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
