#!/usr/bin/env python3
"""
Compile and pack original MIT RetroShield Z80 SBC ROMs (.z80) using SDCC:
  1. sdcard/roms/JES Z80 Monitor.z80    (8 KB ROM + 56 KB RAM, Intel 8251 $00/$01 + IM 1)
  2. sdcard/roms/JES Z80 Tiny BASIC.z80 (16 KB ROM + 48 KB RAM, MC6850 ACIA $80/$81 + IM 1)
"""

import os
import shutil
import subprocess
import tempfile

SBC_DIR = os.path.dirname(os.path.abspath(__file__))
ROMS_DIR = os.path.dirname(SBC_DIR)
ROOT_DIR = os.path.dirname(ROMS_DIR)
SD_ROMS_DIR = os.path.join(ROOT_DIR, "sdcard", "roms")


def parse_ihx_to_bin(ihx_path: str, rom_size: int) -> tuple[bytes, int]:
    buf = bytearray([0xFF] * rom_size)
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
                if pos >= rom_size:
                    raise RuntimeError(
                        f"Z80 SBC ROM overflow: address 0x{pos:04X} exceeds {rom_size} bytes!"
                    )
                buf[pos] = b
                if pos + 1 > max_addr:
                    max_addr = pos + 1
    return bytes(buf), max_addr


def compile_sbc_rom(
    name: str,
    crt0_s: str,
    c_src: str,
    rom_size: int,
    data_loc: int,
    out_path: str,
):
    with tempfile.TemporaryDirectory(prefix=f"jes_sbc_{name}_") as tmp:
        crt0_rel = os.path.join(tmp, "crt0.rel")
        subprocess.run(
            ["sdasz80", "-plosgff", "-o", crt0_rel, crt0_s],
            check=True,
        )

        obj_rel = os.path.join(tmp, f"{name}.rel")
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

        ihx_path = os.path.join(tmp, f"{name}.ihx")
        subprocess.run(
            [
                "sdcc",
                "-mz80",
                "--no-std-crt0",
                "--code-loc",
                "0x0140",
                "--data-loc",
                f"0x{data_loc:04X}",
                crt0_rel,
                obj_rel,
                "-o",
                ihx_path,
            ],
            check=True,
        )

        rom_bytes, used = parse_ihx_to_bin(ihx_path, rom_size)
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        with open(out_path, "wb") as f:
            f.write(rom_bytes)
        print(
            f"Built Z80 SBC ROM ({used}/{rom_size} B ROM, {(65536 - rom_size)//1024} KB RAM): {out_path}"
        )


def build_all_z80_sbc_roms(sd_roms_dir: str = SD_ROMS_DIR):
    if not shutil.which("sdcc") or not shutil.which("sdasz80"):
        print("  [SKIP] sdcc/sdasz80 not found in PATH — skipping Z80 SBC ROMs.")
        return

    compile_sbc_rom(
        name="monitor",
        crt0_s=os.path.join(SBC_DIR, "crt0_sbc_8251.s"),
        c_src=os.path.join(SBC_DIR, "jes_z80_monitor.c"),
        rom_size=8192,
        data_loc=0x2000,
        out_path=os.path.join(sd_roms_dir, "JES Z80 Monitor.z80"),
    )

    compile_sbc_rom(
        name="tiny_basic",
        crt0_s=os.path.join(SBC_DIR, "crt0_sbc_6850.s"),
        c_src=os.path.join(SBC_DIR, "jes_tiny_basic.c"),
        rom_size=16384,
        data_loc=0x4000,
        out_path=os.path.join(sd_roms_dir, "JES Z80 Tiny BASIC.z80"),
    )

    cpm_builder = os.path.join(ROMS_DIR, "z80_cpm", "build_cpm_disk.py")
    if os.path.exists(cpm_builder):
        import importlib.util
        spec = importlib.util.spec_from_file_location("build_cpm_disk", cpm_builder)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        mod.build_cpm_disk(sd_roms_dir)


if __name__ == "__main__":
    build_all_z80_sbc_roms()
