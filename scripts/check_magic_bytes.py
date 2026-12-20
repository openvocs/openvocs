#!/usr/bin/env python3
"""Verify all 16-bit *_MAGIC_BYTE* constants across src/lib/ are unique."""

import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
LIB = os.path.join(ROOT, "src", "lib")

PATTERN = re.compile(
    r"^\s*#\s*define\s+([A-Za-z0-9_]*MAGIC_BYTE[A-Za-z0-9_]*)\s+(0x[0-9a-fA-F]+)\b"
)


def main():
    seen = {}
    for root, _, files in os.walk(LIB):
        if "/ov_vocs/" in root or root.endswith("/ov_vocs"):
            continue
        for name in sorted(files):
            if not name.endswith((".c", ".h")) or name.endswith("_test.c"):
                continue
            path = os.path.join(root, name)
            rel = os.path.relpath(path, ROOT)
            with open(path, errors="replace") as f:
                for lineno, line in enumerate(f, 1):
                    m = PATTERN.match(line)
                    if not m:
                        continue
                    macro, hexval = m.group(1), m.group(2)
                    val = int(hexval, 16)
                    seen.setdefault(val, []).append((macro, f"{rel}:{lineno}"))

    collisions = 0
    for val, defs in sorted(seen.items()):
        # Same macro defined in two places or two distinct macros sharing a value
        unique_macros = {m for m, _ in defs}
        if len(defs) > 1 and len(unique_macros) > 1:
            collisions += 1
            print(f"[MAGIC  ] collision on 0x{val:04x}:")
            for macro, loc in defs:
                print(f"          {macro} ({loc})")

    if collisions:
        print(f"[MAGIC  ] {collisions} magic-byte collision(s) found")
        return 1

    print(f"[MAGIC  ] {len(seen)} unique magic-byte constants checked")
    return 0


if __name__ == "__main__":
    sys.exit(main())
