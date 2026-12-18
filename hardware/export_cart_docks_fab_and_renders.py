#!/usr/bin/env python3
"""
Export PCBWay 4-layer Gerbers/Drill ZIP and high-quality KiCad 10 raytraced 3D renders
for the JES NES 72-Pin and SMS 50-Pin USB-C Cartridge Reader Docks.
"""

import argparse
import os
import shutil
import subprocess
import tempfile
import zipfile
import pcbnew
import wx

wx.DisableAsserts()
_WX_APP = wx.App(False)

KICAD_CLI = "/opt/homebrew/bin/kicad-cli"
HW_DIR = os.path.dirname(os.path.abspath(__file__))

BOARDS = {
    "nes": {
        "dir": os.path.join(HW_DIR, "cart_dock_nes"),
        "pcb": "jes_nes_cart_dock.kicad_pcb",
        "prefix": "jes_nes_cart_dock",
        "render_prefix": "jes_nes_dock",
    },
    "sms": {
        "dir": os.path.join(HW_DIR, "cart_dock_sms"),
        "pcb": "jes_sms_cart_dock.kicad_pcb",
        "prefix": "jes_sms_cart_dock",
        "render_prefix": "jes_sms_dock",
    },
}


def run(cmd):
    subprocess.run(cmd, check=True)


def export_board(key: str):
    cfg = BOARDS[key]
    bdir = cfg["dir"]
    pcb_path = os.path.join(bdir, cfg["pcb"])
    fab_dir = os.path.join(bdir, "fab", "pcbway")
    render_dir = os.path.join(bdir, "renders")
    os.makedirs(fab_dir, exist_ok=True)
    os.makedirs(render_dir, exist_ok=True)

    # 1. Export PCBWay 4-layer Gerbers + Excellon Drills -> ZIP
    with tempfile.TemporaryDirectory(prefix=f"jes_{key}_gerb_") as gdir:
        run([
            KICAD_CLI, "pcb", "export", "gerbers",
            "--output", gdir,
            "--layers", "F.Cu,In1.Cu,In2.Cu,B.Cu,F.Paste,B.Paste,F.Silkscreen,B.Silkscreen,F.Mask,B.Mask,Edge.Cuts",
            "--subtract-soldermask",
            "--check-zones",
            pcb_path,
        ])
        run([
            KICAD_CLI, "pcb", "export", "drill",
            "--output", gdir + "/",
            "--format", "excellon",
            "--drill-origin", "absolute",
            "--excellon-units", "mm",
            "--generate-map",
            "--map-format", "gerberx2",
            pcb_path,
        ])
        zip_path = os.path.join(fab_dir, f"{cfg['prefix']}_pcbway_gerbers.zip")
        with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as zf:
            for fn in sorted(os.listdir(gdir)):
                zf.write(os.path.join(gdir, fn), arcname=fn)
        print(f"[{key.upper()}] Exported Gerbers ZIP: {zip_path} ({os.path.getsize(zip_path)//1024} KB)")

    # 2. Build temporary populated PCB copy (clear DNP on cartridge slot for finished 3D renders)
    pop_pcb = f"/tmp/{cfg['prefix']}_populated.kicad_pcb"
    board = pcbnew.LoadBoard(pcb_path)
    for fp in board.GetFootprints():
        if fp.GetReference() in ("J_NES", "J_SMS"):
            fp.SetDNP(False)
    pcbnew.SaveBoard(pop_pcb, board)

    rp = cfg["render_prefix"]
    common = [
        KICAD_CLI, "pcb", "render",
        "--width", "1800",
        "--height", "1200",
        "--quality", "high",
        "--background", "opaque",
        "--floor",
        "--perspective",
    ]

    # Finished Isometric (with vertical cartridge slot installed)
    run(common + [
        "--side", "top",
        "--rotate", "-46,0,24",
        "--zoom", "0.86",
        "--pan", "0,-0.35,0",
        "-o", os.path.join(render_dir, f"{rp}_finished_iso.png"),
        pop_pcb,
    ])
    # Finished Top-Down
    run([
        KICAD_CLI, "pcb", "render",
        "--width", "1800",
        "--height", "1100",
        "--quality", "high",
        "--background", "opaque",
        "--side", "top",
        "--zoom", "0.94",
        "-o", os.path.join(render_dir, f"{rp}_finished_top.png"),
        pop_pcb,
    ])
    # Finished Bottom (proves single-sided top-only SMD + clean slot solder tails)
    run([
        KICAD_CLI, "pcb", "render",
        "--width", "1800",
        "--height", "1100",
        "--quality", "high",
        "--background", "opaque",
        "--side", "bottom",
        "--zoom", "0.94",
        "-o", os.path.join(render_dir, f"{rp}_finished_bottom.png"),
        pop_pcb,
    ])
    # PCBWay As-Delivered PCBA Isometric (real PCB with DNP slot omitted)
    run(common + [
        "--side", "top",
        "--rotate", "-46,0,24",
        "--zoom", "0.86",
        "--pan", "0,-0.35,0",
        "-o", os.path.join(render_dir, f"{rp}_pcba_as_delivered.png"),
        pcb_path,
    ])
    print(f"[{key.upper()}] Rendered all 4 views to {render_dir}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--board", choices=["nes", "sms", "all"], default="all")
    args = ap.parse_args()
    targets = ["nes", "sms"] if args.board == "all" else [args.board]
    for t in targets:
        export_board(t)
