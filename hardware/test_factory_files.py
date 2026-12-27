#!/usr/bin/env python3
"""
Does verify_all_ics.py notice faults in the files that go to PCBWay?

Damages copies of the hardware folder, runs the real script on them and expects every fault to be named in a [FAIL] line.
Nothing in the project itself is changed. Takes about half a minute.

Run with KiCad's Python:
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      hardware/test_factory_files.py
"""

import csv
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from concurrent.futures import ThreadPoolExecutor

HW = os.path.dirname(os.path.abspath(__file__))
CONSOLE = ("fab/pcbway", "jes_phase0")
NES = ("cart_dock_nes/fab/pcbway", "jes_nes_cart_dock")
SMS = ("cart_dock_sms/fab/pcbway", "jes_sms_cart_dock")


def path(hw, board, ending):
    return os.path.join(hw, board[0], f"{board[1]}_pcbway_{ending}")


def edit_text(file_path, change):
    with open(file_path) as f:
        text = f.read()
    changed = change(text)
    assert changed != text, f"nothing to change in {file_path}"
    with open(file_path, "w") as f:
        f.write(changed)


def edit_zip(hw, board, change):
    """Let `change` alter the files of a Gerber ZIP as a dictionary: name without the board's prefix -> bytes."""
    zip_path, prefix = path(hw, board, "gerbers.zip"), board[1] + "-"
    with zipfile.ZipFile(zip_path) as z:
        files = {n[len(prefix):]: z.read(n) for n in z.namelist()}
    change(files)
    with zipfile.ZipFile(zip_path, "w") as z:
        for name, data in files.items():
            z.writestr(prefix + name, data)


def edit_csv(csv_path, change):
    """Let `change` alter the rows of a CSV file as a dictionary: first designator -> row. It returns the rows to write."""
    with open(csv_path, newline="") as f:
        head, *rows = csv.reader(f)
    key = head.index("Designator")
    rows = change({r[key].split(",")[0]: r for r in rows})
    with open(csv_path, "w", newline="") as f:
        csv.writer(f).writerows([head, *rows])


def export_again(hw, board):
    script = os.path.join(hw, "export_cart_docks_fab_and_renders.py")
    subprocess.run([sys.executable, script, "--board", board, "--skip-renders"], check=True, capture_output=True)


# What is done to each copy before the check runs

def nothing(hw):
    pass


def gerbers(hw):
    def console(f):
        f["F_Cu.gtl"] = b""
        del f["F_Mask.gts"]
        f["In1_Cu.g1"], f["In2_Cu.g2"] = f["In2_Cu.g2"], f["In1_Cu.g1"]

    def nes(f):
        f["B_Cu.gbl"] = re.sub(rb"\nX-?\d+Y-?\d+D01\*", b"", f["B_Cu.gbl"], count=1)  # one stroke of copper
        f["PTH.drl"] = re.sub(rb"\nX(\d+)\.\d+Y", rb"\nX\1.999Y", f["PTH.drl"], count=1)  # one hole, less than 1 mm
        f["old.drl"] = f["PTH.drl"]

    edit_zip(hw, CONSOLE, console)
    edit_zip(hw, NES, nes)
    os.remove(path(hw, SMS, "gerbers.zip"))


def placement(hw):
    def rows(r):
        r["U17"][3] = str(float(r["U17"][3]) + 0.1)
        r["U4"][5] = str((float(r["U4"][5]) + 180) % 360)
        r["U6"][6] = "Bottom"
        r["R8"][1] = "10k"
        r["U21"][2] = "SOT-23-6"
        del r["C1"]
        socket = ["U1A", *r["U2"][1:]]  # hand-soldered, must not be in the file
        return [*r.values(), r["D1"], socket]

    edit_csv(path(hw, CONSOLE, "centroid_pos.csv"), rows)
    open(path(hw, NES, "centroid_pos.csv"), "w").close()
    os.remove(path(hw, SMS, "centroid_pos.csv"))


def parts_list(hw):
    def rows(r):
        r["C2"][2] = "50"
        r["U1A"][7] = "Populate SMT (Top Side)"
        r["R8"][4] = "RC0402FR-0733RL"  # 33 ohm instead of 1k, same size
        r["C8"][4] = "GRM155R71E104KE14D"  # 100 nF instead of 15 pF, same size
        return r.values()

    edit_csv(path(hw, CONSOLE, "bom.csv"), rows)


def assembly_drawing(hw):
    shutil.copy(path(hw, SMS, "assembly_top.pdf"), path(hw, CONSOLE, "assembly_top.pdf"))
    os.remove(path(hw, NES, "assembly_top.pdf"))


def board_changed(hw):
    """The mistake that is easy to make: a track is moved, and nobody runs the export script."""
    edit_text(os.path.join(hw, "cart_dock_sms", "jes_sms_cart_dock.kicad_pcb"),
              lambda s: re.sub(r"(\(segment\b.*?\(end [\d.]+ )([\d.]+)\)", lambda m: f"{m[1]}{float(m[2]) + 0.001:.6f})", s, count=1, flags=re.S))


def board_changed_and_exported(hw):
    board_changed(hw)
    export_again(hw, "sms")


def export_script_broken(hw):
    """A fresh export now has the same fault as the files, so comparing the two is not enough."""
    edit_text(os.path.join(hw, "export_cart_docks_fab_and_renders.py"),
              lambda s: s.replace("F.Mask,", "").replace('"--use-drill-file-origin",', ""))
    export_again(hw, "sms")


CASES = (nothing, gerbers, placement, parts_list, assembly_drawing, board_changed, board_changed_and_exported, export_script_broken)


def run_check(damage):
    """Exit code and [FAIL] lines of verify_all_ics.py on a damaged copy of the hardware folder."""
    with tempfile.TemporaryDirectory(prefix="jes_factory_") as tmp:
        hw = os.path.join(tmp, "hardware")
        shutil.copytree(HW, hw, ignore=shutil.ignore_patterns("renders", "3dmodels", "__pycache__", ".DS_Store"))
        os.symlink(os.path.join(HW, "..", "firmware"), os.path.join(tmp, "firmware"))
        damage(hw)
        r = subprocess.run([sys.executable, os.path.join(hw, "verify_all_ics.py")], capture_output=True, text=True)
        assert "Traceback" not in r.stderr, r.stderr
        return r.returncode, [line for line in r.stdout.splitlines() if "[FAIL]" in line]


class FactoryFiles(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with ThreadPoolExecutor(4) as pool:  # side by side, as each takes about 10 s
            cls.results = dict(zip(CASES, pool.map(run_check, CASES)))

    def faults(self, case):
        code, fails = self.results[case]
        self.assertEqual((code, bool(fails)), (1, True))
        return fails

    def assert_named(self, fails, *words):
        """One [FAIL] line has all these words. Only whole words count: U1 is not U17."""
        lines = [set(re.findall(r"[\w.-]+", line)) for line in fails]
        self.assertTrue(any(all(set(w.split()) <= line for w in words) for line in lines), f"no [FAIL] line names {words}, only {fails}")

    def test_files_as_they_are_pass(self):
        self.assertEqual(self.results[nothing], (0, []))

    def test_every_damaged_gerber_or_drill_file_is_named_and_no_other(self):
        fails = self.faults(gerbers)
        self.assertEqual(set(re.findall(r"jes_\w+-\w+\.(?:g\w+|drl)", " ".join(fails))), {
            "jes_phase0-F_Cu.gtl", "jes_phase0-F_Mask.gts", "jes_phase0-In1_Cu.g1", "jes_phase0-In2_Cu.g2",
            "jes_nes_cart_dock-B_Cu.gbl", "jes_nes_cart_dock-PTH.drl", "jes_nes_cart_dock-old.drl",
        })
        self.assert_named(fails, "SMS Dock", "jes_sms_cart_dock_pcbway_gerbers.zip")

    def test_every_wrong_row_for_the_pick_and_place_machine_is_named(self):
        fails = self.faults(placement)
        for ref in ("U17", "U4", "U6", "R8", "U21", "C1", "D1", "U1A"):
            with self.subTest(ref):
                self.assert_named(fails, "Console placement", ref)
        self.assert_named(fails, "NES Dock placement")
        self.assert_named(fails, "SMS Dock placement", "jes_sms_cart_dock_pcbway_centroid_pos.csv")

    def test_every_wrong_row_in_the_parts_list_is_named(self):
        fails = self.faults(parts_list)
        for ref in ("C2", "U1A", "R8", "C8"):
            with self.subTest(ref):
                self.assert_named(fails, "Console BOM", ref)

    def test_missing_or_wrong_assembly_drawing_is_named(self):
        fails = self.faults(assembly_drawing)
        self.assert_named(fails, "Console", "jes_phase0_pcbway_assembly_top.pdf")
        self.assert_named(fails, "NES Dock", "jes_nes_cart_dock_pcbway_assembly_top.pdf")

    def test_board_changed_after_the_export_is_noticed(self):
        self.assert_named(self.faults(board_changed), "SMS Dock Gerber")

    def test_exporting_again_cures_it(self):
        self.assertEqual(self.results[board_changed_and_exported], (0, []))

    def test_layer_or_zero_point_forgotten_by_the_export_script_is_noticed(self):
        fails = self.faults(export_script_broken)
        self.assert_named(fails, "SMS Dock", "jes_sms_cart_dock-F_Mask.gts missing")
        self.assert_named(fails, "SMS Dock", "outline does not start at")


if __name__ == "__main__":
    unittest.main()
