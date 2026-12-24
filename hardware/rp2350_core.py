#!/usr/bin/env python3
"""
Core supply, decoupling and crystal layout for the RP2350B, shared by all three JES boards.

All coordinates are in the chip's own frame: origin at the chip centre, chip at 0 degrees
(pin 1 top-left), x to the right, y down, millimetres. Frame.out() turns them into board
coordinates for whatever angle the chip is placed at.

The regulator block (pins 61..65, CIN, COUT, coil, VREG_AVDD filter) copies Raspberry Pi's
RP2350 minimal design R4, as the datasheet asks (section 6.3.8, figures 25 to 28). That board
uses the 60-pin chip. The five regulator pins sit in the same order on the 80-pin chip, so the
block is moved by (+1.0, -1.5) mm to land on them.

Used by the build scripts in two steps:
  prepare:   core = RP2350Core(builder, "U4", refs); core.place(); core.route()
  finalize:  pour(board, "U4")
"""

import math
import re
import pcbnew

# --- Parts -----------------------------------------------------------------------------------
# Same part numbers as Raspberry Pi's published parts list, except the crystal circuit's 1k and
# 27R values, which are the same Yageo 0402 series.
KINDS = {
    "C4u7":  dict(value="4.7uF", lib="JES_Custom", fp_name="C_0402_1005Metric_RP2350_Wide", mfg="Murata",
                  mpn="GRM155R60J475ME47D", desc="CAP CER 4.7UF 6.3V X5R 0402"),
    "C100n": dict(value="100nF", lib="Capacitor_SMD", fp_name="C_0402_1005Metric", mfg="Murata",
                  mpn="GRM155R71E104KE14D", desc="CAP CER 100NF 25V X7R 0402"),
    "C15p":  dict(value="15pF", lib="Capacitor_SMD", fp_name="C_0402_1005Metric", mfg="Murata",
                  mpn="GRM1555C1H150JA01D", desc="CAP CER 15PF 50V C0G 0402"),
    "R33":   dict(value="33R", lib="Resistor_SMD", fp_name="R_0402_1005Metric", mfg="Yageo",
                  mpn="RC0402FR-0733RL", desc="RES 33R 1% 0402"),
    "R27":   dict(value="27R", lib="Resistor_SMD", fp_name="R_0402_1005Metric", mfg="Yageo",
                  mpn="RC0402FR-0727RL", desc="RES 27R 1% 0402"),
    "R1k":   dict(value="1k", lib="Resistor_SMD", fp_name="R_0402_1005Metric", mfg="Yageo",
                  mpn="RC0402FR-071KL", desc="RES 1K 1% 0402"),
    "L3u3":  dict(value="3.3uH", lib="JES_Custom", fp_name="L_2016_AOTA-B201610S3R3", mfg="Abracon",
                  mpn="AOTA-B201610S3R3-101-T", desc="IND 3.3UH 2016 SHIELDED, POLARITY MARKED (RP2350 QUALIFIED)"),
    "XTAL":  dict(value="12MHz", lib="Crystal", fp_name="Crystal_SMD_3225-4Pin_3.2x2.5mm", mfg="Abracon",
                  mpn="ABM8-272-T3", desc="XTAL 12.000MHZ 10PF SMD 3225 (RP2350 Certified)"),
}

L1_NOTE = " - POLARIZED: white dot on the part goes to pad 1 (+1V1), beside the dot printed on the board"

# role: (kind, x, y, angle, {pad: net})
PLACEMENT = {
    # Regulator
    "CIN":   ("C4u7", 3.00, -6.11,   0, {"1": "+3V3", "2": "GND"}),
    "COUT":  ("C4u7", 3.00, -7.05,   0, {"1": "+1V1", "2": "GND"}),
    "L":     ("L3u3", 3.00, -8.70,   0, {"1": "+1V1", "2": "VREG_LX"}),
    "CFILT": ("C4u7", 5.20, -6.55, -90, {"1": "VREG_AVDD", "2": "GND"}),
    "RFILT": ("R33",  5.20, -8.45, -90, {"1": "+3V3", "2": "VREG_AVDD"}),
    # One capacitor per supply pin; 59+60 and 68+69 share one each, as on Raspberry Pi's board
    "C5":  ("C100n", -6.75, -2.30, 180, {"1": "+3V3", "2": "GND"}),
    "C10": ("C100n", -6.75, -0.20, 180, {"1": "+1V1", "2": "GND"}),
    "C15": ("C100n", -6.75,  1.90, 180, {"1": "+3V3", "2": "GND"}),
    "C24": ("C100n", -3.00,  6.75, -90, {"1": "+3V3", "2": "GND"}),
    "C29": ("C100n", -0.95,  6.75, -90, {"1": "+3V3", "2": "GND"}),
    "C32": ("C4u7",   0.95,  6.75, -90, {"1": "+1V1", "2": "GND"}),
    "C41": ("C100n",  6.75,  4.30,   0, {"1": "+3V3", "2": "GND"}),
    "C50": ("C100n",  7.00,  0.62,   0, {"1": "+3V3", "2": "GND"}),
    "C51": ("C100n",  7.00, -0.62,   0, {"1": "+1V1", "2": "GND"}),
    "C60": ("C100n",  6.75, -3.80,   0, {"1": "+3V3", "2": "GND"}),
    "C69": ("C100n", -1.10, -8.90,  90, {"1": "+3V3", "2": "GND"}),
    "C76": ("C100n", -4.60, -6.90, 180, {"1": "+3V3", "2": "GND"}),
    # Crystal
    "Y":   ("XTAL", -1.40, 11.65,   0, {"1": "XIN", "2": "GND", "3": "XOUT", "4": "GND"}),
    "RX":  ("R1k",   0.30,  8.60, -90, {"1": "XOUT_R", "2": "XOUT"}),
    "CXI": ("C15p", -2.20,  9.35, 180, {"1": "XIN", "2": "GND"}),
    "CXO": ("C15p",  1.72,  9.35,   0, {"1": "XOUT", "2": "GND"}),
    # USB series resistors (docks only; the console has them beside its USB socket)
    "RDM": ("R27",   0.90, -8.90, -90, {"1": "USB_DM_CONN", "2": "USB_DM"}),
    "RDP": ("R27",  -0.10, -8.90, -90, {"1": "USB_DP_CONN", "2": "USB_DP"}),
}

# --- Copper ----------------------------------------------------------------------------------
# (role that must be present or None, net, width, points). An int is a chip pin.
TOP_COPPER = [
    # Regulator. LX passes between the pads of CIN and COUT; feedback comes from COUT, not the coil.
    ("L", "VREG_LX", 0.25, [63, (3.00, -7.60)]),
    ("L", "VREG_LX", 0.40, [(3.00, -7.60), (3.70, -8.30), (3.70, -8.70)]),
    ("COUT", "+1V1", 0.46, [(2.42, -7.05), (2.30, -7.45)]),
    ("COUT", "+1V1", 0.60, [(2.30, -7.45), (2.30, -8.70)]),
    ("COUT", "+1V1", 0.55, [(2.40, -7.05), (1.92, -7.05), (1.50, -7.05)]),
    ("COUT", "+1V1", 0.60, [(1.50, -6.70), (1.50, -7.05), (1.50, -7.30)]),
    ("COUT", "+1V1", 0.16, [65, (2.20, -5.60), (1.92, -5.88), (1.92, -7.05)]),
    ("CIN", "+3V3", 0.20, [64, (2.60, -5.70), (2.485, -5.90), (2.485, -6.11)]),
    ("CIN", "+3V3", 0.20, [64, (2.60, -4.25)]),
    ("CIN", "+3V3", 0.40, [(2.60, -4.25), (2.60, -3.60)]),
    ("CIN", "+3V3", 0.50, [(2.35, -3.60), (2.60, -3.60), (2.85, -3.60)]),
    ("CIN", "GND", 0.20, [62, (3.40, -5.60), (3.515, -5.75), (3.515, -6.11)]),
    ("CIN", "GND", 0.46, [(3.515, -6.11), (3.515, -7.05)]),
    ("CIN", "GND", 0.50, [(3.60, -6.30), (4.10, -6.40)]),
    ("COUT", "GND", 0.50, [(3.60, -7.05), (4.10, -7.00)]),
    ("COUT", "GND", 0.60, [(4.10, -6.40), (4.10, -7.00)]),
    ("CFILT", "VREG_AVDD", 0.16, [61, (3.80, -5.15), (4.64, -5.99), (4.64, -6.50), (5.20, -7.065)]),
    ("RFILT", "VREG_AVDD", 0.30, [(5.20, -7.065), (5.20, -7.94)]),
    ("CFILT", "GND", 0.40, [(5.20, -6.035), (5.20, -5.70), (4.85, -5.35)]),
    ("RFILT", "+3V3", 0.40, [(5.20, -8.96), (5.20, -9.75)]),
    # Supply pins to their capacitors
    ("C5", "+3V3", 0.20, [5, (-5.50, -2.20), (-5.60, -2.30), (-6.27, -2.30)]),
    ("C10", "+1V1", 0.20, [10, (-6.27, -0.20)]),
    ("C15", "+3V3", 0.20, [15, (-5.50, 1.80), (-5.60, 1.90), (-6.27, 1.90)]),
    ("C24", "+3V3", 0.20, [24, (-2.60, 5.50), (-3.00, 5.90), (-3.00, 6.27)]),
    ("C29", "+3V3", 0.20, [29, (-0.60, 5.55), (-0.95, 5.90), (-0.95, 6.27)]),
    ("C32", "+1V1", 0.20, [32, (0.60, 5.50), (0.95, 5.85), (0.95, 6.235)]),
    ("C41", "+3V3", 0.20, [41, (5.45, 3.80), (5.95, 4.30), (6.27, 4.30)]),
    ("C50", "+3V3", 0.20, [50, (5.50, 0.20), (5.92, 0.62), (6.52, 0.62)]),
    ("C51", "+1V1", 0.20, [51, (5.50, -0.20), (5.92, -0.62), (6.52, -0.62)]),
    ("C60", "+3V3", 0.20, [60, (5.90, -3.80), (6.27, -3.80)]),
    ("C60", "+3V3", 0.20, [59, (5.50, -3.40), (5.90, -3.80)]),
    ("C69", "+3V3", 0.20, [68, (1.00, -5.35), (0.60, -5.75), (-1.10, -7.45), (-1.10, -8.42)]),
    ("C69", "+3V3", 0.20, [69, (0.60, -5.75)]),
    ("C76", "+3V3", 0.20, [76, (-2.20, -5.46), (-3.64, -6.90), (-4.12, -6.90)]),
    # Crystal, all on the top layer
    ("Y", "XIN", 0.20, [30, (-0.20, 7.55), (-0.40, 7.75), (-0.40, 8.35), (-1.40, 9.35), (-1.40, 12.10), (-1.80, 12.50), (-2.50, 12.50)]),
    ("CXI", "XIN", 0.20, [(-1.40, 9.35), (-1.72, 9.35)]),
    ("RX", "XOUT_R", 0.20, [31, (0.20, 7.70), (0.30, 7.80), (0.30, 8.09)]),
    ("RX", "XOUT", 0.20, [(0.30, 9.11), (0.30, 9.35), (0.30, 9.90), (-0.30, 10.50), (-0.30, 10.80)]),
    ("CXO", "XOUT", 0.20, [(0.30, 9.35), (1.24, 9.35)]),
    # USB leaves to the left of the regulator, on the top layer
    ("RDM", "USB_DM", 0.16, [(0.90, -7.20), (0.90, -8.39)]),
    ("RDP", "USB_DP", 0.16, [(-0.10, -7.20), (-0.10, -8.39)]),
    (None, "USB_DM", 0.16, [66, (1.80, -5.50), (0.90, -6.40), (0.90, -7.20)]),
    (None, "USB_DP", 0.16, [67, (1.40, -5.42), (-0.10, -6.92), (-0.10, -7.20)]),
]

# role, net, x, y, size; drill is 0.25 throughout
VIAS = [
    ("COUT", "GND", 4.10, -6.40, 0.60),
    ("COUT", "GND", 4.10, -7.00, 0.60),
    ("CFILT", "GND", 4.85, -5.35, 0.60),
    ("COUT", "+1V1", 1.50, -6.70, 0.60),
    ("COUT", "+1V1", 1.50, -7.30, 0.60),
    ("CIN", "+3V3", 2.30, -3.60, 0.50),
    ("CIN", "+3V3", 2.90, -3.60, 0.50),
    ("RFILT", "+3V3", 5.20, -9.75, 0.50),
]

# role: where the capacitor's GND pad drops to the ground plane
GND_DROPS = {
    "C5": (-7.95, -2.30), "C10": (-7.95, -0.20), "C15": (-7.95, 1.90),
    "C24": (-3.75, 7.23), "C29": (-0.95, 7.95), "C32": (1.20, 8.00),
    "C41": (7.95, 4.30), "C50": (8.20, 0.62), "C51": (8.20, -0.62), "C60": (7.95, -3.80),
    "C69": (-1.10, -10.10), "C76": (-5.80, -6.90),
    "CXI": (-3.40, 9.35), "CXO": (2.95, 9.35),
}
CRYSTAL_DROPS = {"4": (-3.65, 10.80), "2": (-0.30, 13.50)}

# Supply pins also go inward: 3.3 V to the In2 plane, 1.1 V to a ring on the bottom layer
INWARD_3V3 = [
    ((5,), -3.55, -2.20), ((15,), -3.55, 1.80), ((24,), -2.60, 3.55), ((29,), -0.60, 3.55),
    ((41,), 3.55, 3.60), ((50,), 3.55, 0.55), ((76,), -3.40, -3.55),
    ((59, 60), 3.55, -3.55), ((68, 69), 0.70, -3.55),
]
INWARD_1V1 = [(10, -2.55, -0.20), (32, 0.60, 2.55), (51, 2.55, -0.45)]
RING = [
    (-2.55, -2.55), (1.50, -2.55), (2.55, -2.55), (2.55, -0.45), (2.55, 2.55),
    (0.60, 2.55), (-2.55, 2.55), (-2.55, -0.20), (-2.55, -2.55),
]
RING_FEED = [(1.50, -7.30), (1.50, -6.70), (1.50, -2.55)]

# Filled copper of the regulator block (finalize step), and the hole in the layer 2 ground plane
# under the coil and VREG_LX (figure 27)
POURS = [
    ("+3V3", [(2.50, -4.20), (2.50, -5.55), (2.25, -5.80), (2.25, -6.35), (2.70, -6.35), (2.70, -4.20)]),
    ("GND", [(3.30, -4.65), (3.30, -6.35), (3.45, -6.35), (3.45, -6.80), (3.30, -6.80), (3.30, -7.30),
             (4.10, -7.30), (4.40, -7.00), (4.40, -6.25), (3.50, -5.35), (3.50, -4.65)]),
    ("VREG_LX", [(2.90, -4.65), (2.90, -5.45), (2.85, -5.50), (2.85, -7.65), (3.35, -8.15), (3.35, -9.55),
                 (4.05, -9.55), (4.05, -7.85), (3.75, -7.55), (3.30, -7.55), (3.15, -7.40), (3.15, -5.50),
                 (3.10, -5.45), (3.10, -4.65)]),
    ("+1V1", [(2.65, -6.80), (2.65, -9.55), (1.95, -9.55), (1.95, -7.70), (2.25, -7.40), (2.25, -7.25),
              (2.05, -7.25), (1.70, -7.60), (1.50, -7.60), (1.20, -7.30), (1.20, -6.70), (1.50, -6.40),
              (2.00, -6.40), (2.00, -6.60), (2.55, -6.60), (2.55, -6.80)]),
]
LAYER2_CUTOUT = [
    (1.79, -9.70), (4.23, -9.70), (4.23, -7.77), (3.34, -6.90), (3.34, -4.89), (2.17, -4.89),
    (2.17, -6.26), (1.49, -6.26), (1.10, -6.68), (1.10, -7.32), (1.49, -7.72), (1.79, -7.72),
]


class Frame:
    """Chip frame to board and back."""

    def __init__(self, x, y, rot):
        self.x, self.y, self.rot = x, y, rot
        self.c, self.s = math.cos(math.radians(rot)), math.sin(math.radians(rot))

    @classmethod
    def of(cls, fp):
        p = fp.GetPosition()
        return cls(pcbnew.ToMM(p.x), pcbnew.ToMM(p.y), fp.GetOrientationDegrees())

    def out(self, x, y):
        return (round(self.x + x * self.c + y * self.s, 4), round(self.y - x * self.s + y * self.c, 4))

    def back(self, bx, by):
        dx, dy = bx - self.x, by - self.y
        return (dx * self.c - dy * self.s, dx * self.s + dy * self.c)


class RP2350Core:
    def __init__(self, builder, chip: str, refs: dict, moves: dict = None, drops: dict = None, copper: list = None):
        """
        refs   role -> reference designator. Roles left out are not placed.
        moves  role -> (x, y, angle) where a board has no room at the standard spot.
        drops  role -> (x, y) for that capacitor's ground via.
        copper extra or replacement top copper: rows like TOP_COPPER. A role listed here
               loses its standard supply track.
        """
        self.b = builder
        self.chip = chip
        self.refs = refs
        self.f = Frame.of(builder.footprints[chip])
        self.moves = moves or {}
        self.drops = {**GND_DROPS, **(drops or {})}
        own = {row[0] for row in (copper or [])}
        self.copper = [r for r in TOP_COPPER if r[0] not in own or r[0] is None] + list(copper or [])

    def _pin(self, n):
        return self.f.back(*self.b.pad_xy(self.chip, str(n)))

    def _pts(self, pts):
        return [self.f.out(*(self._pin(p) if isinstance(p, int) else p)) for p in pts]

    def place(self, ref_text: dict = None):
        """ref_text: role -> (x, y) of a visible reference; all others are hidden (F.Fab still has them)."""
        for role, ref in self.refs.items():
            kind, x, y, ang, nets = PLACEMENT[role]
            x, y, ang = self.moves.get(role, (x, y, ang))
            bx, by = self.f.out(x, y)
            rot = (self.f.rot + ang + 180.0) % 360.0 - 180.0
            k = KINDS[kind]
            off = None
            if ref_text and role in ref_text:
                tx, ty = self.f.out(*ref_text[role])
                off = (tx - bx, ty - by)
            self.b.place_fp(ref, k["value"], k["lib"], k["fp_name"], bx, by, rot, mfg=k["mfg"], mpn=k["mpn"],
                            desc=k["desc"], hide_ref=off is None, ref_offset=off)
            self.b.bind(ref, nets)

    def route(self):
        b, F = self.b, pcbnew.F_Cu
        for role, net, w, pts in self.copper:
            if role is None or role in self.refs:
                b.add_chain(self._pts(pts), F, net, width=w, locked=True)
        for role, net, x, y, size in VIAS:
            if role in self.refs:
                b.add_via(*self.f.out(x, y), net, size=size, drill=0.25, locked=True)
        for role, (vx, vy) in self.drops.items():
            if role in self.refs:
                pad = b.pad_xy(self.refs[role], "2")
                via = self.f.out(vx, vy)
                b.add_chain([pad, via], F, "GND", width=0.40, locked=True)
                b.add_via(*via, "GND", size=0.50, drill=0.25, locked=True)
        if "Y" in self.refs:
            for pad, (vx, vy) in CRYSTAL_DROPS.items():
                via = self.f.out(vx, vy)
                b.add_chain([b.pad_xy(self.refs["Y"], pad), via], F, "GND", width=0.35, locked=True)
                b.add_via(*via, "GND", size=0.50, drill=0.25, locked=True)
        for pins, vx, vy in INWARD_3V3:
            for n in pins:
                b.add_chain(self._pts([n, self._neck(n), (vx, vy)]), F, "+3V3", width=0.20, locked=True)
            b.add_via(*self.f.out(vx, vy), "+3V3", size=0.50, drill=0.25, locked=True)
        for n, vx, vy in INWARD_1V1:
            b.add_chain(self._pts([n, self._neck(n), (vx, vy)]), F, "+1V1", width=0.20, locked=True)
            b.add_via(*self.f.out(vx, vy), "+1V1", size=0.50, drill=0.25, locked=True)
        b.add_chain(self._pts(RING), pcbnew.B_Cu, "+1V1", width=0.60, locked=True)
        b.add_chain(self._pts(RING_FEED), pcbnew.B_Cu, "+1V1", width=0.60, locked=True)

    def _neck(self, n):
        x, y = self._pin(n)
        if abs(x) > abs(y):
            return (x - math.copysign(0.70, x), y)
        return (x, y - math.copysign(0.70, y))


def skip_centre_pad(dsn: str, chip: str) -> str:
    """
    Take the chip's centre pad out of GND in the autorouter's copy of the board. Its nine ground vias go in
    at the finalize step, so the router must not run a track across the chip to ground it.
    """
    out, n = re.subn(rf"(\(net GND\s+\(pins[^)]*?)\s{chip}-81(?=[\s)])", r"\1", dsn, count=1)
    if n != 1:
        raise RuntimeError(f"{chip}-81 not found in the GND net of the .dsn")
    return out


def trim_loose_ends(board, nets):
    """
    Finalize step: remove or shorten locked fan-out copper that the autorouter did not use, so no stub is left
    hanging on these nets. A track must be joined at two different places to stay; anything past them is cut off.
    The search runs on plain numbers and the board is edited once at the end, with Delete(): after Remove(),
    KiCad's Python bindings can no longer read the track list.
    """
    def along(q, a, b):
        dx, dy = b[0] - a[0], b[1] - a[1]
        l2 = dx * dx + dy * dy
        t = 0.0 if l2 == 0 else max(0.0, min(1.0, ((q[0] - a[0]) * dx + (q[1] - a[1]) * dy) / l2))
        return t, math.hypot(q[0] - (a[0] + t * dx), q[1] - (a[1] + t * dy))

    items = [t for t in board.GetTracks() if t.GetNetname() in nets]
    pads = [p for fp in board.GetFootprints() for p in fp.Pads() if p.GetNetname() in nets]
    xy = lambda v: (v.x, v.y)
    vias = [(t.GetNetname(), xy(t.GetPosition()), t.GetWidth(pcbnew.F_Cu) * 0.5) for t in items if t.Type() == pcbnew.PCB_VIA_T]
    wires = [[t, t.GetNetname(), t.GetLayer(), xy(t.GetStart()), xy(t.GetEnd()), t.GetWidth()]
             for t in items if t.Type() != pcbnew.PCB_VIA_T]
    dropped, changed = [], set()

    def trim_one():
        for w in wires:
            item, net, layer, a, b, width = w
            ends = ((0.0, a), (1.0, b))
            hits = [t for p in pads if p.GetNetname() == net and p.IsOnLayer(layer)
                    for t, q in ends if p.HitTest(pcbnew.VECTOR2I(*q))]
            for vnet, at, radius in vias:
                t, d = along(at, a, b)
                if vnet == net and d <= radius:
                    hits.append(t)
            for o in wires:
                if o is w or o[1] != net or o[2] != layer:
                    continue
                reach = max(o[5], width) * 0.5
                hits += [t for t, d in (along(q, a, b) for q in (o[3], o[4])) if d <= reach]
                hits += [t for t, q in ends if along(q, o[3], o[4])[1] <= reach]
            eps = pcbnew.FromMM(0.02) / max(math.hypot(b[0] - a[0], b[1] - a[1]), 1)
            if not hits or max(hits) - min(hits) < eps:
                wires.remove(w)
                dropped.append(item)
                return True
            lo, hi = min(hits), max(hits)
            if lo > eps or hi < 1.0 - eps:
                at = lambda t: (int(round(a[0] + t * (b[0] - a[0]))), int(round(a[1] + t * (b[1] - a[1]))))
                w[3], w[4] = at(lo), at(hi)
                changed.add(id(w))
                return True
        return False

    while trim_one():
        pass
    for w in wires:
        if id(w) in changed:
            w[0].SetStart(pcbnew.VECTOR2I(*w[3]))
            w[0].SetEnd(pcbnew.VECTOR2I(*w[4]))
    for item in dropped:
        board.Delete(item)
    return len(dropped), len(changed)


def _outline(zone, frame, pts):
    o = zone.Outline()
    o.NewOutline()
    for x, y in pts:
        bx, by = frame.out(x, y)
        o.Append(pcbnew.FromMM(bx), pcbnew.FromMM(by))


def pour(board, chip: str):
    """Finalize step: add the regulator's filled copper and the layer 2 cut-out. Call before the zone fill."""
    frame = Frame.of(board.FindFootprintByReference(chip))
    for net, pts in POURS:
        z = pcbnew.ZONE(board)
        z.SetLayer(pcbnew.F_Cu)
        z.SetNet(board.FindNet(net))
        z.SetZoneName(f"RP2350 {net}")
        z.SetLocalClearance(pcbnew.FromMM(0.15))
        z.SetMinThickness(pcbnew.FromMM(0.15))
        z.SetPadConnection(pcbnew.ZONE_CONNECTION_FULL)
        z.SetAssignedPriority(10)
        _outline(z, frame, pts)
        board.Add(z)
    cut = pcbnew.ZONE(board)
    cut.SetIsRuleArea(True)
    cut.SetLayer(pcbnew.In1_Cu)
    cut.SetZoneName("RP2350 VREG_LX cut-out")
    cut.SetDoNotAllowZoneFills(True)
    cut.SetDoNotAllowTracks(False)
    cut.SetDoNotAllowVias(False)
    cut.SetDoNotAllowPads(False)
    cut.SetDoNotAllowFootprints(False)
    _outline(cut, frame, LAYER2_CUTOUT)
    board.Add(cut)
