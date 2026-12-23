#!/usr/bin/env python3
"""
Export PCBWay 4-layer Gerbers/Drill ZIP (0.000mm CPL origin parity, separate PTH/NPTH drills,
F.Fab Gerber + Top Assembly PDF, PCBWay 2116 stackup metadata) and high-quality KiCad 10
raytraced 3D renders for JES-01 Rev 0.6, JES-DN72 Rev 0.2, and JES-DS50 Rev 0.3.
"""

import argparse
import json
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
    "console": {
        "dir": HW_DIR,
        "pcb": "jes_phase0.kicad_pcb",
        "prefix": "jes_phase0",
        "render_prefix": "jes_phase0",
        "sync_unpacked_dir": True,
        "impedance_controlled": True,
        "dnp_populate_refs": ("U1A", "U1B"),
    },
    "nes": {
        "dir": os.path.join(HW_DIR, "cart_dock_nes"),
        "pcb": "jes_nes_cart_dock.kicad_pcb",
        "prefix": "jes_nes_cart_dock",
        "render_prefix": "jes_nes_dock",
        "sync_unpacked_dir": False,
        "impedance_controlled": False,
        "dnp_populate_refs": ("J_NES",),
    },
    "sms": {
        "dir": os.path.join(HW_DIR, "cart_dock_sms"),
        "pcb": "jes_sms_cart_dock.kicad_pcb",
        "prefix": "jes_sms_cart_dock",
        "render_prefix": "jes_sms_dock",
        "sync_unpacked_dir": False,
        "impedance_controlled": False,
        "dnp_populate_refs": ("J_SMS",),
    },
}


def run(cmd):
    subprocess.run(cmd, check=True)


def patch_gbrjob_2116_stackup(gbrjob_path: str, impedance_controlled: bool):
    if not os.path.exists(gbrjob_path):
        return
    with open(gbrjob_path, "r") as f:
        data = json.load(f)

    note = (
        "PCBWay 4-Layer 2116 Prepreg Stackup (0.11mm 2116 outer prepreg, Er=4.29, 1.24mm FR4 core): "
        "100R +/-10% Controlled-Impedance Differential TMDS on F.Cu over Solid Unbroken In1.Cu (GND). "
        "Gerber & Excellon Drill Origin = Lower-Left Board Corner (0,0) matching CPL Centroid CSV."
        if impedance_controlled
        else "PCBWay 4-Layer 2116 Prepreg Stackup (0.11mm 2116 outer prepreg, 1.24mm FR4 core) over Solid Unbroken In1.Cu (GND) & In2.Cu (+3V3). "
             "Gerber & Excellon Drill Origin = Lower-Left Board Corner (0,0) matching CPL Centroid CSV."
    )
    data.setdefault("Header", {})["Comment"] = note
    if impedance_controlled:
        data.setdefault("GeneralSpecs", {})["ImpedanceControlled"] = True

    # Set outer dielectric layers to PCBWay 2116 prepreg (0.11mm) and inner core to 1.24mm (total ~1.60mm)
    diel_indices = [
        i for i, item in enumerate(data.get("MaterialStackup", []))
        if item.get("Type") == "Dielectric"
    ]
    if len(diel_indices) == 3:
        for idx, thick, mat in zip(
            diel_indices,
            (0.11, 1.24, 0.11),
            ("FR4 (2116 Prepreg, Er=4.29)", "FR4 Core", "FR4 (2116 Prepreg, Er=4.29)"),
        ):
            data["MaterialStackup"][idx]["Thickness"] = thick
            data["MaterialStackup"][idx]["Material"] = mat

    with open(gbrjob_path, "w") as f:
        json.dump(data, f, indent=2)


def export_board(key: str, skip_renders: bool = False):
    cfg = BOARDS[key]
    bdir = cfg["dir"]
    pcb_path = os.path.join(bdir, cfg["pcb"])
    fab_dir = os.path.join(bdir, "fab", "pcbway")
    render_dir = os.path.join(bdir, "renders")
    os.makedirs(fab_dir, exist_ok=True)
    os.makedirs(render_dir, exist_ok=True)

    # 1. Export PCBWay 4-layer Gerbers (incl. F.Fab, AuxOrigin=(BX0,BY1) matching CPL 0,0!) + Separate PTH/NPTH Excellon Drills
    with tempfile.TemporaryDirectory(prefix=f"jes_{key}_gerb_") as gdir:
        run([
            KICAD_CLI, "pcb", "export", "gerbers",
            "--output", gdir,
            "--layers", "F.Cu,In1.Cu,In2.Cu,B.Cu,F.Paste,B.Paste,F.Silkscreen,B.Silkscreen,F.Mask,B.Mask,F.Fab,Edge.Cuts",
            "--use-drill-file-origin",
            "--subtract-soldermask",
            "--check-zones",
            pcb_path,
        ])
        run([
            KICAD_CLI, "pcb", "export", "drill",
            "--output", gdir + "/",
            "--format", "excellon",
            "--drill-origin", "plot",
            "--excellon-separate-th",
            "--excellon-units", "mm",
            "--generate-map",
            "--map-format", "gerberx2",
            pcb_path,
        ])

        gbrjob_path = os.path.join(gdir, f"{cfg['prefix']}-job.gbrjob")
        patch_gbrjob_2116_stackup(gbrjob_path, cfg["impedance_controlled"])

        if cfg["sync_unpacked_dir"]:
            unpacked_dir = os.path.join(fab_dir, f"{cfg['prefix']}_pcbway_gerbers")
            if os.path.exists(unpacked_dir):
                shutil.rmtree(unpacked_dir)
            os.makedirs(unpacked_dir, exist_ok=True)
            for fn in sorted(os.listdir(gdir)):
                shutil.copy2(os.path.join(gdir, fn), os.path.join(unpacked_dir, fn))

        zip_path = os.path.join(fab_dir, f"{cfg['prefix']}_pcbway_gerbers.zip")
        with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as zf:
            for fn in sorted(os.listdir(gdir)):
                zf.write(os.path.join(gdir, fn), arcname=fn)
        print(f"[{key.upper()}] Exported Gerbers+PTH/NPTH ZIP: {zip_path} ({os.path.getsize(zip_path)//1024} KB)")

    # 2. Export Top Assembly Drawing PDF (F.Fab + Edge.Cuts showing all RefDes incl. R12..R19 / R15..R18)
    asm_pdf = os.path.join(fab_dir, f"{cfg['prefix']}_pcbway_assembly_top.pdf")
    run([
        KICAD_CLI, "pcb", "export", "pdf",
        "--output", asm_pdf,
        "--layers", "F.Fab,Edge.Cuts",
        "--include-border-title",
        pcb_path,
    ])
    print(f"[{key.upper()}] Exported Top Assembly PDF: {asm_pdf} ({os.path.getsize(asm_pdf)//1024} KB)")

    if skip_renders:
        return

    # 3. Build temporary populated PCB copy in bdir so ${KIPRJMOD}/../3dmodels/*.wrl resolves cleanly!
    pop_pcb = os.path.join(bdir, f"_tmp_{cfg['prefix']}_populated.kicad_pcb")
    try:
        board = pcbnew.LoadBoard(pcb_path)
        for fp in board.GetFootprints():
            if fp.GetReference() in cfg["dnp_populate_refs"]:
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

        run(common + [
            "--side", "top",
            "--rotate", "-46,0,24",
            "--zoom", "0.86",
            "--pan", "0,-0.35,0",
            "-o", os.path.join(render_dir, f"{rp}_finished_iso.png"),
            pop_pcb,
        ])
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
        run(common + [
            "--side", "top",
            "--rotate", "-46,0,24",
            "--zoom", "0.86",
            "--pan", "0,-0.35,0",
            "-o", os.path.join(render_dir, f"{rp}_pcba_as_delivered.png"),
            pcb_path,
        ])
        print(f"[{key.upper()}] Rendered all 4 views to {render_dir}")
    finally:
        for ext in (".kicad_pcb", ".kicad_prl", ".kicad_pro"):
            p = pop_pcb.replace(".kicad_pcb", ext)
            if os.path.exists(p):
                os.remove(p)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--board", choices=["console", "nes", "sms", "all"], default="all")
    ap.add_argument("--skip-renders", action="store_true")
    args = ap.parse_args()
    targets = ["console", "nes", "sms"] if args.board == "all" else [args.board]
    for t in targets:
        export_board(t, skip_renders=args.skip_renders)
