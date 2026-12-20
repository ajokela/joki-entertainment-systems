#!/usr/bin/env python3
"""
Extract raw Z80 ROM binaries (.z80) from Arduino RetroShield sketches (.ino).

Supports sketches containing `const byte rom_bin[] = { ... };`,
`const unsigned char rom_bin[] = { ... };`, or `unsigned char memory[...] = { ... };`
such as:
  - z80retroshield/examples/basic/basic.ino          (Grant Searle NASCOM BASIC 4.7b)
  - retroshield-arduino-0/kz80/kz80_grantz80/*.ino   (Erturk 8251 Grant Searle BASIC)
  - retroshield-arduino-0/kz80/kz80_efex/*.ino       (EFEX Z80 Monitor)

Usage:
  python3 tools/extract_retroshield_rom.py path/to/sketch.ino -o out.z80
"""

import argparse
import os
import re
import sys


def extract_array_bytes(source: str, array_name: str | None = None) -> tuple[str, bytes]:
    # Strip C++ // line comments and /* ... */ block comments first
    clean = re.sub(r"/\*.*?\*/", "", source, flags=re.DOTALL)
    clean = re.sub(r"//[^\n]*", "", clean)

    candidates = [array_name] if array_name else ["rom_bin", "memory", "ROM", "rom"]
    for name in candidates:
        pat = re.compile(rf"\b{re.escape(name)}\s*\[[^\]]*\]\s*=\s*\{{(.*?)\}}\s*;", re.DOTALL)
        m = pat.search(clean)
        if m:
            body = m.group(1)
            tokens = re.findall(r"0[xX][0-9a-fA-F]+|\d+", body)
            data = bytes(int(tok, 0) & 0xFF for tok in tokens)
            if len(data) >= 16:
                return name, data
    raise ValueError(f"Could not locate a byte array ({', '.join(candidates)}) in source")


def main() -> int:
    ap = argparse.ArgumentParser(description="Extract RetroShield Z80 .z80 ROM binary from an Arduino .ino sketch")
    ap.add_argument("sketch", help="Input Arduino .ino file")
    ap.add_argument("-o", "--output", required=True, help="Output .z80 ROM file path")
    ap.add_argument("--array", default=None, help="Explicit C array name (default: auto-detect rom_bin/memory)")
    args = ap.parse_args()

    with open(args.sketch, "r", encoding="utf-8", errors="ignore") as f:
        src = f.read()

    name, data = extract_array_bytes(src, args.array)
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "wb") as f:
        f.write(data)

    print(f"Extracted {len(data)} bytes from '{name}[]' in {args.sketch} -> {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
