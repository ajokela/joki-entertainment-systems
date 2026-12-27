#!/usr/bin/env python3
"""
Does a game cartridge reach the slot's contacts when it stands in the dock's case?

Compares published cartridge and slot sizes with the numbers in the two dock cases. All sizes in mm.
  Cartridge outside: NES 120 x 17 (ConsoleMods), SMS 109.1 x 16.9 (SMS Power).
  Card edge inside the cartridge's rim: NES 5.8 to 6.6, SMS 5.0 to 5.5. Nobody publishes this, it is read off
  photos with the contact spacing as the scale.
  Slots: common 2.50/2.54 mm slot with feet 15.5 tall, 8.5 deep; Sullins EBC 15.49 tall, 7.54 deep.
  The slot's springs touch the card 4.0 to 5.1 below the slot's top.
"""
import itertools
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SPRING = (4.0, 5.1)
PRINT_TOL = 0.2
COMMON = ((15.3, 15.7), (8.3, 8.7))
SULLINS = ((15.49, 15.49), (7.54, 7.54))
DOCKS = {
    # contact_from: where the card's contacts start, measured from the card edge
    "NES": dict(scad="jes_nes_dock_case.scad", size=(120.0, 17.0), rim=(106.0, 17.0), inside=(5.8, 6.6),
                contact_from=1.6, slot_body=(98.42, 9.40), slots={"common slot": COMMON, "Sullins EBC": SULLINS}),
    "SMS": dict(scad="jes_sms_dock_case.scad", size=(109.1, 16.9), rim=None, inside=(5.0, 5.5),
                contact_from=0.5, slot_body=(70.48, 9.40), slots={"Sullins EBC25DCWN": SULLINS}),
}


def constants(path):
    """Plain `name = expression;` lines of the .scad file, worked out in order."""
    values = {}
    for name, expr in re.findall(r"^(\w+)\s*=\s*([^;\"]+);", open(path).read(), re.M):
        if re.fullmatch(r"[\w\s.+\-*/()]+", expr):
            try:
                values[name] = float(eval(expr, {"__builtins__": {}}, values))
            except NameError:
                pass
    return values


def main():
    failed = 0

    def check(ok, text):
        nonlocal failed
        failed += not ok
        print(f"  [{'PASS' if ok else 'FAIL'}] {text}")

    for dock, d in DOCKS.items():
        c = constants(os.path.join(HERE, d["scad"]))
        print(f"\n=== {dock} dock: cartridge in the case ===")
        side = [(c["well_w"] - d["size"][0]) / 2, (c["well_d"] - d["size"][1]) / 2]
        check(min(side) >= 0.5, f"{dock} cartridge fits the well with {side[0]:.2f} and {side[1]:.2f} mm on each side")
        stop = c.get("z_rim_stop", c["z_well_floor"])
        if d["rim"]:
            gap = [(c["rim_w"] - d["rim"][0]) / 2, (c["rim_d"] - d["rim"][1]) / 2]
            check(min(gap) >= 0.5, f"{dock} rim fits the opening in the floor with {gap[0]:.2f} and {gap[1]:.2f} mm on each side")
            check(c["rim_ledge_x"] >= d["slot_body"][0] / 2 + 0.5, f"{dock} rim ledges stay clear of the slot's body")
            check(c["z_rim_stop"] - c["z_rim_under"] >= 0.8, f"{dock} rim ledges are at least 0.8 mm thick")
            check(stop - PRINT_TOL - c["z_pcb_top"] >= 0.7, f"{dock} rim stops above the 0.7 mm resistor packs")
        for name, (heights, depths) in d["slots"].items():
            touch = []
            for h, depth, inside, tol in itertools.product(heights, depths, d["inside"], (-PRINT_TOL, PRINT_TOL)):
                goes_in = min(depth, c["z_pcb_top"] + h - (stop + tol) - inside)
                touch += [goes_in - SPRING[1], goes_in - SPRING[0]]
            check(min(touch) > d["contact_from"],
                  f"{dock} cartridge, {name}: the springs touch {min(touch):.1f} to {max(touch):.1f} mm from the card edge "
                  f"(contacts start at {d['contact_from']})")
    print("\nCARTRIDGE FIT: " + (f"{failed} CHECK(S) FAILED" if failed else "ALL CHECKS PASSED"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
