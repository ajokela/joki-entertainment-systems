#!/usr/bin/env python3
"""
Export exact, assembly-aligned 3D meshes for the JES Console Rev 0.5
Blender isometric exploded-assembly animation:
  - Full-color Rev 0.5 PCB with SMT + DIP-40 sockets (KiCad GLB)
  - Separate W65C02S (U1A) & Z84C00 (U1B) DIP-40 chips (KiCad GLB)
  - Exact McMaster-Carr 92095A183 M3x12mm screw tessellated from user's .STEP (KiCad GLB)
  - Assembly-aligned high-res OpenSCAD STLs for bottom, top, trim, 3x TIR light tunnels,
    clear acrylic showcase window, and 4x rubber feet.
"""

import os
import shutil
import subprocess
import tempfile
import pcbnew
import wx

wx.DisableAsserts()
_WX_APP = wx.App(False)

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT_DIR = os.path.join(ROOT, "renders", "exploded_assembly", "assets")
KICAD_CLI = "/opt/homebrew/bin/kicad-cli"
OPENSCAD = "/opt/homebrew/bin/openscad"
PCB_SRC = os.path.join(ROOT, "hardware", "jes_phase0.kicad_pcb")
SCREW_STEP = os.path.expanduser(
    "~/Downloads/92095A183_18-8 Stainless Steel Button Head Hex-Drive Screw.STEP"
)

# Wrapper OpenSCAD file that reuses exact dimensions/modules from enclosures/jes_console_case.scad
# WITHOUT print-bed rotations, so every single part exports in exact assembled coordinates!
WRAPPER_TAIL = r"""
$fn = 48;
EXPORT_ITEM = "bottom";

module acrylic_window() {
    // Exact 1.25mm clear acrylic sheet seated in the roof underside rebate (55.1 x 60.6 mm)
    translate([ox + 6.4, oy + 5.4, total_h - roof_t])
        cbox(54.7, 60.2, 1.2, 1.5);
}

module rubber_feet() {
    px = deck_overhang;
    py = deck_overhang;
    for (fx = [px + 12, px + plinth_w - 12], fy = [py + 12, py + plinth_h - 12]) {
        // 3/8" (9.5mm) diameter x 2.4mm tall chamfered rubber bumper seated 0.8mm into pocket
        translate([fx, fy, -1.6]) {
            hull() {
                translate([0, 0, 0.5]) cylinder(d = 9.5, h = 1.9);
                cylinder(d = 8.4, h = 0.05);
            }
        }
    }
}

module trim_front_asm() {
    translate([bevel + 1.2, 0.0, total_h - bevel - 4.0])
        cube([deck_w - 2 * (bevel + 1.2), 1.3, 2.0]);
}

module trim_top_asm() {
    translate([ox + 66.7, oy + 14.7, total_h - 0.8])
        cube([57.6, 1.6, 1.0]);
}

module lightpipe_spine_asm() {
    translate([ox + 23.2, oy + 1.6, 14.2])
        cube([89.0 - 23.2, 1.4, 1.4]);
}

if (EXPORT_ITEM == "bottom") {
    console_bottom();
} else if (EXPORT_ITEM == "top") {
    console_top();
} else if (EXPORT_ITEM == "trim_front") {
    trim_front_asm();
} else if (EXPORT_ITEM == "trim_top") {
    trim_top_asm();
} else if (EXPORT_ITEM == "lightpipe_d3") {
    tir_light_pipe(23.2, 3.2);
} else if (EXPORT_ITEM == "lightpipe_d4") {
    tir_light_pipe(49.8, 3.2);
} else if (EXPORT_ITEM == "lightpipe_d2") {
    tir_light_pipe(89.0, 5.8);
} else if (EXPORT_ITEM == "lightpipe_spine") {
    lightpipe_spine_asm();
} else if (EXPORT_ITEM == "acrylic_window") {
    acrylic_window();
} else if (EXPORT_ITEM == "rubber_feet") {
    rubber_feet();
}
"""


def run(cmd):
    print("+", " ".join(cmd))
    subprocess.run(cmd, check=True)


def export_kicad_glbs():
    os.makedirs(OUT_DIR, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="jes_exp_glb_") as tmp:
        # 1. Board + ALL SMT + DIP-40 sockets ONLY (no DIP-40 chips yet!)
        pcb_sock = os.path.join(tmp, "jes_pcb_sockets.kicad_pcb")
        b = pcbnew.LoadBoard(PCB_SRC)
        for ref in ("U1A", "U1B"):
            fp = b.FindFootprintByReference(ref)
            fp.SetDNP(False)
            # Keep only the socket model (index 0); remove the DIP-40 IC chip model (index 1)
            models = list(fp.Models())
            fp.Models().clear()
            for m in models:
                if "Socket" in m.m_Filename:
                    fp.Add3DModel(m)
        pcbnew.SaveBoard(pcb_sock, b)
        run([
            KICAD_CLI, "pcb", "export", "glb",
            "--force",
            "--subst-models",
            "--include-tracks",
            "--include-pads",
            "--include-silkscreen",
            "--include-soldermask",
            "--user-origin", "32x130mm",
            "-o", os.path.join(OUT_DIR, "console_pcb_with_sockets.glb"),
            pcb_sock,
        ])

        # 2. Separate W65C02S (U1A) & Z84C00 (U1B) DIP-40 IC chips (exact socket coordinates!)
        pcb_chips = os.path.join(tmp, "jes_pcb_chips.kicad_pcb")
        b2 = pcbnew.LoadBoard(PCB_SRC)
        for ref in ("U1A", "U1B"):
            fp = b2.FindFootprintByReference(ref)
            fp.SetDNP(False)
            models = list(fp.Models())
            fp.Models().clear()
            for m in models:
                if "Socket" not in m.m_Filename:
                    fp.Add3DModel(m)
        pcbnew.SaveBoard(pcb_chips, b2)

        for ref, out_name in [("U1A", "cpu_w65c02s.glb"), ("U1B", "cpu_z84c00.glb")]:
            run([
                KICAD_CLI, "pcb", "export", "glb",
                "--force",
                "--subst-models",
                "--no-board-body",
                "--component-filter", ref,
                "--user-origin", "32x130mm",
                "-o", os.path.join(OUT_DIR, out_name),
                pcb_chips,
            ])

        # 3. Tessellate user's exact McMaster-Carr 92095A183 .STEP screw at origin (0,0,0)!
        assert os.path.exists(SCREW_STEP), f"Missing screw STEP file: {SCREW_STEP}"
        screw_copy = os.path.join(tmp, "screw_92095A183.step")
        shutil.copy2(SCREW_STEP, screw_copy)

        pcb_screw = os.path.join(tmp, "jes_screw_only.kicad_pcb")
        b3 = pcbnew.LoadBoard(PCB_SRC)
        h1 = b3.FindFootprintByReference("H1")
        h1.SetDNP(False)
        h1.SetPosition(pcbnew.VECTOR2I(pcbnew.FromMM(32.0), pcbnew.FromMM(130.0)))
        h1.SetOrientationDegrees(0.0)
        h1.Models().clear()
        m = pcbnew.FP_3DMODEL()
        m.m_Filename = screw_copy
        h1.Add3DModel(m)
        pcbnew.SaveBoard(pcb_screw, b3)

        run([
            KICAD_CLI, "pcb", "export", "glb",
            "--force",
            "--no-board-body",
            "--component-filter", "H1",
            "--user-origin", "32x130mm",
            "-o", os.path.join(OUT_DIR, "screw_92095A183.glb"),
            pcb_screw,
        ])


def export_enclosure_stls():
    os.makedirs(OUT_DIR, exist_ok=True)
    src_scad = open(os.path.join(ROOT, "enclosures", "jes_console_case.scad")).read()
    # Strip the top-level PART dispatch block so ONLY the requested EXPORT_ITEM renders!
    base_scad = src_scad.split('if (PART == "bottom")')[0]
    wrapper_path = os.path.join(OUT_DIR, "_asm_wrapper.scad")
    with open(wrapper_path, "w") as f:
        f.write(base_scad + "\n" + WRAPPER_TAIL)

    items = [
        "bottom",
        "top",
        "trim_front",
        "trim_top",
        "lightpipe_d3",
        "lightpipe_d4",
        "lightpipe_d2",
        "lightpipe_spine",
        "acrylic_window",
        "rubber_feet",
    ]
    for item in items:
        out_stl = os.path.join(OUT_DIR, f"console_{item}.stl")
        run([
            OPENSCAD,
            "-D", f'EXPORT_ITEM="{item}"',
            "-o", out_stl,
            wrapper_path,
        ])
    os.remove(wrapper_path)


if __name__ == "__main__":
    import sys
    if "--stls-only" not in sys.argv:
        export_kicad_glbs()
    export_enclosure_stls()
    print("\n=== Exported Assets ===")
    for fn in sorted(os.listdir(OUT_DIR)):
        p = os.path.join(OUT_DIR, fn)
        print(f"  {fn:36s} {os.path.getsize(p)/1024:8.1f} KB")
