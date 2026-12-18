#!/usr/bin/env python3
"""
Compile all JES 3D-printable OpenSCAD enclosures into watertight STL files
and render high-resolution multi-angle preview PNGs.
"""

import os
import subprocess
from concurrent.futures import ThreadPoolExecutor

OPENSCAD = "/opt/homebrew/bin/openscad"
BASE = os.path.dirname(os.path.abspath(__file__))
STL_DIR = os.path.join(BASE, "stl")
RND_DIR = os.path.join(BASE, "renders")

os.makedirs(STL_DIR, exist_ok=True)
os.makedirs(RND_DIR, exist_ok=True)

TARGETS = [
    ("jes_console_case.scad",  "jes_console",  "71,46,14,52,0,30,360"),
    ("jes_nes_dock_case.scad", "jes_nes_dock", "65,37,18,48,0,26,335"),
    ("jes_sms_dock_case.scad", "jes_sms_dock", "58,36,18,48,0,26,305"),
]


def run_job(desc, cmd):
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    print(f"  [OK] {desc}")


def main():
    jobs = []
    for scad, prefix, cam in TARGETS:
        scad_path = os.path.join(BASE, scad)
        for part in ("bottom", "top"):
            stl_out = os.path.join(STL_DIR, f"{prefix}_{part}.stl")
            jobs.append((
                f"STL {prefix}_{part}.stl",
                [OPENSCAD, "-q", "-D", f'PART="{part}"', "-o", stl_out, scad_path],
            ))
        png_out = os.path.join(RND_DIR, f"{prefix}_preview.png")
        jobs.append((
            f"PNG {prefix}_preview.png",
            [
                OPENSCAD, "-q", "--colorscheme=Tomorrow Night",
                "--imgsize=1600,1100", f"--camera={cam}",
                "-D", 'PART="assembly"', "-o", png_out, scad_path,
            ],
        ))

    with ThreadPoolExecutor(max_workers=4) as pool:
        futs = [pool.submit(run_job, d, c) for d, c in jobs]
        for f in futs:
            f.result()

    print("\nGenerated STL & preview files:")
    for d in (STL_DIR, RND_DIR):
        for fn in sorted(os.listdir(d)):
            p = os.path.join(d, fn)
            print(f"  {os.path.relpath(p, BASE):38s} {os.path.getsize(p)//1024:4d} KB")


if __name__ == "__main__":
    main()
