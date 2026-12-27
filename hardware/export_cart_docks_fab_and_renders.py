#!/usr/bin/env python3
"""
Export PCBWay 4-layer Gerbers/Drill ZIP (0.000mm CPL origin parity, separate PTH/NPTH drills,
F.Fab Gerber + Top Assembly PDF, job files that match the order form) and high-quality KiCad 10
raytraced 3D renders for JES-01 Rev 0.9, JES-DN72 Rev 0.6, and JES-DS50 Rev 0.6.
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
RSVG_CONVERT = "/opt/homebrew/bin/rsvg-convert"
PDFUNITE = "/opt/homebrew/bin/pdfunite"
HW_DIR = os.path.dirname(os.path.abspath(__file__))

BOARDS = {
    "console": {
        "dir": HW_DIR,
        "pcb": "jes_phase0.kicad_pcb",
        "prefix": "jes_phase0",
        "chip": "U2",
        "render_prefix": "jes_phase0",
        "sync_unpacked_dir": True,
        "prepreg_2116": True,
        "dnp_populate_refs": ("U1A", "U1B"),
        "assembly_notes": (
            "R77 to R84 stand inside the outline of U1B. FIT THEM: only the socket itself is left out.",
            "Do NOT wash this board, no ultrasonic bath (U3, J_SD). One reflow, 235 to 250 °C peak.",
        ),
    },
    "nes": {
        "dir": os.path.join(HW_DIR, "cart_dock_nes"),
        "pcb": "jes_nes_cart_dock.kicad_pcb",
        "prefix": "jes_nes_cart_dock",
        "chip": "U4",
        "render_prefix": "jes_nes_dock",
        "sync_unpacked_dir": False,
        "prepreg_2116": False,
        "dnp_populate_refs": ("J_NES",),
    },
    "sms": {
        "dir": os.path.join(HW_DIR, "cart_dock_sms"),
        "pcb": "jes_sms_cart_dock.kicad_pcb",
        "prefix": "jes_sms_cart_dock",
        "chip": "U4",
        "render_prefix": "jes_sms_dock",
        "sync_unpacked_dir": False,
        "prepreg_2116": False,
        "dnp_populate_refs": ("J_SMS",),
    },
}


def run(cmd):
    res = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"Command failed ({res.returncode}): {' '.join(cmd)}\n{res.stderr}")


def write_job_specs(gbrjob_path: str, prepreg_2116: bool):
    """Make the Gerber job file say what the order form says: ENIG, and the 2116 stackup on the console only.

    PCBWay stops an order when the files and the form disagree. KiCad writes finish "None" and its own default
    thicknesses, so the docks, which use PCBWay's standard stackup, must not name any.
    """
    if not os.path.exists(gbrjob_path):
        return
    with open(gbrjob_path, "r") as f:
        data = json.load(f)

    stackup = (
        "4 layers, 1.6 mm, ENIG. One 2116 prepreg (0.11 mm) L1-L2 and L3-L4. No impedance test needed. "
        if prepreg_2116
        else "4 layers, 1.6 mm, ENIG. PCBWay's standard stackup. "
    )
    data.setdefault("Header", {})["Comment"] = (
        stackup + "The small In1.Cu opening beside the RP2350B coil is intentional. "
        "Gerber & Excellon Drill Origin = Lower-Left Board Corner (0,0) matching CPL Centroid CSV."
    )
    specs = data.setdefault("GeneralSpecs", {})
    specs["Finish"] = "ENIG"
    specs.pop("ImpedanceControlled", None)

    dielectrics = [item for item in data.get("MaterialStackup", []) if item.get("Type") == "Dielectric"]
    if prepreg_2116 and len(dielectrics) == 3:
        for item, thick, mat in zip(
            dielectrics,
            (0.11, 1.24, 0.11),
            ("FR4 (2116 Prepreg, Er=4.29)", "FR4 Core", "FR4 (2116 Prepreg, Er=4.29)"),
        ):
            item["Thickness"] = thick
            item["Material"] = mat
    else:
        for item in dielectrics:
            item.pop("Thickness", None)
            item["Material"] = "FR4"

    with open(gbrjob_path, "w") as f:
        json.dump(data, f, indent=2)


def _span(refs):
    """'D1 to D5' for a run of three or more, 'D1, D3' otherwise."""
    nums = sorted(int(r[1:]) for r in refs)
    if len(nums) > 2 and nums[-1] - nums[0] == len(nums) - 1:
        return f"D{nums[0]} to D{nums[-1]}"
    return ", ".join(f"D{n}" for n in nums)


def assembly_pages(pcb_path: str, cfg: dict, workdir: str) -> list:
    """Two A4 pages for the assembler: the whole board, then the RP2350B and its coil enlarged.

    Pad 1 of every part that can go in backwards by eye (LEDs, tantalum, L1) is circled, and the notes say which end it is.
    So are the shell legs that have to be soldered by hand.
    """
    board = pcbnew.LoadBoard(pcb_path)
    svg = os.path.join(workdir, "art.svg")
    run([
        KICAD_CLI, "pcb", "export", "svg",
        "--output", svg,
        "--mode-single",
        "--layers", "F.Fab,F.Silkscreen,Edge.Cuts",
        "--black-and-white",
        "--sketch-pads-on-fab-layers",
        "--crossout-DNP-footprints-on-fab-layers",
        "--exclude-drawing-sheet",
        "--page-size-mode", "0",
        pcb_path,
    ])
    with open(svg) as f:
        art = f.read()
    art = art[art.index("<svg"):]
    body = art[art.index(">") + 1:art.rindex("</svg>")]

    mm = pcbnew.ToMM
    parts = {fp.GetReference(): fp for fp in board.GetFootprints()}
    leds = [r for r in parts if r[0] == "D" and r[1:].isdigit()]
    tantalum = [r for r, fp in parts.items() if "CP_EIA" in str(fp.GetFPID().GetLibItemName())]

    def pad1(ref):
        p = parts[ref].FindPadByNumber("1").GetPosition()
        return mm(p.x), mm(p.y)

    name = f"{board.GetTitleBlock().GetTitle()}   {board.GetTitleBlock().GetRevision()}"
    marked = f"LEDs {_span(leds)}: cathode to pad 1."
    if tantalum:
        marked += f" {', '.join(sorted(tantalum))} (tantalum): positive end, the one with the stripe, to pad 1."
    marked += " L1 (coil): white dot to pad 1, see page 2."

    # Connector shell legs go through the board. Legs without a paste opening come out of the oven unsoldered.
    legs = {True: [], False: []}
    for ref, fp in parts.items():
        if not fp.IsDNP() and ref.startswith("J_"):
            legs[True] += [(ref, p) for p in fp.Pads() if p.GetAttribute() == pcbnew.PAD_ATTRIB_PTH and p.IsOnLayer(pcbnew.F_Paste)]
            legs[False] += [(ref, p) for p in fp.Pads() if p.GetAttribute() == pcbnew.PAD_ATTRIB_PTH and not p.IsOnLayer(pcbnew.F_Paste)]
    by_hand, in_oven = (", ".join(sorted({ref for ref, _ in legs[k]})) for k in (False, True))
    bare = [(mm(p.GetPosition().x), mm(p.GetPosition().y)) for _, p in legs[False]]
    solder = f"{in_oven}: check that the shell legs are fully soldered."
    if bare:
        solder = f"{by_hand}: HAND-SOLDER its {len(bare)} shell legs, circled below (no paste on them). " + solder

    box = board.GetBoardEdgesBoundingBox()
    left, top, right, bottom = mm(box.GetLeft()) - 1, mm(box.GetTop()) - 4, mm(box.GetRight()) + 1, mm(box.GetBottom()) + 6
    chip = parts[cfg["chip"]].GetPosition()
    pages = [
        (
            f"{name}: assembly, top side", "All parts go on the top side. Parts crossed out with an X are NOT fitted (DNP).", [marked, solder, *cfg.get("assembly_notes", ())],
            (left, top, right - left, bottom - top), [(*pad1(r), 1.3) for r in leds + tantalum + ["L1"]] + [(x, y, 2.4) for x, y in bare],
        ),
        (
            f"{name}: detail around {cfg['chip']}, top side",
            "L1 IS POLARIZED. The white dot on the part goes to pad 1, circled below, beside the dot printed on the board.",
            ["Go by the dot on the part itself, not by the reel drawing in its datasheet. Pad 1 is the +1V1 side. Pad 2 is VREG_LX."],
            (mm(chip.x) - 16.5, mm(chip.y) - 10.15, 33.0, 19.5), [(*pad1("L1"), 1.0)],
        ),
    ]
    out = []
    for n, (title, bold, plain, (x, y, w, h), rings) in enumerate(pages, 1):
        py = 27.5 + 6.5 * len(plain)
        k = min(281.0 / w, (204.0 - py) / h)
        px = 8 + (281.0 - w * k) / 2
        circles = "".join(
            f'<circle cx="{px + (cx - x) * k:.2f}" cy="{py + (cy - y) * k:.2f}" r="{radius * k:.2f}" fill="none" stroke="black" stroke-width="0.6"/>'
            for cx, cy, radius in rings
        )
        notes = "".join(f'<text x="8" y="{26.5 + 6.5 * i:.1f}" font-size="4.2">{line}</text>\n' for i, line in enumerate(plain))
        page = f'''<svg xmlns="http://www.w3.org/2000/svg" width="297mm" height="210mm" viewBox="0 0 297 210">
<rect width="297" height="210" fill="white"/>
<g font-family="Helvetica" fill="black">
<text x="8" y="11" font-size="4.6" font-weight="bold">{title}</text>
<text x="8" y="19.5" font-size="5.4" font-weight="bold">{bold}</text>
{notes}</g>
<svg x="{px:.2f}" y="{py:.2f}" width="{w * k:.2f}" height="{h * k:.2f}" viewBox="{x:.3f} {y:.3f} {w:.3f} {h:.3f}">{body}</svg>
<rect x="{px:.2f}" y="{py:.2f}" width="{w * k:.2f}" height="{h * k:.2f}" fill="none" stroke="black" stroke-width="0.3"/>
{circles}
</svg>'''
        page_svg = os.path.join(workdir, f"page{n}.svg")
        with open(page_svg, "w") as f:
            f.write(page)
        out.append(os.path.join(workdir, f"{n}.pdf"))
        run([RSVG_CONVERT, "-f", "pdf", "-o", out[-1], page_svg])
    return out


def export_order_files(cfg: dict, gdir: str):
    """Gerbers, drill files and job file for PCBWay. verify_all_ics.py calls this too, to compare the ZIP with the board."""
    pcb_path = os.path.join(cfg["dir"], cfg["pcb"])
    # 4-layer Gerbers (incl. F.Fab, AuxOrigin=(BX0,BY1) matching CPL 0,0!) + Separate PTH/NPTH Excellon Drills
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
    write_job_specs(os.path.join(gdir, f"{cfg['prefix']}-job.gbrjob"), cfg["prepreg_2116"])


def export_assembly_pdf(cfg: dict, pdf_path: str):
    """Top assembly drawing: whole board on page 1, the RP2350B area enlarged on page 2. verify_all_ics.py calls this too."""
    with tempfile.TemporaryDirectory(prefix="jes_asm_") as adir:
        run([PDFUNITE, *assembly_pages(os.path.join(cfg["dir"], cfg["pcb"]), cfg, adir), pdf_path])


def export_board(key: str, skip_renders: bool = False):
    cfg = BOARDS[key]
    bdir = cfg["dir"]
    pcb_path = os.path.join(bdir, cfg["pcb"])
    fab_dir = os.path.join(bdir, "fab", "pcbway")
    render_dir = os.path.join(bdir, "renders")
    os.makedirs(fab_dir, exist_ok=True)
    os.makedirs(render_dir, exist_ok=True)

    # 1. Gerbers + PTH/NPTH drills -> ZIP
    with tempfile.TemporaryDirectory(prefix=f"jes_{key}_gerb_") as gdir:
        export_order_files(cfg, gdir)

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

    # 2. Top assembly drawing
    asm_pdf = os.path.join(fab_dir, f"{cfg['prefix']}_pcbway_assembly_top.pdf")
    export_assembly_pdf(cfg, asm_pdf)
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
