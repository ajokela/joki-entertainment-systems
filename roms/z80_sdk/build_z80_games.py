#!/usr/bin/env python3
"""Build all SDCC-compiled Z84C00 Native 9-Bit (.jez) arcade games into sdcard/roms/."""

import importlib.util
import os
import shutil
import sys

SDK_DIR = os.path.dirname(os.path.abspath(__file__))
ROMS_DIR = os.path.dirname(SDK_DIR)
ROOT_DIR = os.path.dirname(ROMS_DIR)
GAMES_DIR = os.path.join(ROMS_DIR, "z80_games")
SD_ROMS_DIR = os.path.join(ROOT_DIR, "sdcard", "roms")

sys.path.insert(0, SDK_DIR)
from pack_jez import compile_and_pack_jez

Z80_GAMES = [
    ("pacific_1943",  "Pacific 1943",      "Pacific 1943.jez"),
    ("iron_citadel",  "Iron Citadel",      "Iron Citadel.jez"),
    ("prism_breaker", "Prism Breaker 512", "Prism Breaker 512.jez"),
]


def build_all_z80_games(sd_roms_dir: str = SD_ROMS_DIR):
    if not shutil.which("sdcc") or not shutil.which("sdasz80"):
        print("  [SKIP] sdcc/sdasz80 not found in PATH — skipping SDCC Z80 native games.")
        return

    for slug, title, out_name in Z80_GAMES:
        gdir = os.path.join(GAMES_DIR, slug)
        art_py = os.path.join(gdir, "gen_art.py")
        spec = importlib.util.spec_from_file_location(f"gen_art_{slug}", art_py)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        chr_32k = mod.generate_assets()
        compile_and_pack_jez(
            title=title,
            c_sources=[os.path.join(gdir, "main.c")],
            chr_32k=chr_32k,
            out_jez_path=os.path.join(sd_roms_dir, out_name),
            include_dirs=[gdir],
        )


if __name__ == "__main__":
    build_all_z80_games()
