#!/usr/bin/env python3
"""
Compile all mid-1980s JES 3D-printable OpenSCAD enclosures (bottom, top, snap-in crimson trim,
retained 45°-TIR lightpipes, and captive tactile button plungers) into watertight 2-manifold
STL files and render high-resolution studio preview PNGs.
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
    ("jes_console_case.scad",  "jes_console",  "73,44,14,64,0,22,375", "73,48,14,56,0,208,380"),
    ("jes_nes_dock_case.scad", "jes_nes_dock", "68,38,14,64,0,20,345", "68,40,14,56,0,204,345"),
    ("jes_sms_dock_case.scad", "jes_sms_dock", "61,37,14,64,0,20,320", "61,39,14,56,0,204,320"),
]


def run_job(desc, cmd):
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    print(f"  [OK] {desc}")


def main():
    jobs = []
    for scad, prefix, cam_front, cam_rear in TARGETS:
        scad_path = os.path.join(BASE, scad)
        for part in ("bottom", "top", "trim", "lightpipes", "buttons"):
            stl_out = os.path.join(STL_DIR, f"{prefix}_{part}.stl")
            jobs.append((
                f"STL {prefix}_{part}.stl",
                [OPENSCAD, "-q", "-D", f'PART="{part}"', "-o", stl_out, scad_path],
            ))
        png_out = os.path.join(RND_DIR, f"{prefix}_preview.png")
        jobs.append((
            f"PNG {prefix}_preview.png",
            [
                OPENSCAD, "-q", "--colorscheme=Tomorrow",
                "--imgsize=1800,1200", f"--camera={cam_front}",
                "-D", 'PART="assembly"', "-o", png_out, scad_path,
            ],
        ))
        if cam_rear:
            png_rear = os.path.join(RND_DIR, f"{prefix}_rear_preview.png")
            jobs.append((
                f"PNG {prefix}_rear_preview.png",
                [
                    OPENSCAD, "-q", "--colorscheme=Tomorrow",
                    "--imgsize=1800,1200", f"--camera={cam_rear}",
                    "-D", 'PART="assembly"', "-o", png_rear, scad_path,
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
            print(f"  {os.path.relpath(p, BASE):42s} {os.path.getsize(p)//1024:4d} KB")


if __name__ == "__main__":
    main()
