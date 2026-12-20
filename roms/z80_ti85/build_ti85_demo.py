#!/usr/bin/env python3
"""
Compile and pack the 100% original MIT-licensed 128 KB TI-85 hardware self-test
& graphing demo ROM (roms/z80_ti85/jes85_grapher_demo.85r) using SDCC.

Layout (131,072 bytes = 8 x 16 KB ROM Pages):
  Page 0 ($00000-$03FFF): Z80 boot code, IM 1 timer ISR, LCD plotter, keypad scanner
  Page 3 ($0C000-$0FFFF): "JS85" signature + 128-entry signed sine lookup table
"""

import math
import os
import shutil
import subprocess
import tempfile

TI85_DIR = os.path.dirname(os.path.abspath(__file__))
OUT_PATH = os.path.join(TI85_DIR, "jes85_grapher_demo.85r")


def parse_ihx_to_page0(ihx_path: str) -> tuple[bytearray, int]:
    rom = bytearray([0xFF] * 131072)
    max_addr = 0
    with open(ihx_path, "r") as f:
        for line in f:
            line = line.strip()
            if not line or line[0] != ":":
                continue
            rec_len = int(line[1:3], 16)
            addr = int(line[3:7], 16)
            rec_type = int(line[7:9], 16)
            if rec_type == 1:
                break
            if rec_type != 0:
                continue
            for i in range(rec_len):
                b = int(line[9 + i * 2 : 11 + i * 2], 16)
                pos = addr + i
                if pos >= 16384:
                    raise RuntimeError(f"Page 0 ROM overflow at 0x{pos:04X}")
                rom[pos] = b
                if pos + 1 > max_addr:
                    max_addr = pos + 1
    return rom, max_addr


def build_ti85_demo(out_path: str = OUT_PATH) -> str:
    if not shutil.which("sdcc") or not shutil.which("sdasz80"):
        raise RuntimeError("sdcc/sdasz80 not found in PATH")

    crt0_s = os.path.join(TI85_DIR, "crt0_ti85.s")
    c_src = os.path.join(TI85_DIR, "ti85_demo.c")

    with tempfile.TemporaryDirectory(prefix="jes_ti85_demo_") as tmp:
        crt0_rel = os.path.join(tmp, "crt0_ti85.rel")
        subprocess.run(["sdasz80", "-plosgff", "-o", crt0_rel, crt0_s], check=True)

        obj_rel = os.path.join(tmp, "ti85_demo.rel")
        subprocess.run(
            [
                "sdcc",
                "-mz80",
                "--std-c11",
                "--opt-code-size",
                "--max-allocs-per-node",
                "8000",
                "-c",
                c_src,
                "-o",
                obj_rel,
            ],
            check=True,
        )

        ihx_path = os.path.join(tmp, "ti85_demo.ihx")
        subprocess.run(
            [
                "sdcc",
                "-mz80",
                "--no-std-crt0",
                "--code-loc",
                "0x0140",
                "--data-loc",
                "0x8100",
                crt0_rel,
                obj_rel,
                "-o",
                ihx_path,
            ],
            check=True,
        )

        rom, used = parse_ihx_to_page0(ihx_path)

        # Populate ROM Page 3 ($0C000) with "JS85" banking signature + 128-sample signed sine LUT
        p3 = 3 * 16384
        rom[p3 : p3 + 4] = b"JS85"
        for i in range(128):
            val = int(round(math.sin(2.0 * math.pi * i / 128.0) * 127.0))
            rom[p3 + 4 + i] = val & 0xFF

        with open(out_path, "wb") as f:
            f.write(rom)
        print(f"Built MIT TI-85 demo ROM ({used}/16384 B Page 0 + Page 3 LUT = 131072 B): {out_path}")
        return out_path


if __name__ == "__main__":
    build_ti85_demo()
