#!/usr/bin/env python3
"""
Comprehensive Automated Hardware IC, Connector, BOM-MPN, Footprint, Copper/Plane/DFM,
PCBWay-Files-to-PCB, and Firmware-GPIO-to-PCB Audit for all 3 JES PCBs:
  1. Model JES-01 Console Motherboard Rev 0.9 (hardware/jes_phase0.kicad_pcb)
  2. JES-DN72 NES 72-Pin Cart Dock Rev 0.6    (hardware/cart_dock_nes/jes_nes_cart_dock.kicad_pcb)
  3. JES-DS50 SMS 50-Pin Cart Dock Rev 0.6    (hardware/cart_dock_sms/jes_sms_cart_dock.kicad_pcb)

Run with KiCad's Python:
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      hardware/verify_all_ics.py
"""

import csv
import math
import os
import re
import sys
import tempfile
import zipfile
import zlib
import pcbnew
import wx

import export_cart_docks_fab_and_renders as fab_export

wx.DisableAsserts()
_WX_APP = wx.App(False)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HW = os.path.join(ROOT, "hardware")
FW = os.path.join(ROOT, "firmware")

FAILURES = []
PASS_COUNT = 0

RP2350B_GPIO_TO_PIN = {
    0: "77", 1: "78", 2: "79", 3: "80",
    4: "1",  5: "2",  6: "3",  7: "4",
    8: "6",  9: "7",  10: "8", 11: "9",
    12: "11", 13: "12", 14: "13", 15: "14",
    16: "16", 17: "17", 18: "18", 19: "19",
    20: "20", 21: "21", 22: "22", 23: "23",
    24: "25", 25: "26", 26: "27", 27: "28",
    28: "36", 29: "37", 30: "38", 31: "39",
    32: "40", 33: "42", 34: "43", 35: "44",
    36: "45", 37: "46", 38: "47", 39: "48",
    40: "49", 41: "52", 42: "53", 43: "54",
    44: "55", 45: "56", 46: "57", 47: "58",
}

ESP32_GPIO_TO_PIN = {
    0: "25", 1: "35", 2: "24", 3: "34", 4: "26", 5: "29",
    12: "14", 13: "16", 14: "13", 15: "23", 16: "27", 17: "28",
    18: "30", 19: "31", 21: "33", 22: "36", 23: "37",
    25: "10", 26: "11", 27: "12", 32: "8", 33: "9",
    34: "6", 35: "7", 36: "4", 39: "5",
}

VERIFIED_MPN_FOOTPRINT = {
    # Passives & Protection (Murata, Samsung, Panasonic, Yageo, Bourns)
    "CL10B104KB8NNNC":          "C_0603_1608Metric",
    "GRM188R61C475KE11D":       "C_0603_1608Metric",
    "GRM1885C1H150JA01D":       "C_0603_1608Metric",
    "CL10B105KO8NNNC":          "C_0603_1608Metric",
    "CL21A106KAYNNNE":          "C_0805_2012Metric",
    "GRM21BR61C226ME44L":       "C_0805_2012Metric",
    "CL10C101JB8NNNC":          "C_0603_1608Metric",
    "T520B157M006ATE035":       "CP_EIA-3528-21_Kemet-B",
    "MF-MSMF250/16X-2":         "Fuse_1812_4532Metric",
    "GRM155R60J475ME47D":       "C_0402_1005Metric_RP2350_Wide",
    "GRM155R71E104KE14D":       "C_0402_1005Metric",
    "GRM1555C1H150JA01D":       "C_0402_1005Metric",
    "GRM188R61C106MA73D":       "C_0603_1608Metric",
    "RC0402FR-07270RL":         "R_0402_1005Metric",
    "RC0402FR-0727RL":          "R_0402_1005Metric",
    "RC0402FR-0733RL":          "R_0402_1005Metric",
    "RC0402FR-071KL":           "R_0402_1005Metric",
    "RC0603FR-0727RL":          "R_0603_1608Metric",
    "RC0603FR-0733RL":          "R_0603_1608Metric",
    "RC0603FR-07100RL":         "R_0603_1608Metric",
    "RC0603FR-07470RL":         "R_0603_1608Metric",
    "RC0603FR-071KL":           "R_0603_1608Metric",
    "RC0603FR-071K8L":          "R_0603_1608Metric",
    "RC0603FR-073K3L":          "R_0603_1608Metric",
    "RC0603FR-074K7L":          "R_0603_1608Metric",
    "RC0603FR-075K1L":          "R_0603_1608Metric",
    "RC0603FR-0710KL":          "R_0603_1608Metric",
    "RC0603FR-0715KL":          "R_0603_1608Metric",
    "RC0603FR-0736KL":          "R_0603_1608Metric",
    "RC0603FR-0747KL":          "R_0603_1608Metric",
    "RC0603FR-07100KL":         "R_0603_1608Metric",
    "RC0603FR-07196KL":         "R_0603_1608Metric",
    "RC0603FR-0762KL":          "R_0603_1608Metric",
    "YC164-JR-07470RL":         "R_Array_Convex_4x0603",
    "YC164-JR-0768RL":          "R_Array_Convex_4x0603",
    "YC164-JR-074K7L":          "R_Array_Convex_4x0603",
    "GRM31CR61A476KE15L":       "C_1206_3216Metric",
    "WSL1206R2000FEA":          "R_1206_3216Metric",
    # Qualified Power Inductors (exact vendor land-pattern match!)
    "AOTA-B201610S3R3-101-T":   "L_2016_AOTA-B201610S3R3",
    "SRN5040-4R7M":             "L_Chilisin_BWVS00505040",
    # Crystal (RP2350-certified 12 MHz 10 pF crystal matching 15 pF load caps)
    "ABM8-272-T3":              "Crystal_SMD_3225-4Pin_3.2x2.5mm",
    # LEDs & MOSFET Drivers
    "LTST-C191KGKT":            "LED_0603_1608Metric",
    "LTST-C191TBKT":            "LED_0603_1608Metric",
    "LTST-C191KFKT":            "LED_0603_1608Metric",
    "LTST-C191KRKT":            "LED_0603_1608Metric",
    "BSS138":                   "SOT-23",
    # Switches & Connectors
    "KSC621J LFS":              "SW_Push_1P1T_NO_CK_KSC6xxJ",
    "KSC221J LFS":              "SW_Push_1P1T_NO_CK_KSC6xxJ",
    "USB4105-GF-A":             "USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal",
    "208658-1001":              "HDMI_A_Molex_208658-1001_Horizontal",
    "DM3AT-SF-PEJM5":           "microSD_HC_Hirose_DM3AT-SF-PEJM5",
    "M20-9990846":              "PinHeader_1x08_P2.54mm_Vertical",
    "M20-9990446":              "PinHeader_1x04_P2.54mm_Vertical",
    "M20-9990346":              "PinHeader_1x03_P2.54mm_Vertical",
    "GNI06700":                 "NES_72Pin_Slot_P2.50mm_Vertical",
    "EBC25DCWN":                "SMS_50Pin_Slot_P2.54mm_Vertical",
    # Silicon ICs & Modules
    "SC1510-A4":                "QFN-80-1EP_10x10mm_P0.4mm_EP3.4x3.4mm",
    "ESP32-WROOM-32E-N8":       "ESP32-WROOM-32E",
    "W25Q128JVSIQ":             "SOIC-8_5.3x5.3mm_P1.27mm",
    "APS6404L-3SQR-SN":         "SOIC-8_3.9x4.9mm_P1.27mm",
    "AP63200WU-7":              "TSOT-23-6",
    "AP2171WG-7":               "SOT-23-5",
    "AP2331SA-7":               "SOT-23",
    "AP2112K-3.3TRG1":          "SOT-23-5",
    "USBLC6-2SC6":              "SOT-23-6",
    "TPD4E05U06DQAR":           "USON-10_2.5x1.0mm_P0.5mm",
    "SN74LVC1G08DBVR":          "SOT-23-5",
    "SN74LVC1G32DBVR":          "SOT-23-5",
    "SN74LVC1G125DBVR":         "SOT-23-5",
    "SN74AHCT1G125DBVR":        "SOT-23-5",
    "SN74CB3T3245PWR":          "TSSOP-20_4.4x6.5mm_P0.65mm",
    "MCP23S17-E/SS":            "SSOP-28_5.3x10.2mm_P0.65mm",
    "SN74LXC8T245PWR":          "TSSOP-24_4.4x7.8mm_P0.65mm",
    "SN74LV8T574PWR":           "TSSOP-20_4.4x6.5mm_P0.65mm",
    "W65C02S6TPG-14":           "DIP-40_W15.24mm_Socket",
    "Z84C0010PEG":              "DIP-40_W15.24mm_Socket",
}


# What PCBWay needs in the ZIP. Listed here as well, so that a layer the export script forgets does not go unnoticed
ORDER_LAYERS = (
    "F_Cu.gtl", "In1_Cu.g1", "In2_Cu.g2", "B_Cu.gbl", "F_Mask.gts", "B_Mask.gbs", "F_Paste.gtp", "B_Paste.gbp",
    "F_Silkscreen.gto", "B_Silkscreen.gbo", "F_Fab.gbr", "Edge_Cuts.gm1", "PTH.drl", "NPTH.drl",
)


def check(cond: bool, msg: str):
    global PASS_COUNT
    if not cond:
        FAILURES.append(msg)
        print(f"  [FAIL] {msg}")
    else:
        PASS_COUNT += 1
        print(f"  [PASS] {msg}")


def pad_net_map(board, ref: str) -> dict:
    fp = board.FindFootprintByReference(ref)
    if fp is None:
        raise AssertionError(f"Missing footprint {ref}")
    out = {}
    for p in fp.Pads():
        num = p.GetNumber()
        if num == "":
            continue
        net = p.GetNetname() or "NC"
        out[num] = net
    return out


def pad_pos_mm(board, ref: str, pnum: str):
    fp = board.FindFootprintByReference(ref)
    p = fp.FindPadByNumber(pnum)
    pos = p.GetPosition()
    return pcbnew.ToMM(pos.x), pcbnew.ToMM(pos.y)


def parse_c_defines(path: str) -> dict:
    txt = open(path).read()
    defs = {}
    for m in re.finditer(r"^\s*#define\s+([A-Z0-9_]+)\s+(?:(\d+)u?\b|\(1u\s*<<\s*(\d+)\))", txt, re.M):
        name = m.group(1)
        if m.group(2) is not None:
            defs[name] = int(m.group(2))
        elif m.group(3) is not None:
            defs[name] = int(m.group(3))
    return defs


def mpn_fits_value(mpn: str, value: str) -> bool:
    """
    Does the parts list order what the board shows? A chip's part number starts with the value on the board. A resistor's
    and a capacitor's has it inside: 4.7k is 4K7, 0.2R is R2, 100nF is 104 (10 and four zeros, in pF).
    """
    if m := re.fullmatch(r"([\d.]+)([pnu])F", value):
        pf = f"{float(m[1]) * {'p': 1, 'n': 1e3, 'u': 1e6}[m[2]]:.0f}"
        return re.search(f"[A-Z]{pf[:2]}{len(pf) - 2}[JKM]", mpn) is not None
    if m := re.fullmatch(r"(?:4x)?0?(\d*)\.?(\d*)([Rk])", value):
        return re.search(f"(-07|WSL1206){m[1]}{m[3].upper()}{m[2]}(L|0*FEA)$", mpn) is not None
    return mpn.startswith({"RP2350B": "SC1510"}.get(value, value))  # Raspberry Pi sells the RP2350B as SC1510


def verify_bom_and_footprints(board, bom_csv_path: str, board_name: str):
    rows = list(csv.DictReader(open(bom_csv_path)))
    bom_refs = {}
    bad = []
    for row in rows:
        mpn = row["Mfg Part #"].strip()
        fp_bom = row["Package/Footprint"].strip()
        refs = [r.strip() for r in row["Designator"].split(",") if r.strip()]
        if mpn not in VERIFIED_MPN_FOOTPRINT:
            bad.append(f"{refs}: unverified/invalid MPN '{mpn}' (fp='{fp_bom}')")
        elif VERIFIED_MPN_FOOTPRINT[mpn] != fp_bom:
            bad.append(f"{refs}: MPN '{mpn}' expects '{VERIFIED_MPN_FOOTPRINT[mpn]}', BOM has '{fp_bom}'")
        if row["Quantity"] != str(len(refs)):
            bad.append(f"{', '.join(refs)}: quantity {row['Quantity']}, but {len(refs)} listed")
        for ref in refs:
            bom_refs[ref] = (mpn, fp_bom)
            fp = board.FindFootprintByReference(ref)
            if fp is None:
                bad.append(f"{ref}: present in BOM but missing on PCB")
            else:
                pcb_fp_name = str(fp.GetFPID().GetLibItemName())
                if pcb_fp_name != fp_bom:
                    bad.append(f"{ref}: PCB footprint '{pcb_fp_name}' != BOM '{fp_bom}'")
                if fp.IsDNP() != ("DO NOT POPULATE" in row["Your Instructions / Notes"]):
                    bad.append(f"{ref}: BOM and PCB disagree on whether PCBWay fits it")
                if re.match(r"(RN?|C|U|Q)\d", ref) and not mpn_fits_value(mpn, fp.GetValue()):
                    bad.append(f"{ref}: BOM orders '{mpn}', PCB has {fp.GetValue()}")
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        if ref.startswith(("H", "FID")):
            continue
        if ref not in bom_refs:
            bad.append(f"{ref}: present on PCB but missing from BOM")
    check(not bad, f"{board_name} BOM MPN <-> PCB footprint parity ({len(bom_refs)} parts checked"
                   + (f"; FAIL: {'; '.join(bad)}" if bad else ", all match") + ")")


def verify_common_rp2350b(board, ref: str, l_ref: str, r_avdd: str, c_avdd: str, board_name: str):
    pm = pad_net_map(board, ref)
    expected = {
        "5": "+3V3", "10": "+1V1", "15": "+3V3", "24": "+3V3", "29": "+3V3",
        "30": "XIN", "31": "XOUT_R", "32": "+1V1", "33": "SWCLK", "34": "SWDIO", "35": "RP_RUN",
        "41": "+3V3", "50": "+3V3", "51": "+1V1",
        "59": "+3V3", "60": "+3V3", "61": "VREG_AVDD", "62": "GND", "63": "VREG_LX",
        "64": "+3V3", "65": "+1V1",
        "66": "USB_DM", "67": "USB_DP", "68": "+3V3", "69": "+3V3",
        "70": "QSPI_SD3", "71": "QSPI_SCLK", "72": "QSPI_SD0",
        "73": "QSPI_SD2", "74": "QSPI_SD1", "75": "QSPI_SS_N",
        "76": "+3V3", "81": "GND",
    }
    bad = [f"pin {k}: got {pm.get(k)} expected {v}" for k, v in expected.items() if pm.get(k) != v]
    lm = pad_net_map(board, l_ref)
    if lm != {"1": "+1V1", "2": "VREG_LX"}:
        bad.append(f"{l_ref}: got {lm}, expected 1 (dot)=+1V1, 2=VREG_LX")
    swd = pad_net_map(board, "J_SWD")
    if swd != {"1": "SWCLK", "2": "GND", "3": "SWDIO"}:
        bad.append(f"J_SWD: got {swd}")
    if set(pad_net_map(board, r_avdd).values()) != {"VREG_AVDD", "+3V3"}:
        bad.append(f"{r_avdd} 33R not VREG_AVDD<->+3V3")
    if set(pad_net_map(board, c_avdd).values()) != {"VREG_AVDD", "GND"}:
        bad.append(f"{c_avdd} 4.7uF not VREG_AVDD<->GND")
    check(not bad, f"{board_name} {ref} (RP2350B) + {l_ref} (1=+1V1 dot,2=VREG_LX) + {r_avdd}/{c_avdd} VREG_AVDD RC filter + J_SWD ({'; '.join(bad) if bad else 'OK'})")


# RP2350B supply pins: net, smallest capacitor allowed (uF), longest pin-to-capacitor distance (mm, pad centres).
# Raspberry Pi's own RP2350 minimal board has 1.2 mm at VREG_VIN and 2.1 to 4.1 mm at the other pins.
RP2350B_SUPPLY_LIMITS = {
    "64": ("+3V3", 4.7, 1.6), "65": ("+1V1", 4.7, 2.7), "61": ("VREG_AVDD", 4.7, 3.0),
    "10": ("+1V1", 0.1, 3.0), "32": ("+1V1", 4.7, 3.0), "51": ("+1V1", 0.1, 3.0),
    **{p: ("+3V3", 0.1, 3.0) for p in ("5", "15", "24", "29", "41", "50", "59", "60")},
    **{p: ("+3V3", 0.1, 4.1) for p in ("68", "69", "76")},
}


def _microfarads(value: str) -> float:
    m = re.match(r"([\d.]+)\s*(p|n|u)F", value)
    return float(m.group(1)) * {"p": 1e-6, "n": 1e-3, "u": 1.0}[m.group(2)] if m else 0.0


def _top_layer_pads(board, start_pad) -> set:
    """Every pad joined to start_pad by top-layer copper alone: no vias, no inner planes."""
    net, F = start_pad.GetNetname(), pcbnew.F_Cu
    tracks = [t for t in board.GetTracks() if t.GetNetname() == net and t.Type() == pcbnew.PCB_TRACE_T and t.GetLayer() == F]
    pads = [p for fp in board.GetFootprints() for p in fp.Pads() if p.GetNetname() == net and p.IsOnLayer(F)]
    zones = [z for z in board.Zones() if z.GetNetname() == net and z.IsOnLayer(F) and not z.GetIsRuleArea()]

    def touch(a, b):
        ta, tb = a.Type() == pcbnew.PCB_TRACE_T, b.Type() == pcbnew.PCB_TRACE_T
        if ta and tb:
            return any(b.HitTest(e) for e in (a.GetStart(), a.GetEnd())) or any(a.HitTest(e) for e in (b.GetStart(), b.GetEnd()))
        if ta or tb:
            trk, other = (a, b) if ta else (b, a)
            hit = (lambda e: other.HitTest(e)) if other.Type() == pcbnew.PCB_PAD_T else (lambda e: other.HitTestFilledArea(F, e))
            return hit(trk.GetStart()) or hit(trk.GetEnd())
        return False

    items, seen, todo = tracks + pads + zones, set(), [start_pad]
    while todo:
        cur = todo.pop()
        for k, it in enumerate(items):
            if k not in seen and touch(cur, it):
                seen.add(k)
                todo.append(it)
    return {(items[k].GetParentFootprint().GetReference(), items[k].GetNumber()) for k in seen if items[k].Type() == pcbnew.PCB_PAD_T}


def verify_rp2350b_supply(board, ref: str, l_ref: str, board_name: str, limits: dict = None):
    """
    Measure the RP2350B supply parts on the finished board (datasheet 6.3.8, figures 25 to 28): each supply pin has a
    big enough capacitor close by, joined on the top layer with no via; every such capacitor has its own ground via;
    the coil's dot is at +1V1; layer 2 is cut away under VREG_LX and solid under the regulator's ground vias.
    """
    lim = {**RP2350B_SUPPLY_LIMITS, **(limits or {})}
    mm = pcbnew.ToMM
    chip = board.FindFootprintByReference(ref)
    caps = {}
    for fp in board.GetFootprints():
        nets = {p.GetNumber(): p for p in fp.Pads()}
        if fp.GetReference().startswith("C") and len(nets) == 2 and "GND" in {p.GetNetname() for p in nets.values()}:
            hot = next((p for p in nets.values() if p.GetNetname() != "GND"), None)
            gnd = next(p for p in nets.values() if p.GetNetname() == "GND")
            if hot is not None:
                caps[fp.GetReference()] = (hot, gnd, _microfarads(fp.GetValue()))

    def dist(a, b):
        return math.hypot(mm(a.x - b.x), mm(a.y - b.y))

    bad, seen, used = [], [], set()
    for pin, (net, min_uf, max_mm) in lim.items():
        pad = chip.FindPadByNumber(pin)
        joined = {r for r, _ in _top_layer_pads(board, pad)}
        near = sorted((dist(pad.GetPosition(), c[0].GetPosition()), r) for r, c in caps.items()
                      if r in joined and c[0].GetNetname() == net and c[2] >= min_uf * 0.99)
        if not near or near[0][0] > max_mm:
            bad.append(f"pin {pin} ({net}): " + (f"{near[0][1]} at {near[0][0]:.1f} mm, limit {max_mm}" if near else f"no {min_uf} uF joined on the top layer"))
        else:
            seen.append(f"{pin}:{near[0][0]:.1f}")
            used.add(near[0][1])
    gnd_vias = [t.GetPosition() for t in board.GetTracks() if t.Type() == pcbnew.PCB_VIA_T and t.GetNetname() == "GND"]
    for r in sorted(used):
        gp = caps[r][1]
        d = min(dist(gp.GetPosition(), v) for v in gnd_vias)
        if d > 1.3:
            bad.append(f"{r}: nearest ground via {d:.1f} mm away")
    check(not bad, f"{board_name} {ref} supply pins to their capacitors, measured on the board (pin:mm {' '.join(seen)}{'; FAIL: ' + '; '.join(bad) if bad else ''})")

    # Coil direction: the printed dot must be beside the +1V1 pad
    bad = []
    coil = board.FindFootprintByReference(l_ref)
    dots = [g for g in coil.GraphicalItems() if g.GetLayer() == pcbnew.F_SilkS and g.Type() == pcbnew.PCB_SHAPE_T and g.GetShape() == pcbnew.SHAPE_T_CIRCLE]
    v_pad = next((p for p in coil.Pads() if p.GetNetname() == "+1V1"), None)
    x_pad = next((p for p in coil.Pads() if p.GetNetname() == "VREG_LX"), None)
    if not dots or not v_pad or not x_pad or dist(dots[0].GetCenter(), v_pad.GetPosition()) > dist(dots[0].GetCenter(), x_pad.GetPosition()):
        bad.append(f"{l_ref}: the printed dot is not at the +1V1 end")
    # Layer 2 under the switching node, and under the regulator's ground return
    plane = next(z for z in board.Zones() if z.GetLayer() == pcbnew.In1_Cu and z.GetNetname() == "GND" and not z.GetIsRuleArea())
    fill = plane.GetFilledPolysList(pcbnew.In1_Cu)
    for t in board.GetTracks():
        if t.GetNetname() == "VREG_LX" and t.Type() == pcbnew.PCB_TRACE_T:
            for e in (t.GetStart(), t.GetEnd(), pcbnew.VECTOR2I((t.GetStart().x + t.GetEnd().x) // 2, (t.GetStart().y + t.GetEnd().y) // 2)):
                pin63 = chip.FindPadByNumber("63").GetPosition()
                if dist(e, pin63) > 0.5 and fill.Contains(e):
                    bad.append(f"layer 2 copper under VREG_LX at ({mm(e.x):.2f}, {mm(e.y):.2f})")
    if fill.Contains(x_pad.GetPosition()) or fill.Contains(v_pad.GetPosition()):
        bad.append(f"layer 2 copper under {l_ref}")
    pgnd = [v for v in gnd_vias if dist(v, chip.FindPadByNumber("62").GetPosition()) < 2.4]
    if len(pgnd) < 2 or not all(fill.Contains(v) for v in pgnd):
        bad.append("fewer than two ground vias on solid layer 2 beside VREG_PGND")
    check(not bad, f"{board_name} {l_ref} dot at +1V1, layer 2 cut away under VREG_LX, regulator ground vias on solid copper ({'; '.join(bad) if bad else 'OK'})")


def verify_qspi_soic8(board, ref: str, cs_net: str, label: str, board_name: str):
    pm = pad_net_map(board, ref)
    expected = {
        "1": cs_net, "2": "QSPI_SD1", "3": "QSPI_SD2", "4": "GND",
        "5": "QSPI_SD0", "6": "QSPI_SCLK", "7": "QSPI_SD3", "8": "+3V3",
    }
    bad = [f"pin {k}: {pm.get(k)} != {v}" for k, v in expected.items() if pm.get(k) != v]
    check(not bad, f"{board_name} {ref} ({label}) all 8 QSPI pins ({'; '.join(bad) if bad else 'OK'})")


def verify_crystal_circuit(board, y_ref: str, r_damp: str, c_in: str, c_out: str, board_name: str):
    ym = pad_net_map(board, y_ref)
    rm = pad_net_map(board, r_damp)
    ci = pad_net_map(board, c_in)
    co = pad_net_map(board, c_out)
    ok = (
        ym == {"1": "XIN", "2": "GND", "3": "XOUT", "4": "GND"}
        and set(rm.values()) == {"XOUT_R", "XOUT"}
        and set(ci.values()) == {"XIN", "GND"}
        and set(co.values()) == {"XOUT", "GND"}
    )
    check(ok, f"{board_name} {y_ref} (ABM8-272-T3 12MHz 10pF) + {r_damp} 1k damping + {c_in}/{c_out} 15pF caps OK")


def verify_usbc_port(board, j_ref: str, vbus: str, cc1: str, cc2: str, dp: str, dm: str,
                     r_cc1: str, r_cc2: str, cc_target: str, r_dm: str, r_dp: str,
                     mcu_dm: str, mcu_dp: str, expected_edge_y: float, board_name: str):
    jm = pad_net_map(board, j_ref)
    exp_j = {
        "A1": "GND", "A4": vbus, "A5": cc1, "A6": dp, "A7": dm, "A8": "NC", "A9": vbus, "A12": "GND",
        "B1": "GND", "B4": vbus, "B5": cc2, "B6": dp, "B7": dm, "B8": "NC", "B9": vbus, "B12": "GND",
        "SH": "GND",
    }
    bad = [f"{j_ref}.{k}: {jm.get(k)} != {v}" for k, v in exp_j.items() if jm.get(k) != v]
    if set(pad_net_map(board, r_cc1).values()) != {cc1, cc_target}:
        bad.append(f"{r_cc1} not {cc1}<->{cc_target}")
    if set(pad_net_map(board, r_cc2).values()) != {cc2, cc_target}:
        bad.append(f"{r_cc2} not {cc2}<->{cc_target}")
    if set(pad_net_map(board, r_dm).values()) != {dm, mcu_dm}:
        bad.append(f"{r_dm} not {dm}<->{mcu_dm}")
    if set(pad_net_map(board, r_dp).values()) != {dp, mcu_dp}:
        bad.append(f"{r_dp} not {dp}<->{mcu_dp}")
    fp_j = board.FindFootprintByReference(j_ref)
    jy = pcbnew.ToMM(fp_j.GetPosition().y)
    if abs(jy - expected_edge_y) > 0.02:
        bad.append(f"{j_ref} Y={jy:.3f} != {expected_edge_y:.3f} (3.10mm PCB edge datum)")
    check(not bad, f"{board_name} {j_ref} USB-C 16-pin (@Y={jy:.2f}mm) + CC ({r_cc1}/{r_cc2}->{cc_target}) + 27R D-/D+ ({'; '.join(bad) if bad else 'OK'})")


def verify_switches(board, sw_spec: dict, board_name: str):
    bad = []
    for ref, sig_net in sw_spec.items():
        fp = board.FindFootprintByReference(ref)
        p1_nets = {p.GetNetname() for p in fp.Pads() if p.GetNumber() == "1"}
        p2_nets = {p.GetNetname() for p in fp.Pads() if p.GetNumber() == "2"}
        if p1_nets != {sig_net} or p2_nets != {"GND"}:
            bad.append(f"{ref}: pin1={p1_nets}, pin2={p2_nets} expected {sig_net}/GND")
    check(not bad, f"{board_name} tactile switches {list(sw_spec.keys())} NO contact wiring ({'; '.join(bad) if bad else 'OK'})")


def verify_under_cartridge_rim(board, slot_ref: str, rim_w: float, rim_d: float, board_name: str):
    """
    The cartridge's rim (rim_w x rim_d mm around the slot) ends about 0.8 mm above the board. Only 0603 resistors and
    the 0.7 mm resistor packs may stand under it, with 0.5 mm to spare around it for everything taller.
    """
    centre = [sum(v) / 4 for v in zip(*(pad_pos_mm(board, slot_ref, n) for n in ("1", "36", "37", "72")))]
    bad = []
    for fp in board.GetFootprints():
        ref, name = fp.GetReference(), str(fp.GetFPID().GetLibItemName())
        if ref == slot_ref or name.startswith(("R_0603", "R_Array", "Fiducial", "MountingHole")):
            continue
        boxes = [p.GetBoundingBox() for p in fp.Pads()]
        boxes += [g.GetBoundingBox() for g in fp.GraphicalItems()
                  if g.GetLayer() == pcbnew.F_Fab and g.GetClass() == "PCB_SHAPE"]
        x0 = pcbnew.ToMM(min(b.GetLeft() for b in boxes)) - centre[0]
        x1 = pcbnew.ToMM(max(b.GetRight() for b in boxes)) - centre[0]
        y0 = pcbnew.ToMM(min(b.GetTop() for b in boxes)) - centre[1]
        y1 = pcbnew.ToMM(max(b.GetBottom() for b in boxes)) - centre[1]
        if x1 > -rim_w / 2 - 0.5 and x0 < rim_w / 2 + 0.5 and y1 > -rim_d / 2 - 0.5 and y0 < rim_d / 2 + 0.5:
            bad.append(ref)
    check(not bad, f"{board_name} nothing taller than a resistor pack under the cartridge's rim ({', '.join(sorted(bad)) if bad else 'OK'})")


def verify_ap2171(board, ref: str, vout_net: str, flg_net: str, en_net: str, vin_net: str, board_name: str):
    pm = pad_net_map(board, ref)
    expected = {"1": vout_net, "2": "GND", "3": flg_net, "4": en_net, "5": vin_net}
    bad = [f"pin {k}: got {pm.get(k)} != {v}" for k, v in expected.items() if pm.get(k) != v]
    check(not bad, f"{board_name} {ref} (AP2171WG-7 SOT-23-5) 1=OUT,2=GND,3=~FLG,4=EN,5=IN ({'; '.join(bad) if bad else 'OK'})")


def verify_usblc6(board, ref: str, dm_net: str, dp_net: str, vbus_net: str, board_name: str):
    """The two channels (pins 1/6 and 3/4) are identical, so either one may carry D+."""
    pm = pad_net_map(board, ref)
    bad = []
    if pm.get("1") != pm.get("6") or pm.get("3") != pm.get("4") or {pm.get("1"), pm.get("3")} != {dm_net, dp_net}:
        bad.append(f"1/6={pm.get('1')}/{pm.get('6')}, 3/4={pm.get('3')}/{pm.get('4')}, expected {dm_net} on one pair and {dp_net} on the other")
    if pm.get("2") != "GND" or pm.get("5") != vbus_net:
        bad.append(f"2={pm.get('2')}, 5={pm.get('5')}, expected GND and {vbus_net}")
    check(not bad, f"{board_name} {ref} (USBLC6-2SC6 SOT-23-6) ESD flow-through ({'; '.join(bad) if bad else 'OK'})")


def verify_leds_and_blue_mosfets(board, direct_leds: list, blue_mosfets: list, board_name: str):
    """
    direct_leds: [ref, ...] with Pin 1 = GND, Pin 2 = resistor-limited anode.
    blue_mosfets: [(d_ref, r_anode, q_ref, r_pd, drv_net, k_net, a_net), ...] driven from +5V_VBUS via BSS138!
    """
    bad = []
    for r in direct_leds:
        pm = pad_net_map(board, r)
        if pm.get("1") != "GND":
            bad.append(f"{r}.1={pm.get('1')} != GND")
        if pm.get("2") in ("GND", "NC", "+3V3", "+5V_VBUS"):
            bad.append(f"{r}.2={pm.get('2')} missing series resistor")
    for d_ref, r_an, q_ref, r_pd, drv_net, k_net, a_net in blue_mosfets:
        dm = pad_net_map(board, d_ref)
        qm = pad_net_map(board, q_ref)
        ram = pad_net_map(board, r_an)
        rpm = pad_net_map(board, r_pd)
        if dm != {"1": k_net, "2": a_net}:
            bad.append(f"{d_ref}={dm} expected 1={k_net},2={a_net}")
        if qm != {"1": drv_net, "2": "GND", "3": k_net}:
            bad.append(f"{q_ref}={qm} expected 1={drv_net},2=GND,3={k_net}")
        if set(ram.values()) != {a_net, "+5V_VBUS"}:
            bad.append(f"{r_an}={ram} not {a_net}<->+5V_VBUS")
        if set(rpm.values()) != {drv_net, "GND"}:
            bad.append(f"{r_pd}={rpm} not {drv_net}<->GND")
    check(not bad, f"{board_name} LEDs {direct_leds} + 5V BSS138 Blue LED drivers {[b[0] for b in blue_mosfets]} ({'; '.join(bad) if bad else 'OK'})")


def pins_on_net(board, net: str) -> set:
    return {f"{fp.GetReference()}.{p.GetNumber()}" for fp in board.GetFootprints() for p in fp.Pads() if p.GetNetname() == net}


def verify_surge_filter(board, r_ref: str, c_ref: str, socket: str, board_name: str):
    """
    47 uF behind 0.2 ohm across the 5 V input. Plugging a live USB cable into small ceramic capacitors alone makes the
    5 V ring up to 9 V; the chips stand 6.5 V. The 0.2 ohm soaks up the ringing, so it must never be a plain link.
    """
    bad = []
    if set(pad_net_map(board, r_ref).values()) != {"+5V_VBUS", "VBUS_DAMP"} or board.FindFootprintByReference(r_ref).GetValue() != "0.2R":
        bad.append(f"{r_ref} is not 0.2R between +5V_VBUS and VBUS_DAMP")
    if set(pad_net_map(board, c_ref).values()) != {"VBUS_DAMP", "GND"} or board.FindFootprintByReference(c_ref).GetValue() != "47uF":
        bad.append(f"{c_ref} is not 47uF between VBUS_DAMP and GND")
    if pins_on_net(board, "VBUS_DAMP") != {f"{r_ref}.{next(k for k, n in pad_net_map(board, r_ref).items() if n == 'VBUS_DAMP')}", f"{c_ref}.{next(k for k, n in pad_net_map(board, c_ref).items() if n == 'VBUS_DAMP')}"}:
        bad.append("something else is on VBUS_DAMP")
    a, b = board.FindFootprintByReference(socket).GetPosition(), board.FindFootprintByReference(c_ref).GetPosition()
    far = pcbnew.ToMM(int(math.hypot(a.x - b.x, a.y - b.y)))
    if far > 30:
        bad.append(f"{c_ref} is {far:.0f} mm from {socket}")
    check(not bad, f"{board_name} {r_ref} (0.2R) + {c_ref} (47uF) soak up the plug-in surge, {far:.0f} mm from {socket} ({'; '.join(bad) if bad else 'OK'})")


def verify_chip_caps(board, pins: dict, limit_mm: float, board_name: str):
    """Each supply pin in {"U6.1": "+3V3", ...} has a capacitor of 100 nF or more on its own net within limit_mm (pad centres)."""
    caps = []
    for fp in board.GetFootprints():
        if fp.GetReference().startswith("C") and "GND" in pad_net_map(board, fp.GetReference()).values() and _microfarads(fp.GetValue()) >= 0.099:
            caps += [(p.GetNetname(), p.GetPosition(), fp.GetReference()) for p in fp.Pads() if p.GetNetname() != "GND"]
    bad, worst = [], 0.0
    for pin, net in pins.items():
        ref, num = pin.split(".")
        pad = board.FindFootprintByReference(ref).FindPadByNumber(num)
        q = pad.GetPosition()
        near = min((pcbnew.ToMM(int(math.hypot(c.x - q.x, c.y - q.y))) for n, c, _ in caps if n == net), default=99.0)
        worst = max(worst, near)
        if pad.GetNetname() != net or near > limit_mm:
            bad.append(f"{pin} on {pad.GetNetname()}, nearest capacitor {near:.1f} mm")
    check(not bad, f"{board_name} 100nF or more at {len(pins)} supply pins, farthest {worst:.1f} mm ({'; '.join(bad) if bad else 'OK'})")


def verify_slot_pullups(board, lines: dict, board_name: str):
    """
    Every line the cartridge drives has one pull-up to +5V_CART. An old ROM promises only 2.4 V for a high, and the 5 V side
    of the SN74LXC8T245 may ask for up to 3.3 V. The pull-ups lose their supply together with the cartridge.
    lines: net name to pull-up value.
    """
    found = {}
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        pairs = (("1", "8"), ("2", "7"), ("3", "6"), ("4", "5")) if ref.startswith("RN") else (("1", "2"),) if ref.startswith("R") else ()
        m = pad_net_map(board, ref) if pairs else {}
        for a, b in pairs:
            ends = {m[a], m[b]}
            if "+5V_CART" in ends and len(ends) == 2:
                found.setdefault((ends - {"+5V_CART"}).pop(), []).append((ref, fp.GetValue()))
    bad = {n: found.get(n, "none") for n, want in lines.items() if [v for _, v in found.get(n, [])] != [want]}
    check(not bad, f"{board_name} a pull-up to +5V_CART on each of the {len(lines)} lines the cartridge drives ({bad if bad else 'OK'})")


def verify_button_current(board, board_name: str):
    """C&K asks for at least 1 mA through the READ/EJECT button."""
    m = pad_net_map(board, "R18")
    check(set(m.values()) == {"+3V3", "BTN_ACTION_N"} and board.FindFootprintByReference("R18").GetValue() == "1k", f"{board_name} R18: 1k from READ/EJECT to +3V3 (3.3 mA through the button)")


def verify_slot_resistors(board, slot: str, chips: list, driven: set, board_name: str):
    """
    Every line that drives the cartridge passes a 68 ohm resistor. The chip side carries the net name plus _R and joins
    one chip pin to one resistor pin; the slot side reaches the slot.
    """
    bad, seen = [], set()
    for fp in board.GetFootprints():
        if fp.GetValue() != "4x68R":
            continue
        rm = pad_net_map(board, fp.GetReference())
        for a, b in (("1", "8"), ("2", "7"), ("3", "6"), ("4", "5")):
            if rm[a] != rm[b] + "_R":
                bad.append(f"{fp.GetReference()}.{a}/{b}: {rm[a]} and {rm[b]}")
                continue
            on = {x.split(".")[0] for x in pins_on_net(board, rm[a])}
            if len(pins_on_net(board, rm[a])) != 2 or not on & set(chips):
                bad.append(f"{rm[a]} joins {sorted(pins_on_net(board, rm[a]))}")
            seen.add(rm[b])
    if seen != driven:
        bad.append(f"missing {sorted(driven - seen)}, unexpected {sorted(seen - driven)}")
    direct = {p.GetNetname() for p in board.FindFootprintByReference(slot).Pads()} & {n + "_R" for n in driven}
    if direct:
        bad.append(f"slot pins on the chip side: {sorted(direct)}")
    check(not bad, f"{board_name} 68 ohm in each of the {len(driven)} lines that drive the cartridge ({'; '.join(bad[:4]) if bad else 'OK'})")


def verify_cb3t3245(board, ref: str, a_nets: list, b_nets: list, board_name: str):
    """SN74CB3T3245: always on. Side A is the 3.3 V bus, side B the 5 V Z80; the chip limits what reaches side A to its own 3.3 V."""
    pm = pad_net_map(board, ref)
    expected = {"1": "NC", "10": "GND", "19": "GND", "20": "+3V3"}
    for i in range(8):
        expected[str(2 + i)] = a_nets[i]
        expected[str(18 - i)] = b_nets[i]
    bad = [f"pin {k}: {pm.get(k)} != {v}" for k, v in expected.items() if pm.get(k) != v]
    check(not bad, f"{board_name} {ref} (SN74CB3T3245) all 20 pins, 3.3 V bus on A, Z80 on B ({'; '.join(bad) if bad else 'OK'})")


def verify_8t245_full(board, ref: str, dir_net: str, a_nets: list, b_nets: list, board_name: str):
    pm = pad_net_map(board, ref)
    expected = {
        "1": "+3V3", "2": dir_net,
        "11": "GND", "12": "GND", "13": "GND",
        "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
    }
    for i in range(8):
        expected[str(3 + i)] = a_nets[i]
        expected[str(21 - i)] = b_nets[i]
    bad = [f"pin {k}: {pm.get(k)} != {v}" for k, v in expected.items() if pm.get(k) != v]
    check(not bad, f"{board_name} {ref} (SN74LXC8T245PW) all 24 pins A1..A8<->B1..B8 ({'; '.join(bad) if bad else 'OK'})")


def verify_lv8t574_full(board, ref: str, clk_net: str, q_nets: list, board_name: str):
    pm = pad_net_map(board, ref)
    expected = {"1": "LATCH_OE_N", "10": "GND", "11": clk_net, "20": "+5V_CART"}
    for i in range(8):
        expected[str(2 + i)] = f"LBUS{i}"
        expected[str(19 - i)] = q_nets[i]
    bad = [f"pin {k}: {pm.get(k)} != {v}" for k, v in expected.items() if pm.get(k) != v]
    check(not bad, f"{board_name} {ref} (SN74LV8T574PW) all 20 pins D0..D7->Q0..Q7 ({'; '.join(bad) if bad else 'OK'})")


def verify_rp2350_gpio_parity(board, mcu_ref: str, gpio_to_expected_net: dict, label: str):
    pm = pad_net_map(board, mcu_ref)
    bad = []
    for gpio, exp_net in sorted(gpio_to_expected_net.items()):
        pin = RP2350B_GPIO_TO_PIN[gpio]
        got = pm.get(pin)
        if got != exp_net:
            bad.append(f"GPIO{gpio}(pin {pin}): PCB='{got}' != FW='{exp_net}'")
    check(not bad, f"{label} ({len(gpio_to_expected_net)} GPIOs checked"
                   + (f"; FAIL: {'; '.join(bad)}" if bad else ", 100% match") + ")")


def without_dates(name: str, data: bytes) -> list:
    """What counts in a factory file: its lines without export time and KiCad version, or the drawing streams of a PDF."""
    if name.endswith(".pdf"):
        streams = re.findall(rb"stream\r?\n(.*?)\r?\nendstream", data, re.S)
        return [zlib.decompressobj().decompress(x) if x[:1] == b"\x78" else x for x in streams]
    return [x for x in data.splitlines() if not re.search(rb'CreationDate|GenerationSoftware|Created by KiCad|DRILL file|"Version"', x)]


def read_file(path: str) -> bytes:
    with open(path, "rb") as f:
        return f.read()


def verify_factory_files(board, fab_dir: str, prefix: str, board_name: str):
    """PCBWay builds from these files, not from the KiCad board. So compare each of them with what the board gives right now."""
    cfg = next(c for c in fab_export.BOARDS.values() if c["prefix"] == prefix)
    zip_path, cpl_path, pdf_path = (os.path.join(fab_dir, f"{prefix}_pcbway_{x}") for x in ("gerbers.zip", "centroid_pos.csv", "assembly_top.pdf"))
    with tempfile.TemporaryDirectory(prefix="jes_fresh_") as tmp:
        fab_export.export_order_files(cfg, tmp)
        fresh = {n: read_file(os.path.join(tmp, n)) for n in os.listdir(tmp)}
        fab_export.export_assembly_pdf(cfg, os.path.join(tmp, "asm.pdf"))
        fresh_pdf = read_file(os.path.join(tmp, "asm.pdf"))
    cure = "if the board or KiCad has changed, export again with export_cart_docks_fab_and_renders.py"

    # Gerbers and drills
    bad = []
    if not os.path.exists(zip_path):
        bad.append(f"missing {os.path.basename(zip_path)}")
    else:
        with zipfile.ZipFile(zip_path) as zf:
            have = {n: zf.read(n) for n in zf.namelist()}
        for n in sorted({*have, *fresh, *(f"{prefix}-{x}" for x in ORDER_LAYERS)}):
            if n not in have:
                bad.append(f"{n} missing")
            elif n not in fresh:
                bad.append(f"{n} does not belong in the ZIP")
            elif without_dates(n, have[n]) != without_dates(n, fresh[n]):
                bad.append(f"{n} differs")
        # Gerbers have to count from the board's lower left corner, as the placement file does
        gm1 = have.get(f"{prefix}-Edge_Cuts.gm1", b"").decode("utf-8", errors="ignore")
        xy = [(int(x) / 1e6, int(y) / 1e6) for x, y in re.findall(r"X(-?\d+)Y(-?\d+)", gm1)]
        if not xy or abs(min(x for x, _ in xy)) > 0.005 or abs(min(y for _, y in xy)) > 0.005:
            bad.append("the board outline does not start at (0, 0)")
    check(not bad, f"{board_name} Gerber ZIP is what the board gives now, file by file ({'; '.join([*bad, cure]) if bad else f'{len(fresh)} files'})")

    verify_placement(board, cpl_path, board_name)

    ok = os.path.exists(pdf_path) and without_dates(pdf_path, read_file(pdf_path)) == without_dates(pdf_path, fresh_pdf)
    check(ok, f"{board_name} assembly drawing shows this board ({'OK' if ok else f'{os.path.basename(pdf_path)} is missing or different; {cure}'})")


def verify_placement(board, cpl_path: str, board_name: str):
    """PCBWay's machine puts every part where this file says: all parts to be fitted, once each, where the board has them."""
    if not os.path.exists(cpl_path):
        check(False, f"{board_name} placement file: missing {os.path.basename(cpl_path)}")
        return
    origin = board.GetDesignSettings().GetAuxOrigin()
    want = {}
    for fp in board.GetFootprints():
        if not fp.IsDNP() and not fp.GetReference().startswith(("H", "FID")):
            at = fp.GetPosition()
            want[fp.GetReference()] = (
                pcbnew.ToMM(at.x - origin.x), pcbnew.ToMM(origin.y - at.y), fp.GetOrientationDegrees(),
                "Bottom" if fp.IsFlipped() else "Top", fp.GetValue(), str(fp.GetFPID().GetLibItemName()),
            )
    with open(cpl_path, newline="") as f:
        rows = list(csv.DictReader(f))
    bad = []
    seen = set()
    for row in rows:
        ref = row["Designator"]
        if ref not in want:
            bad.append(f"{ref} must not be fitted")
            continue
        if ref in seen:
            bad.append(f"{ref} listed twice")
        seen.add(ref)
        x, y, rot, *rest = want[ref]
        if math.hypot(float(row["Mid X (mm)"]) - x, float(row["Mid Y (mm)"]) - y) > 0.002:
            bad.append(f"{ref} at ({row['Mid X (mm)']}, {row['Mid Y (mm)']}), board has ({x:.3f}, {y:.3f})")
        if abs((float(row["Rotation"]) - rot + 180) % 360 - 180) > 0.06:
            bad.append(f"{ref} turned {row['Rotation']}, board has {rot % 360:.1f}")
        if [row["Layer"], row["Val"], row["Package"]] != rest:
            bad.append(f"{ref} is {row['Layer']}, {row['Val']}, {row['Package']}, board has {', '.join(rest)}")
    bad += [f"{ref} not listed" for ref in sorted(set(want) - seen)]
    shown = "; ".join(bad[:12]) + (f"; and {len(bad) - 12} more" if len(bad) > 12 else "")
    check(not bad, f"{board_name} placement file has every part where the board has it ({shown or f'{len(rows)} parts'})")


def verify_copper_dfm_and_fab(board, mcu_ref: str, power_nets: set, dsn_path: str, fab_dir: str, prefix: str, board_name: str):
    """
    Enforce Red-Team physical copper, inner-plane continuity, thermal via, track-width,
    silkscreen URL branding, DSN path sanitization, and files for PCBWay that match the board!
    """
    # 1. Silkscreen URL branding: https://tinycomputers.io/ on F.Silkscreen
    has_url = False
    for d in board.GetDrawings():
        if isinstance(d, pcbnew.PCB_TEXT) and d.GetLayer() == pcbnew.F_SilkS:
            if "https://tinycomputers.io/" in d.GetText():
                has_url = True
                break
    check(has_url, f"{board_name} F.Silkscreen includes 'https://tinycomputers.io/' branding")

    # 2. >= 9 GND vias inside RP2350B EP Pad 81 + 0 non-EP via-in-SMD-pad!
    mcu_fp = board.FindFootprintByReference(mcu_ref)
    ep_pad = mcu_fp.FindPadByNumber("81")
    ep_cx, ep_cy = pcbnew.ToMM(ep_pad.GetPosition().x), pcbnew.ToMM(ep_pad.GetPosition().y)
    ep_hw, ep_hh = pcbnew.ToMM(ep_pad.GetSizeX()) * 0.5, pcbnew.ToMM(ep_pad.GetSizeY()) * 0.5

    smd_pads = []
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        for p in fp.Pads():
            if p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD and p.IsOnCopperLayer():
                if ref == mcu_ref and p.GetNumber() == "81":
                    continue
                if ref == "U3" and p.GetNumber() == "39":
                    continue
                bb = p.GetBoundingBox()
                smd_pads.append((
                    ref, p.GetNumber(),
                    pcbnew.ToMM(bb.GetLeft()), pcbnew.ToMM(bb.GetRight()),
                    pcbnew.ToMM(bb.GetTop()), pcbnew.ToMM(bb.GetBottom()),
                ))

    ep_vias = 0
    smd_via_hits = []
    zero_via_nets = {"VREG_LX", "XIN", "XOUT_R", "XOUT"}
    zero_via_violations = []
    inner_tracks = []
    thin_sig_tracks = []
    thin_strict_pwr = []
    pwr_total_len = 0.0
    pwr_wide_len = 0.0

    # Primary unpoured supply rails that must be 100% >= 0.50mm outside <=2.2mm fine-pitch pad entries
    strict_rails = {"VBUS_RAW", "+5V_VBUS", "+5V_ACC", "BUCK_SW", "+1V1", "VREG_LX", "VREG_AVDD"}
    fine_pad_pts = []
    for fp in board.GetFootprints():
        for p in fp.Pads():
            if p.IsOnCopperLayer() and min(pcbnew.ToMM(p.GetSizeX()), pcbnew.ToMM(p.GetSizeY())) < 0.55:
                fine_pad_pts.append((pcbnew.ToMM(p.GetPosition().x), pcbnew.ToMM(p.GetPosition().y)))

    for item in board.GetTracks():
        net = item.GetNetname()
        if isinstance(item, pcbnew.PCB_VIA):
            vx, vy = pcbnew.ToMM(item.GetPosition().x), pcbnew.ToMM(item.GetPosition().y)
            if net == "GND" and abs(vx - ep_cx) <= ep_hw and abs(vy - ep_cy) <= ep_hh:
                ep_vias += 1
            for ref, pnum, x0, x1, y0, y1 in smd_pads:
                if (x0 + 0.02) <= vx <= (x1 - 0.02) and (y0 + 0.02) <= vy <= (y1 - 0.02):
                    smd_via_hits.append(f"{ref}.{pnum}@({vx:.2f},{vy:.2f})")
            if net in zero_via_nets:
                zero_via_violations.append(f"Via on {net}@({vx:.2f},{vy:.2f})")
        elif isinstance(item, pcbnew.PCB_TRACK):
            lyr = item.GetLayer()
            if lyr in (pcbnew.In1_Cu, pcbnew.In2_Cu):
                inner_tracks.append(f"{net} on layer {lyr}")
            if net in zero_via_nets and lyr != pcbnew.F_Cu:
                zero_via_violations.append(f"{net} on non-F.Cu layer")
            w = pcbnew.ToMM(item.GetWidth())
            L = pcbnew.ToMM(item.GetLength())
            if w < 0.159:
                thin_sig_tracks.append(f"{net} w={w:.3f}mm")
            if net in power_nets and net != "+5V_HDMI":
                pwr_total_len += L
                if w >= 0.499:
                    pwr_wide_len += L
                if net in strict_rails and w < 0.499:
                    sx, sy = pcbnew.ToMM(item.GetStart().x), pcbnew.ToMM(item.GetStart().y)
                    ex, ey = pcbnew.ToMM(item.GetEnd().x), pcbnew.ToMM(item.GetEnd().y)
                    near_fine = any(
                        math.hypot(sx - px, sy - py) < 3.4 or math.hypot(ex - px, ey - py) < 3.4
                        for px, py in fine_pad_pts
                    )
                    if not near_fine:
                        thin_strict_pwr.append(f"{net} w={w:.3f}mm @({sx:.1f},{sy:.1f})")

    wide_pct = 100.0 * pwr_wide_len / max(pwr_total_len, 1e-6)
    check(ep_vias >= 9, f"{board_name} {mcu_ref} EP Pad 81 thermal/ground via grid ({ep_vias} GND vias >= 9)")
    check(not smd_via_hits, f"{board_name} 0 non-EP via-in-SMD-pad ({'; '.join(smd_via_hits[:5]) if smd_via_hits else '0 violations'})")
    check(not zero_via_violations, f"{board_name} VREG_LX + 12MHz crystal 100% F.Cu with 0 vias ({'; '.join(zero_via_violations) if zero_via_violations else 'OK'})")
    check(not thin_sig_tracks and not thin_strict_pwr and wide_pct >= 68.0,
          f"{board_name} track widths: 0 tracks < 0.16mm, 100% primary rails >= 0.50mm, {wide_pct:.1f}% total Power copper >= 0.50mm ({'; '.join((thin_sig_tracks + thin_strict_pwr)[:5]) if (thin_sig_tracks or thin_strict_pwr) else 'OK'})")

    # 3. Solid unbroken In1.Cu (GND) == 1 single copper island & In2.Cu (+3V3) continuous with 0 signal tracks!
    in1_islands = 0
    in2_islands = 0
    for z in board.Zones():
        if z.GetLayer() == pcbnew.In1_Cu and z.GetNetname() == "GND":
            in1_islands += z.GetFilledPolysList(pcbnew.In1_Cu).OutlineCount()
        elif z.GetLayer() == pcbnew.In2_Cu and z.GetNetname() == "+3V3":
            in2_islands += z.GetFilledPolysList(pcbnew.In2_Cu).OutlineCount()
    check(in1_islands == 1 and in2_islands == 1 and not inner_tracks,
          f"{board_name} solid inner planes: In1.Cu(GND)={in1_islands} unbroken island, In2.Cu(+3V3)={in2_islands} unbroken island, {len(inner_tracks)} inner signal tracks")

    # 4. DSN public-repo path sanitization
    dsn_txt = open(dsn_path, "r").read()
    check("/Users/" not in dsn_txt, f"{board_name} Specctra DSN sanitized (0 '/Users/' private paths)")

    # 5. What PCBWay gets
    verify_factory_files(board, fab_dir, prefix, board_name)


def verify_console():
    print("\n=== 1. Model JES-01 Console Motherboard Rev 0.9 ===")
    pcb = pcbnew.LoadBoard(os.path.join(HW, "jes_phase0.kicad_pcb"))
    fab_dir = os.path.join(HW, "fab", "pcbway")
    verify_bom_and_footprints(pcb, os.path.join(fab_dir, "jes_phase0_pcbway_bom.csv"), "Console")
    verify_common_rp2350b(pcb, "U2", "L1", "R64", "C27", "Console")
    # Pin 15's capacitor stands between two HDMI pairs, so it sits further out than the others
    verify_rp2350b_supply(pcb, "U2", "L1", "Console", {"15": ("+3V3", 0.1, 5.2)})
    verify_qspi_soic8(pcb, "U4", "QSPI_SS_N", "W25Q128JVSIQ 16MB Flash", "Console")
    verify_qspi_soic8(pcb, "U5", "PSRAM_CS_N", "APS6404L-3SQR-SN 8MB PSRAM", "Console")
    verify_crystal_circuit(pcb, "Y1", "R8", "C8", "C9", "Console")

    # F1 Input PTC Fuse (VBUS_RAW -> +5V_VBUS)
    f1 = pad_net_map(pcb, "F1")
    check(set(f1.values()) == {"VBUS_RAW", "+5V_VBUS"}, "Console F1 (MF-MSMF250/16X-2 2.5A 1812 PTC) VBUS_RAW <-> +5V_VBUS OK")

    verify_surge_filter(pcb, "R75", "C41", "J_USB", "Console")
    # U6: AP63200WU-7 TSOT-23-6 + L2 SRN5040-4R7M. Its feedback pin regulates to 0.8 V, so R73/R74 set the 3.3 V rail
    u6 = pad_net_map(pcb, "U6")
    l2 = pad_net_map(pcb, "L2")
    exp_u6 = {"1": "BUCK_FB", "2": "+5V_VBUS", "3": "+5V_VBUS", "4": "GND", "5": "BUCK_SW", "6": "BUCK_BST"}
    bad_u6 = [f"pin {k}: {u6.get(k)} != {v}" for k, v in exp_u6.items() if u6.get(k) != v]
    if set(l2.values()) != {"BUCK_SW", "+3V3"}:
        bad_u6.append(f"L2={l2} != BUCK_SW/+3V3")
    check(not bad_u6, f"Console U6 (AP63200WU-7) + L2 (Bourns SRN5040-4R7M 3.5A) ({'; '.join(bad_u6) if bad_u6 else 'OK'})")
    bad_fb = []
    for ref, value, nets in (("R73", "196k", {"BUCK_FB", "+3V3"}), ("R74", "62k", {"BUCK_FB", "GND"}), ("C40", "100pF", {"BUCK_FB", "+3V3"})):
        if set(pad_net_map(pcb, ref).values()) != nets:
            bad_fb.append(f"{ref} not {' <-> '.join(sorted(nets))}")
        if pcb.FindFootprintByReference(ref).GetValue() != value:
            bad_fb.append(f"{ref} is not {value}")
        fbx, fby = pad_pos_mm(pcb, "U6", "1")
        px, py = pad_pos_mm(pcb, ref, "1")
        if math.hypot(px - fbx, py - fby) > 3.0:
            bad_fb.append(f"{ref} more than 3 mm from U6 pin 1")
    v33 = 0.8 * (1 + 196 / 62)
    check(not bad_fb, f"Console U6 output divider R73/R74 + C40 beside pin 1: {v33:.2f} V ({'; '.join(bad_fb) if bad_fb else 'OK'})")

    # USB-C Sink (J_USB -> VBUS_RAW) & Cold-Socket USB-C Host (J_ACC -> 36k Rp to +3V3 + 10k Sense to U10 GPB4/5 + 150uF C24!)
    verify_ap2171(pcb, "U11", "+5V_ACC", "ACC_FAULT_N", "ACC_VBUS_EN", "+5V_VBUS", "Console")
    verify_usblc6(pcb, "U7", "USB_DM_CONN", "USB_DP_CONN", "VBUS_RAW", "Console")
    verify_usblc6(pcb, "U12", "ACC_DM_CONN", "ACC_DP_CONN", "+5V_ACC", "Console")
    verify_usbc_port(pcb, "J_USB", "VBUS_RAW", "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN",
                     "R24", "R25", "GND", "R26", "R27", "USB_DM", "USB_DP", 47.10, "Console")
    verify_usbc_port(pcb, "J_ACC", "+5V_ACC", "ACC_CC1", "ACC_CC2", "ACC_DP_CONN", "ACC_DM_CONN",
                     "R52", "R53", "+3V3", "R54", "R55", "USB_HOST_DM", "USB_HOST_DP", 47.10, "Console")

    c24 = pad_net_map(pcb, "C24")
    r58 = pad_net_map(pcb, "R58")
    r59 = pad_net_map(pcb, "R59")
    r56 = pad_net_map(pcb, "R56")
    r57 = pad_net_map(pcb, "R57")
    check(c24 == {"1": "+5V_ACC", "2": "GND"}
          and set(r58.values()) == {"ACC_CC1", "ACC_CC1_SENSE"}
          and set(r59.values()) == {"ACC_CC2", "ACC_CC2_SENSE"}
          and set(r56.values()) == {"ACC_DM_CONN", "GND"}
          and set(r57.values()) == {"ACC_DP_CONN", "GND"},
          "Console J_ACC cold-socket CC1/CC2 10k sense + C24 150uF polymer bulk + R56/R57 15k D-/D+ pull-downs OK")

    check(set(pad_net_map(pcb, "R76").values()) == {"+5V_ACC", "GND"} and pcb.FindFootprintByReference("R76").GetValue() == "1k",
          "Console R76 (1k) drains the accessory port's 5 V when U11 is off")
    # J_HDMI + 8x 270R HSTX + U14/U15 TPD4E05U06DQAR ESD + U13 AP2331SA-7 Reverse-Blocking Switch + R22/R23 1.8k DDC
    jh = pad_net_map(pcb, "J_HDMI")
    exp_jh = {
        "1": "HDMI_D2P", "2": "GND", "3": "HDMI_D2N",
        "4": "HDMI_D1P", "5": "GND", "6": "HDMI_D1N",
        "7": "HDMI_D0P", "8": "GND", "9": "HDMI_D0N",
        "10": "HDMI_CKP", "11": "GND", "12": "HDMI_CKN",
        "13": "NC", "14": "NC", "15": "HDMI_SCL", "16": "HDMI_SDA",
        "17": "GND", "18": "+5V_HDMI", "19": "HDMI_HPD", "SH": "GND",
    }
    bad_jh = [f"pin {k}: {jh.get(k)} != {v}" for k, v in exp_jh.items() if jh.get(k) != v]
    for rref, snet, dnet in [
        ("R12", "HSTX_D2P", "HDMI_D2P"), ("R13", "HSTX_D2N", "HDMI_D2N"),
        ("R14", "HSTX_D1P", "HDMI_D1P"), ("R15", "HSTX_D1N", "HDMI_D1N"),
        ("R16", "HSTX_D0P", "HDMI_D0P"), ("R17", "HSTX_D0N", "HDMI_D0N"),
        ("R18", "HSTX_CKP", "HDMI_CKP"), ("R19", "HSTX_CKN", "HDMI_CKN"),
    ]:
        if set(pad_net_map(pcb, rref).values()) != {snet, dnet}:
            bad_jh.append(f"{rref} not {snet}<->{dnet}")
    u13 = pad_net_map(pcb, "U13")
    if u13 != {"1": "GND", "2": "+5V_HDMI", "3": "+5V_VBUS"}:
        bad_jh.append(f"U13 AP2331SA-7={u13} != 1=GND,2=+5V_HDMI,3=+5V_VBUS")
    if set(pad_net_map(pcb, "C28").values()) != {"+5V_HDMI", "GND"}:
        bad_jh.append("C28 1uF missing on +5V_HDMI")
    for eref, n1, n2, n4, n5 in [
        ("U14", "HDMI_D2P", "HDMI_D2N", "HDMI_D1P", "HDMI_D1N"),
        ("U15", "HDMI_D0P", "HDMI_D0N", "HDMI_CKP", "HDMI_CKN"),
    ]:
        em = pad_net_map(pcb, eref)
        exp_e = {"1": n1, "2": n2, "3": "GND", "4": n4, "5": n5, "10": n1, "9": n2, "8": "GND", "7": n4, "6": n5}
        if em != exp_e:
            bad_jh.append(f"{eref}={em} != {exp_e}")
    if set(pad_net_map(pcb, "R22").values()) != {"HDMI_SCL", "+5V_HDMI"} or set(pad_net_map(pcb, "R23").values()) != {"HDMI_SDA", "+5V_HDMI"}:
        bad_jh.append("R22/R23 1.8k DDC pull-ups miswired")
    # A TV holds each wire at 3.3 V -5% through 50 ohm. A pin may lose 0.5 V at its rated current (RP2350 data sheet, table 1683).
    hstx_src = open(os.path.join(FW, "rp2350_console", "src", "hstx_hdmi.c")).read()
    m = re.search(r"^\s*gpio_set_drive_strength\(pin, GPIO_DRIVE_STRENGTH_(\d+)MA\);", hstx_src, re.M)
    drive_ma = int(m.group(1)) if m else 4
    series = max(float(pcb.FindFootprintByReference(f"R{n}").GetValue().rstrip("R")) for n in range(12, 20))
    swing_mv = 3135.0 * 50.0 / (50.0 + series * 1.01 + 500.0 / drive_ma)
    check(swing_mv >= 400.0, f"Console HDMI pins at {drive_ma} mA give a TV at least {swing_mv:.0f} mV per wire (HDMI asks for 400)")
    check(not bad_jh, f"Console J_HDMI + 8x 270R + U14/U15 TPD4E05U06DQAR ESD + U13 AP2331SA-7 + 1.8k DDC ({'; '.join(bad_jh) if bad_jh else 'OK'})")

    # J_SD + pull-ups
    jsd = pad_net_map(pcb, "J_SD")
    exp_jsd = {
        "1": "SD_DAT2", "2": "SD_CSN", "3": "SD_MOSI", "4": "+3V3",
        "5": "SD_SCK", "6": "GND", "7": "SD_MISO", "8": "SD_DAT1",
        "9": "SD_CDN", "10": "GND", "SH": "GND",
    }
    bad_jsd = [f"pin {k}: {jsd.get(k)} != {v}" for k, v in exp_jsd.items() if jsd.get(k) != v]
    for rref, net in [("R32", "SD_CSN"), ("R33", "SD_MOSI"), ("R34", "SD_MISO"), ("R35", "SD_CDN"), ("R69", "SD_DAT1"), ("R70", "SD_DAT2")]:
        if set(pad_net_map(pcb, rref).values()) != {net, "+3V3"}:
            bad_jsd.append(f"{rref} pull-up missing on {net}")
    check(not bad_jsd, f"Console J_SD (Hirose DM3AT-SF-PEJM5) all 10 pins + pull-ups ({'; '.join(bad_jsd) if bad_jsd else 'OK'})")

    # U10: MCP23S17-E/SS — LOCKED REV 0.6 PORT A (21..28) & PORT B (1..8) CONTRACT!
    u10 = pad_net_map(pcb, "U10")
    exp_u10 = {
        "1": "Z80_RESB", "2": "Z80_BUSAK_N", "3": "Z80_M1_N", "4": "ESP_EN_DRV",
        "5": "ACC_CC1_SENSE", "6": "ACC_CC2_SENSE", "7": "Z80_NMI_N", "8": "NC",
        "9": "+3V3", "10": "GND", "11": "EXP_CS_N", "12": "IPC_SPI_SCK",
        "13": "IPC_SPI_MOSI", "14": "IPC_SPI_MISO", "15": "GND", "16": "GND",
        "17": "GND", "18": "RP_RUN", "19": "NC", "20": "NC",
        "21": "CPU_RESB", "22": "BE_6502", "23": "Z80_BUSRQ_N", "24": "ACC_VBUS_EN",
        "25": "LED_6502_DRV", "26": "LED_Z80_DRV", "27": "LED_ACC_DRV", "28": "ACC_FAULT_N",
    }
    bad_u10 = [f"pin {k}: {u10.get(k)} != {v}" for k, v in exp_u10.items() if u10.get(k) != v]
    if set(pad_net_map(pcb, "R63").values()) != {"ESP_EN_DRV", "ESP_EN"} or pcb.FindFootprintByReference("R63").GetValue() != "470R":
        bad_u10.append("R63 470R not ESP_EN_DRV<->ESP_EN")
    if set(pad_net_map(pcb, "R60").values()) != {"Z80_RESB", "GND"}:
        bad_u10.append("R60 10k PD missing on Z80_RESB")
    if set(pad_net_map(pcb, "R61").values()) != {"Z80_BUSAK_N", "+3V3"}:
        bad_u10.append("R61 10k PU missing on Z80_BUSAK_N")
    if set(pad_net_map(pcb, "R62").values()) != {"Z80_M1_N", "+3V3"}:
        bad_u10.append("R62 10k PU missing on Z80_M1_N")
    check(not bad_u10, f"Console U10 (MCP23S17-E/SS) Rev 0.6 Port A + Port B contract ({'; '.join(bad_u10) if bad_u10 else 'all 28 pins OK'})")

    # U3: ESP32-WROOM-32E + J_ESP 470R series protection + main_esp32.c GPIO parity
    u3 = pad_net_map(pcb, "U3")
    jesp = pad_net_map(pcb, "J_ESP")
    check(u3["1"] == "GND" and u3["2"] == "+3V3" and u3["3"] == "ESP_EN"
          and u3["15"] == "GND" and u3["38"] == "GND" and u3["39"] == "GND"
          and u3["25"] == "ESP_IO0" and u3["34"] == "ESP_RXD0" and u3["35"] == "ESP_TXD0"
          and jesp == {"1": "GND", "2": "ESP_IO0", "3": "J_ESP_RXD0", "4": "J_ESP_TXD0"}
          and set(pad_net_map(pcb, "R65").values()) == {"ESP_RXD0", "J_ESP_RXD0"}
          and set(pad_net_map(pcb, "R66").values()) == {"ESP_TXD0", "J_ESP_TXD0"},
          "Console U3 (ESP32-WROOM-32E) + J_ESP 470R series UART protection OK")
    check(all(u3.get(str(p), "NC") == "NC" for p in [4, 5, 6, 7, 14, 17, 18, 19, 20, 21, 22]),
          "Console U3 (ESP32-WROOM-32E) internal flash, input-only, and GPIO12 strap pins safely NC")

    # The ESP32 drives its SPI output even when it is not selected: U16 must be the only way from it to the line U10 shares
    on_net = lambda net: {f"{fp.GetReference()}.{p.GetNumber()}" for fp in pcb.GetFootprints() for p in fp.Pads() if p.GetNetname() == net}
    u16 = pad_net_map(pcb, "U16")
    check(u16 == {"1": "IPC_SPI_CSN", "2": "ESP_SPI_MISO", "3": "GND", "4": "IPC_SPI_MISO", "5": "+3V3"}
          and on_net("ESP_SPI_MISO") == {"U3.31", "U16.2", "R71.2"} and on_net("IPC_SPI_MISO") == {"U2.36", "U10.14", "U16.4"}
          and set(pad_net_map(pcb, "R71").values()) == {"ESP_SPI_MISO", "+3V3"} and set(pad_net_map(pcb, "C38").values()) == {"+3V3", "GND"},
          "Console U16 (SN74LVC1G125) keeps the ESP32 off IPC_SPI_MISO unless IPC_SPI_CSN is low")

    esp_defs = parse_c_defines(os.path.join(FW, "esp32_coproc", "src", "main_esp32.c"))
    esp_map = [
        ("ESP_PIN_SD_MISO", "SD_MISO"), ("ESP_PIN_SD_CDN", "SD_CDN"),
        ("ESP_PIN_SD_CS", "SD_CSN"), ("ESP_PIN_SD_SCK", "SD_SCK"),
        ("ESP_PIN_SD_MOSI", "SD_MOSI"), ("ESP_PIN_IPC_CS", "IPC_SPI_CSN"),
        ("ESP_PIN_IPC_SCK", "IPC_SPI_SCK"), ("ESP_PIN_IPC_MISO", "ESP_SPI_MISO"),
        ("ESP_PIN_IPC_MOSI", "IPC_SPI_MOSI"), ("ESP_PIN_BT_LED", "BT_LED_DRV"),
        ("ESP_PIN_BT_PAIR_N", "BT_PAIR_BTN_N"),
    ]
    bad_esp = []
    for sym, exp_net in esp_map:
        gpio = esp_defs[sym]
        pin = ESP32_GPIO_TO_PIN[gpio]
        if u3.get(pin) != exp_net:
            bad_esp.append(f"{sym}=GPIO{gpio}(pin {pin}): PCB='{u3.get(pin)}' != '{exp_net}'")
    check(not bad_esp, f"Console U3 <-> main_esp32.c GPIO parity (11 GPIOs checked"
                       + (f"; FAIL: {'; '.join(bad_esp)}" if bad_esp else ", 100% match") + ")")

    # U1A (W65C02S6TPG-14) & U1B (Z84C0010PEG) — ALL 40 PINS + 0.95mm Socket Drills + Independent Resets!
    u1a = pad_net_map(pcb, "U1A")
    exp_u1a = {
        "1": "CPU_VPB", "2": "CPU_RDY_6502", "3": "NC", "4": "CPU_IRQB", "5": "NC",
        "6": "CPU_NMIB", "7": "CPU_SYNC", "8": "+3V3",
        "9": "CPU_A0", "10": "CPU_A1", "11": "CPU_A2", "12": "CPU_A3",
        "13": "CPU_A4", "14": "CPU_A5", "15": "CPU_A6", "16": "CPU_A7",
        "17": "CPU_A8", "18": "CPU_A9", "19": "CPU_A10", "20": "CPU_A11",
        "21": "GND", "22": "CPU_A12", "23": "CPU_A13", "24": "CPU_A14", "25": "CPU_A15",
        "26": "CPU_D7", "27": "CPU_D6", "28": "CPU_D5", "29": "CPU_D4",
        "30": "CPU_D3", "31": "CPU_D2", "32": "CPU_D1", "33": "CPU_D0",
        "34": "BUS_RW_N", "35": "NC", "36": "BE_6502", "37": "CPU_PHI2",
        "38": "CPU_SOB", "39": "NC", "40": "CPU_RESB",
    }
    bad_u1a = [f"pin {k}: {u1a.get(k)} != {v}" for k, v in exp_u1a.items() if u1a.get(k) != v]
    check(not bad_u1a, f"Console U1A (W65C02S6TPG-14 PDIP-40, Pin 40=CPU_RESB) all 40 pins ({'; '.join(bad_u1a) if bad_u1a else 'OK'})")

    u1b = pad_net_map(pcb, "U1B")
    exp_u1b = {
        "1": "Z5_A11", "2": "Z5_A12", "3": "Z5_A13", "4": "Z5_A14", "5": "Z5_A15",
        "6": "Z80_CLK", "7": "Z5_D4", "8": "Z5_D3", "9": "Z5_D5", "10": "Z5_D6",
        "11": "+5V_VBUS", "12": "Z5_D2", "13": "Z5_D7", "14": "Z5_D0", "15": "Z5_D1",
        "16": "CPU_IRQB", "17": "Z80_NMI_N", "18": "NC", "19": "Z5_MREQ_N",
        "20": "Z5_IORQ_N", "21": "Z5_RD_N", "22": "Z5_WR_N", "23": "Z5_BUSAK_N",
        "24": "Z80_WAIT_N", "25": "Z80_BUSRQ_N", "26": "Z80_RESB",
        "27": "Z5_M1_N", "28": "NC", "29": "GND",
        "30": "Z5_A0", "31": "Z5_A1", "32": "Z5_A2", "33": "Z5_A3",
        "34": "Z5_A4", "35": "Z5_A5", "36": "Z5_A6", "37": "Z5_A7",
        "38": "Z5_A8", "39": "Z5_A9", "40": "Z5_A10",
    }
    bad_u1b = [f"pin {k}: {u1b.get(k)} != {v}" for k, v in exp_u1b.items() if u1b.get(k) != v]
    check(not bad_u1b, f"Console U1B (Z84C0010PEG PDIP-40 at 5 V, 11=+5V_VBUS, 26=Z80_RESB) all 40 pins ({'; '.join(bad_u1b) if bad_u1b else 'OK'})")

    # Four bus switches keep the Z80's 5 V outputs off the 3.3 V bus. /WR has no direction of its own on the shared line
    verify_cb3t3245(pcb, "U17", [f"CPU_A{i}" for i in (10, 11, 9, 12, 8, 13, 14, 15)], [f"Z5_A{i}" for i in (10, 11, 9, 12, 8, 13, 14, 15)], "Console")
    verify_cb3t3245(pcb, "U18", [f"CPU_A{i}" for i in range(8)], [f"Z5_A{i}" for i in range(8)], "Console")
    verify_cb3t3245(pcb, "U19", [f"CPU_D{i}" for i in (4, 3, 5, 6, 2, 7, 0, 1)], [f"Z5_D{i}" for i in (4, 3, 5, 6, 2, 7, 0, 1)], "Console")
    verify_cb3t3245(pcb, "U20", ["NC", "NC", "Z80_RD_N", "Z80_IORQ_N", "BUS_RW_N", "Z80_MREQ_N", "Z80_BUSAK_N", "Z80_M1_N"],
                    ["NC", "NC", "Z5_RD_N", "Z5_IORQ_N", "Z5_WR_N", "Z5_MREQ_N", "Z5_BUSAK_N", "Z5_M1_N"], "Console")
    z5 = {p.GetNetname() for p in pcb.FindFootprintByReference("U1B").Pads() if p.GetNetname().startswith("Z5_")}
    data = {f"Z5_D{i}" for i in range(8)}
    pullups = {n: sorted(x for x in on_net(n) if x.startswith("R")) for n in z5}
    stray = {n: sorted(on_net(n)) for n in z5 if len(on_net(n)) != (3 if n in data else 2) or {x.split(".")[0] for x in on_net(n) - set(pullups[n])} - {"U1B", "U17", "U18", "U19", "U20"}}
    check(len(z5) == 30 and not stray, f"Console: the Z80's {len(z5)} output and data lines go to a bus switch and nowhere else but their pull-ups ({stray if stray else 'OK'})")
    # On its way up to the Z80 a high gets through U19 only to about 2 V, and Zilog asks for 2.2 V: each data line needs its own pull-up
    weak = {}
    for n in sorted(data):
        refs = [x.split(".")[0] for x in pullups[n]]
        if len(refs) != 1 or set(pad_net_map(pcb, refs[0]).values()) != {n, "+3V3"} or pcb.FindFootprintByReference(refs[0]).GetValue() != "3.3k":
            weak[n] = refs
    check(not weak, f"Console R77..R84: a 3.3 k pull-up to +3V3 on each of the Z80's eight data lines ({weak if weak else 'OK'})")
    check(all(pcb.FindFootprintByReference(r).GetValue() == "1.8k" for r in ("R9", "R36", "R11")), "Console R9/R36/R11: 1.8 k (1.8 mA through the two push buttons, C&K asks for 1 mA; memory chip select close to its supply)")
    r40 = pad_net_map(pcb, "R40")
    check(pad_net_map(pcb, "U21") == {"1": "GND", "2": "Z80_CLK_SRC", "3": "GND", "4": "Z80_CLK_DRV", "5": "+5V_VBUS"}
          and set(r40.values()) == {"Z80_CLK_DRV", "Z80_CLK"} and on_net("Z80_CLK") == {"U1B.6", next(f"R40.{k}" for k, n in r40.items() if n == "Z80_CLK")},
          "Console U21 (SN74AHCT1G125) + R40 lift the Z80 clock to the full 5 V it needs")
    verify_chip_caps(pcb, {"U17.20": "+3V3", "U18.20": "+3V3", "U19.20": "+3V3", "U20.20": "+3V3", "U21.5": "+5V_VBUS", "U8.5": "+3V3", "U9.5": "+3V3"}, 5.0, "Console")
    verify_chip_caps(pcb, {"U1B.11": "+5V_VBUS"}, 7.0, "Console Z80 socket")  # its own leads inside a 40-pin package are longer than this
    check(on_net("Z80_NMI_N") == {"U1B.17", "U10.7", "R72.2"} and on_net("CPU_NMIB") == {"U1A.6", "U2.23", "R3.2"}
          and set(pad_net_map(pcb, "R72").values()) == {"Z80_NMI_N", "+3V3"},
          "Console: the Z80 has its own NMI line, so it cannot catch an NMI meant for the 65C02")

    drills_ok = all(
        abs(pcbnew.ToMM(p.GetDrillSize().x) - 0.95) < 0.01
        for ref in ("U1A", "U1B")
        for p in pcb.FindFootprintByReference(ref).Pads()
    )
    check(drills_ok, "Console U1A/U1B DIP-40 socket PTH drills widened to 0.95mm")

    u8 = pad_net_map(pcb, "U8")
    u9 = pad_net_map(pcb, "U9")
    check(u8 == {"1": "Z80_RD_N", "2": "BUS_RW_N", "3": "GND", "4": "Z80_NO_RW", "5": "+3V3"}
          and u9 == {"1": "Z80_MREQ_N", "2": "Z80_NO_RW", "3": "GND", "4": "Z80_MREQ_QUAL_N", "5": "+3V3"},
          "Console U8/U9 (SN74LVC1G08/32) hardware Z80 /RFSH filter verified")

    # Console U2 (RP2350B) <-> firmware header ALL 48 GPIOs parity!
    fw_hdr = os.path.join(FW, "rp2350_console", "include", "jes_board_rev04.h")
    fw_defs = parse_c_defines(fw_hdr)
    console_gpios = {}
    for i in range(8):
        console_gpios[fw_defs["JES_PIN_CPU_D_BASE"] + i] = f"CPU_D{i}"
    console_gpios[fw_defs["JES_PIN_PSRAM_CS_N"]] = "PSRAM_CS_N"
    console_gpios[fw_defs["JES_PIN_CPU_PHI2"]]   = "CPU_PHI2_SRC"
    console_gpios[fw_defs["JES_PIN_BUS_RW_N"]]   = "BUS_RW_N"
    console_gpios[fw_defs["JES_PIN_CPU_SYNC"]]   = "CPU_SYNC"
    for i, net in enumerate(["HSTX_CKN", "HSTX_CKP", "HSTX_D0N", "HSTX_D0P", "HSTX_D1N", "HSTX_D1P", "HSTX_D2N", "HSTX_D2P"]):
        console_gpios[fw_defs["JES_PIN_HSTX_BASE"] + i] = net
    console_gpios[fw_defs["JES_PIN_USB_HOST_DP"]]     = "USB_HOST_DP"
    console_gpios[fw_defs["JES_PIN_USB_HOST_DM"]]     = "USB_HOST_DM"
    console_gpios[fw_defs["JES_PIN_CPU_IRQB"]]        = "CPU_IRQB"
    console_gpios[fw_defs["JES_PIN_CPU_NMIB"]]        = "CPU_NMIB"
    console_gpios[fw_defs["JES_PIN_Z80_CLK"]]         = "Z80_CLK_SRC"
    console_gpios[fw_defs["JES_PIN_EXP_CS_N"]]        = "EXP_CS_N"
    console_gpios[fw_defs["JES_PIN_SPI1_SCK"]]        = "IPC_SPI_SCK"
    console_gpios[fw_defs["JES_PIN_SPI1_MOSI"]]       = "IPC_SPI_MOSI"
    console_gpios[fw_defs["JES_PIN_SPI1_MISO"]]       = "IPC_SPI_MISO"
    console_gpios[fw_defs["JES_PIN_ESP_CS_N"]]        = "IPC_SPI_CSN"
    console_gpios[fw_defs["JES_PIN_Z80_MREQ_QUAL_N"]] = "Z80_MREQ_QUAL_N"
    console_gpios[fw_defs["JES_PIN_Z80_IORQ_N"]]      = "Z80_IORQ_N"
    for i in range(16):
        console_gpios[fw_defs["JES_PIN_CPU_A_BASE"] + i] = f"CPU_A{i}"
    verify_rp2350_gpio_parity(pcb, "U2", console_gpios, "Console U2 <-> jes_board_rev04.h 48-GPIO parity")

    verify_switches(pcb, {"SW1": "RP_RUN", "SW2": "BT_PAIR_BTN_N", "SW3": "BOOTSEL_BTN_N"}, "Console")
    verify_leds_and_blue_mosfets(
        pcb,
        ["D1", "D3", "D5"],
        [
            ("D2", "R37", "Q1", "R68", "BT_LED_DRV", "BT_LED_K", "BT_LED_A"),
            ("D4", "R49", "Q2", "R67", "LED_Z80_DRV", "LED_Z80_K", "LED_Z80_A"),
        ],
        "Console",
    )
    verify_copper_dfm_and_fab(
        pcb, "U2",
        {"GND", "VBUS_RAW", "+5V_VBUS", "+5V_ACC", "+3V3", "+1V1", "VREG_LX", "VREG_AVDD", "BUCK_SW"},
        os.path.join(HW, "jes_phase0.dsn"), fab_dir, "jes_phase0", "Console",
    )


def verify_nes_dock():
    print("\n=== 2. JES-DN72 NES 72-Pin Cart Dock Rev 0.6 ===")
    bdir = os.path.join(HW, "cart_dock_nes")
    fab_dir = os.path.join(bdir, "fab", "pcbway")
    pcb = pcbnew.LoadBoard(os.path.join(bdir, "jes_nes_cart_dock.kicad_pcb"))
    verify_bom_and_footprints(pcb, os.path.join(fab_dir, "jes_nes_cart_dock_pcbway_bom.csv"), "NES Dock")
    verify_common_rp2350b(pcb, "U4", "L1", "R19", "C24", "NES Dock")
    verify_rp2350b_supply(pcb, "U4", "L1", "NES Dock")
    verify_qspi_soic8(pcb, "U5", "QSPI_SS_N", "W25Q128JVSIQ 16MB Flash", "NES Dock")
    verify_crystal_circuit(pcb, "Y1", "R7", "C13", "C14", "NES Dock")
    verify_ap2171(pcb, "U2", "+5V_CART", "CART_FAULT_N", "CART_PWR_EN", "+5V_VBUS", "NES Dock")
    verify_usblc6(pcb, "U3", "USB_DM_CONN", "USB_DP_CONN", "+5V_VBUS", "NES Dock")
    verify_usbc_port(pcb, "J_USB", "+5V_VBUS", "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN",
                     "R1", "R2", "GND", "R3", "R4", "USB_DM", "USB_DP", 53.10, "NES Dock")

    c1_val = pcb.FindFootprintByReference("C1").GetValue()
    c4_val = pcb.FindFootprintByReference("C4").GetValue()
    check(c1_val == "4.7uF" and c4_val == "4.7uF", f"NES Dock C1={c1_val} + C4={c4_val} directly on the USB 5 V (9.4uF)")
    # 47uF more sits behind 0.2 ohm. USB asks devices to stay under 10uF at plug-in; hubs and computers cope with this much,
    # and without it a cable plugged in live sends the 5 V to 9 V
    verify_surge_filter(pcb, "R23", "C34", "J_USB", "NES Dock")

    u1 = pad_net_map(pcb, "U1")
    check(u1 == {"1": "+5V_VBUS", "2": "GND", "3": "+5V_VBUS", "4": "NC", "5": "+3V3"},
          "NES Dock U1 (AP2112K-3.3 SOT-23-5) 1=VIN,2=GND,3=EN,4=NC,5=VOUT OK")

    j = pad_net_map(pcb, "J_NES")
    p1x, p1y = pad_pos_mm(pcb, "J_NES", "1")
    p36x, p36y = pad_pos_mm(pcb, "J_NES", "36")
    p37x, p37y = pad_pos_mm(pcb, "J_NES", "37")
    p72x, p72y = pad_pos_mm(pcb, "J_NES", "72")
    check(j["1"] == "GND" and j["36"] == "+5V_CART" and j["37"] == "NES_CLK" and j["72"] == "GND"
          and p1x > p36x and p1y > p37y and abs(p1x - p37x) < 0.01 and abs(p36x - p72x) < 0.01,
          "NES Dock J_NES 72-pin orientation (Pin 1=GND right-front, Pin 36=+5V left-front, Pin 37 behind 1, Pin 72=GND behind 36)")

    # Verify RN1..RN3 470R 4x0603 series fault-current protection between U4 and U8..U11!
    rn_pairs = set()
    for rref in ("RN1", "RN2", "RN3"):
        rm = pad_net_map(pcb, rref)
        for pa, pb in [("1", "8"), ("2", "7"), ("3", "6"), ("4", "5")]:
            rn_pairs.add(frozenset((rm[pa], rm[pb])))
    expected_rn = {frozenset((f"MCU_LBUS{i}", f"LBUS{i}")) for i in range(8)} | {
        frozenset(("MCU_LCLK_CHR_L", "LCLK_CHR_L")),
        frozenset(("MCU_LCLK_CHR_H", "LCLK_CHR_H")),
        frozenset(("MCU_LCLK_PRG_L", "LCLK_PRG_L")),
        frozenset(("MCU_LCLK_PRG_H", "LCLK_PRG_H")),
    }
    check(rn_pairs == expected_rn, "NES Dock RN1..RN3 (3x YC164-JR-07470RL 470R) series fault protection on all 12 LBUS0..7 & LCLK lines")

    verify_8t245_full(pcb, "U6", "+3V3",
                      ["MCU_CHR_RD_N", "MCU_CHR_WR_N", "MCU_CIC_CLK", "LATCH_OE_N_3V",
                       "MCU_PRG_CE_N", "MCU_PRG_RW", "MCU_M2", "MCU_NES_CLK"],
                      ["NES_CHR_RD_N_R", "NES_CHR_WR_N_R", "NES_CIC_CLK_R", "LATCH_OE_N_R",
                       "NES_PRG_CE_N_R", "NES_PRG_RW_R", "NES_M2_R", "NES_CLK_R"], "NES Dock")
    verify_8t245_full(pcb, "U7", "CHR_DIR",
                      [f"MCU_CHR_D{i}" for i in range(8)],
                      [f"NES_CHR_D{i}_R" for i in range(8)], "NES Dock")
    verify_8t245_full(pcb, "U12", "PRG_DIR",
                      [f"MCU_PRG_D{i}" for i in range(8)],
                      [f"NES_PRG_D{i}_R" for i in range(8)], "NES Dock")
    verify_8t245_full(pcb, "U13", "GND",
                      ["MCU_IRQ_N", "MCU_CIRAM_A10", "MCU_CIRAM_CE_N", "MCU_CIC_MB", "NC", "NC", "NC", "NC"],
                      ["NES_IRQ_N", "NES_CIRAM_A10", "NES_CIRAM_CE_N", "NES_CIC_MB_R", "GND", "GND", "GND", "GND"], "NES Dock")
    check(set(pad_net_map(pcb, "R22").values()) == {"NES_CIC_MB", "NES_CIC_MB_R"} and pad_net_map(pcb, "R14") == {"1": "NES_CIC_MB", "2": "GND"},
          "NES Dock R22 (1k) between the cartridge's lockout pin and U13")
    check(set(pad_net_map(pcb, "R21").values()) == {"+5V_CART", "GND"} and pcb.FindFootprintByReference("R21").GetValue() == "1k",
          "NES Dock R21 (1k) drains +5V_CART when U2 is off")
    verify_lv8t574_full(pcb, "U8", "LCLK_CHR_L", [f"NES_CHR_A{i}_R" for i in range(8)], "NES Dock")
    verify_lv8t574_full(pcb, "U9", "LCLK_CHR_H",
                        ["NES_CHR_A8_R", "NES_CHR_A9_R", "NES_CHR_A10_R", "NES_CHR_A11_R",
                         "NES_CHR_A12_R", "NES_CHR_A13_R", "NES_CHR_NA13_R", "NES_CIC_RST_R"], "NES Dock")
    verify_lv8t574_full(pcb, "U10", "LCLK_PRG_L", [f"NES_PRG_A{i}_R" for i in range(8)], "NES Dock")
    verify_lv8t574_full(pcb, "U11", "LCLK_PRG_H",
                        ["NES_PRG_A8_R", "NES_PRG_A9_R", "NES_PRG_A10_R", "NES_PRG_A11_R",
                         "NES_PRG_A12_R", "NES_PRG_A13_R", "NES_PRG_A14_R", "NES_CIC_PAK_R"], "NES Dock")
    verify_slot_resistors(pcb, "J_NES", ["U6", "U7", "U8", "U9", "U10", "U11", "U12"],
                          {f"NES_CHR_A{i}" for i in range(14)} | {f"NES_PRG_A{i}" for i in range(15)}
                          | {f"NES_{b}_D{i}" for b in ("CHR", "PRG") for i in range(8)}
                          | {"NES_CHR_NA13", "NES_CIC_RST", "NES_CIC_PAK", "NES_CIC_CLK", "NES_CHR_RD_N", "NES_CHR_WR_N",
                             "NES_PRG_CE_N", "NES_PRG_RW", "NES_M2", "NES_CLK", "LATCH_OE_N"}, "NES Dock")
    verify_slot_pullups(pcb, {**{f"NES_{b}_D{i}": "4x4.7k" for b in ("CHR", "PRG") for i in range(8)},
                              "NES_CIRAM_A10": "4.7k", "NES_CIRAM_CE_N": "4.7k", "NES_IRQ_N": "4.7k"}, "NES Dock")
    verify_button_current(pcb, "NES Dock")
    check(all(pad_net_map(pcb, u)["1"] == "LATCH_OE_N" for u in ("U8", "U9", "U10", "U11"))
          and pins_on_net(pcb, "LATCH_OE_N") == {"U8.1", "U9.1", "U10.1", "U11.1", "R12.1", "RN11.5"}
          and set(pad_net_map(pcb, "R12").values()) == {"LATCH_OE_N", "+5V_CART"},
          "NES Dock latches stay off until the main chip turns them on (R12 to +5V_CART)")
    verify_chip_caps(pcb, {**{f"U{u}.1": "+3V3" for u in (6, 7, 12, 13)}, **{f"U{u}.{p}": "+5V_CART" for u in (6, 7, 12, 13) for p in (23, 24)},
                           **{f"U{u}.20": "+5V_CART" for u in (8, 9, 10, 11)}, "U3.5": "+5V_VBUS"}, 4.5, "NES Dock")

    dh = parse_c_defines(os.path.join(FW, "cart_dock", "include", "dock_hw.h"))
    nes_gpios = {}
    for i in range(8):
        nes_gpios[dh["NES_PIN_CHR_D_BASE"] + i] = f"MCU_CHR_D{i}"
        nes_gpios[dh["NES_PIN_LBUS_BASE"] + i]  = f"MCU_LBUS{i}"
        nes_gpios[dh["NES_PIN_PRG_D_BASE"] + i] = f"MCU_PRG_D{i}"
    nes_gpios.update({
        dh["NES_PIN_CHR_RD_N"]:     "MCU_CHR_RD_N",
        dh["NES_PIN_CHR_WR_N"]:     "MCU_CHR_WR_N",
        dh["NES_PIN_CIC_CLK"]:      "MCU_CIC_CLK",
        dh["NES_PIN_LATCH_OE_N"]:   "LATCH_OE_N_3V",
        dh["NES_PIN_PRG_CE_N"]:     "MCU_PRG_CE_N",
        dh["NES_PIN_PRG_RW"]:       "MCU_PRG_RW",
        dh["NES_PIN_M2"]:           "MCU_M2",
        dh["NES_PIN_CLK"]:          "MCU_NES_CLK",
        dh["NES_PIN_LCLK_CHR_L"]:   "MCU_LCLK_CHR_L",
        dh["NES_PIN_LCLK_CHR_H"]:   "MCU_LCLK_CHR_H",
        dh["NES_PIN_LCLK_PRG_L"]:   "MCU_LCLK_PRG_L",
        dh["NES_PIN_LCLK_PRG_H"]:   "MCU_LCLK_PRG_H",
        dh["NES_PIN_CHR_DIR"]:      "CHR_DIR",
        dh["NES_PIN_PRG_DIR"]:      "PRG_DIR",
        dh["NES_PIN_CART_OE_N"]:    "CART_OE_N",
        dh["NES_PIN_CART_PWR_EN"]:  "CART_PWR_EN",
        dh["NES_PIN_CART_FAULT_N"]: "CART_FAULT_N",
        dh["NES_PIN_IRQ_N"]:        "MCU_IRQ_N",
        dh["NES_PIN_CIRAM_A10"]:    "MCU_CIRAM_A10",
        dh["NES_PIN_CIRAM_CE_N"]:   "MCU_CIRAM_CE_N",
        dh["NES_PIN_CIC_MB"]:       "MCU_CIC_MB",
        dh["NES_PIN_BTN_ACTION_N"]: "BTN_ACTION_N",
        dh["NES_PIN_LED_ACT"]:      "LED_ACT_DRV",
        dh["NES_PIN_LED_ERR"]:      "LED_ERR_DRV",
    })
    verify_rp2350_gpio_parity(pcb, "U4", nes_gpios, "NES Dock U4 <-> dock_hw.h 48-GPIO parity")
    verify_switches(pcb, {"SW1": "BOOTSEL_BTN_N", "SW2": "BTN_ACTION_N"}, "NES Dock")
    nes_bom_rows = {
        r.strip(): row["Mfg Part #"].strip()
        for row in csv.DictReader(open(os.path.join(fab_dir, "jes_nes_cart_dock_pcbway_bom.csv")))
        for r in row["Designator"].split(",") if r.strip()
    }
    check(nes_bom_rows.get("SW2") == "KSC221J LFS",
          f"NES Dock SW2 BOM MPN is low-profile 3.5mm C&K KSC221J LFS (got '{nes_bom_rows.get('SW2')}')")
    verify_under_cartridge_rim(pcb, "J_NES", 106.0, 17.0, "NES Dock")
    verify_leds_and_blue_mosfets(
        pcb, ["D1", "D3"],
        [("D2", "R16", "Q1", "R20", "LED_ACT_DRV", "LED_ACT_K", "LED_ACT_A")],
        "NES Dock",
    )
    verify_copper_dfm_and_fab(
        pcb, "U4",
        {"GND", "+5V_VBUS", "+5V_CART", "+3V3", "+1V1", "VREG_LX", "VREG_AVDD"},
        os.path.join(bdir, "jes_nes_cart_dock.dsn"), fab_dir, "jes_nes_cart_dock", "NES Dock",
    )


def verify_sms_dock():
    print("\n=== 3. JES-DS50 SMS 50-Pin Cart Dock Rev 0.6 ===")
    bdir = os.path.join(HW, "cart_dock_sms")
    fab_dir = os.path.join(bdir, "fab", "pcbway")
    pcb = pcbnew.LoadBoard(os.path.join(bdir, "jes_sms_cart_dock.kicad_pcb"))
    verify_bom_and_footprints(pcb, os.path.join(fab_dir, "jes_sms_cart_dock_pcbway_bom.csv"), "SMS Dock")
    verify_common_rp2350b(pcb, "U4", "L1", "R20", "C23", "SMS Dock")
    verify_rp2350b_supply(pcb, "U4", "L1", "SMS Dock")
    verify_qspi_soic8(pcb, "U5", "QSPI_SS_N", "W25Q128JVSIQ 16MB Flash", "SMS Dock")
    verify_crystal_circuit(pcb, "Y1", "R7", "C13", "C14", "SMS Dock")
    verify_ap2171(pcb, "U2", "+5V_CART", "CART_FAULT_N", "CART_PWR_EN", "+5V_VBUS", "SMS Dock")
    check(set(pad_net_map(pcb, "R22").values()) == {"+5V_CART", "GND"} and pcb.FindFootprintByReference("R22").GetValue() == "1k",
          "SMS Dock R22 (1k) drains +5V_CART when U2 is off")
    verify_usblc6(pcb, "U3", "USB_DM_CONN", "USB_DP_CONN", "+5V_VBUS", "SMS Dock")
    verify_usbc_port(pcb, "J_USB", "+5V_VBUS", "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN",
                     "R1", "R2", "GND", "R3", "R4", "USB_DM", "USB_DP", 53.10, "SMS Dock")

    c1_val = pcb.FindFootprintByReference("C1").GetValue()
    c4_val = pcb.FindFootprintByReference("C4").GetValue()
    check(c1_val == "4.7uF" and c4_val == "4.7uF", f"SMS Dock C1={c1_val} + C4={c4_val} directly on the USB 5 V (9.4uF)")
    # 47uF more sits behind 0.2 ohm. USB asks devices to stay under 10uF at plug-in; hubs and computers cope with this much,
    # and without it a cable plugged in live sends the 5 V to 9 V
    verify_surge_filter(pcb, "R23", "C33", "J_USB", "SMS Dock")

    u1 = pad_net_map(pcb, "U1")
    check(u1 == {"1": "+5V_VBUS", "2": "GND", "3": "+5V_VBUS", "4": "NC", "5": "+3V3"},
          "SMS Dock U1 (AP2112K-3.3 SOT-23-5) 1=VIN,2=GND,3=EN,4=NC,5=VOUT OK")

    # CRITICAL [J01-CRIT-HW1]: Authentic SMS Right->Left Chirality (front label facing user:
    # Pin 1 (+5V) rear-RIGHT @ X=130.480, Pin 2 (/WR) front-RIGHT @ X=130.480,
    # Pin 49 (/MC-F) rear-LEFT @ X=69.520, Pin 50 (/NMI) front-LEFT @ X=69.520 -> p1x > p49x & p2x > p50x & p1y < p2y!)
    j = pad_net_map(pcb, "J_SMS")
    p1x, p1y = pad_pos_mm(pcb, "J_SMS", "1")
    p2x, p2y = pad_pos_mm(pcb, "J_SMS", "2")
    p49x, p49y = pad_pos_mm(pcb, "J_SMS", "49")
    p50x, p50y = pad_pos_mm(pcb, "J_SMS", "50")
    check(j["1"] == "+5V_CART" and j["2"] == "SMS_WR_N" and j["19"] == "GND" and j["20"] == "GND"
          and j["21"] == "GND" and j["35"] == "+5V_CART" and j["49"] == "SMS_MCF_N" and j["50"] == "SMS_NMI_N"
          and p1x > p49x and p2x > p50x and p1y < p2y and abs(p1x - p2x) < 0.01 and abs(p49x - p50x) < 0.01
          and abs(p1x - 130.48) < 0.02 and abs(p49x - 69.52) < 0.02,
          f"SMS Dock J_SMS (Sullins EBC25DCWN) authentic Right->Left chirality: Pin1=({p1x:.3f},{p1y:.3f}) Pin2=({p2x:.3f},{p2y:.3f}) RIGHT, Pin49=({p49x:.3f},{p49y:.3f}) Pin50=({p50x:.3f},{p50y:.3f}) LEFT")

    verify_8t245_full(pcb, "U6", "GND",
                      ["MCU_CONT", "MCU_WAIT_N", "MCU_INT_N", "MCU_NMI_N", "NC", "NC", "NC", "NC"],
                      ["SMS_CONT", "SMS_WAIT_N", "SMS_INT_N", "SMS_NMI_N", "GND", "GND", "GND", "GND"], "SMS Dock")
    verify_8t245_full(pcb, "U7", "+3V3",
                      ["MCU_CLK", "MCU_IORQ_N", "MCU_M1_N", "MCU_RFSH_N", "GND", "GND", "GND", "GND"],
                      ["SMS_CLK_R", "SMS_IORQ_N_R", "SMS_M1_N_R", "SMS_RFSH_N_R", "NC", "NC", "NC", "NC"], "SMS Dock")
    verify_8t245_full(pcb, "U8", "+3V3",
                      [f"MCU_A{i}" for i in range(8)],
                      [f"SMS_A{i}_R" for i in range(8)], "SMS Dock")
    verify_8t245_full(pcb, "U9", "SMS_DIR",
                      [f"MCU_D{i}" for i in range(8)],
                      [f"SMS_D{i}_R" for i in range(8)], "SMS Dock")
    verify_8t245_full(pcb, "U10", "+3V3",
                      [f"MCU_A{8 + i}" for i in range(8)],
                      [f"SMS_A{8 + i}_R" for i in range(8)], "SMS Dock")
    verify_8t245_full(pcb, "U11", "+3V3",
                      ["MCU_WR_N", "MCU_RD_N", "MCU_MREQ_N", "MCU_CE_N",
                       "MCU_M07_N", "MCU_M8B_N", "MCU_MCF_N", "MCU_RST_N"],
                      ["SMS_WR_N_R", "SMS_RD_N_R", "SMS_MREQ_N_R", "SMS_CE_N_R",
                       "SMS_M07_N_R", "SMS_M8B_N_R", "SMS_MCF_N_R", "SMS_RST_N_R"], "SMS Dock")
    verify_slot_resistors(pcb, "J_SMS", ["U7", "U8", "U9", "U10", "U11"],
                          {f"SMS_A{i}" for i in range(16)} | {f"SMS_D{i}" for i in range(8)}
                          | {"SMS_CLK", "SMS_IORQ_N", "SMS_M1_N", "SMS_RFSH_N", "SMS_WR_N", "SMS_RD_N", "SMS_MREQ_N",
                             "SMS_CE_N", "SMS_M07_N", "SMS_M8B_N", "SMS_MCF_N", "SMS_RST_N"}, "SMS Dock")
    verify_slot_pullups(pcb, {**{f"SMS_D{i}": "4x4.7k" for i in range(8)},
                              **{n: "10k" for n in ("SMS_CONT", "SMS_WAIT_N", "SMS_INT_N", "SMS_NMI_N")}}, "SMS Dock")
    verify_button_current(pcb, "SMS Dock")
    verify_chip_caps(pcb, {**{f"U{u}.1": "+3V3" for u in range(6, 12)}, **{f"U{u}.{p}": "+5V_CART" for u in range(6, 12) for p in (23, 24)}, "U3.5": "+5V_VBUS"}, 4.5, "SMS Dock")

    dh = parse_c_defines(os.path.join(FW, "cart_dock", "include", "dock_hw.h"))
    sms_gpios = {
        dh["SMS_PIN_CONT"]:         "MCU_CONT",
        dh["SMS_PIN_WAIT_N"]:       "MCU_WAIT_N",
        dh["SMS_PIN_INT_N"]:        "MCU_INT_N",
        dh["SMS_PIN_NMI_N"]:        "MCU_NMI_N",
        dh["SMS_PIN_CLK"]:          "MCU_CLK",
        dh["SMS_PIN_IORQ_N"]:       "MCU_IORQ_N",
        dh["SMS_PIN_M1_N"]:         "MCU_M1_N",
        dh["SMS_PIN_RFSH_N"]:       "MCU_RFSH_N",
        dh["SMS_PIN_DATA_DIR"]:     "SMS_DIR",
        dh["SMS_PIN_CART_OE_N"]:    "CART_OE_N",
        dh["SMS_PIN_CART_PWR_EN"]:  "CART_PWR_EN",
        dh["SMS_PIN_CART_FAULT_N"]: "CART_FAULT_N",
        dh["SMS_PIN_BTN_ACTION_N"]: "BTN_ACTION_N",
        dh["SMS_PIN_LED_ACT"]:      "LED_ACT_DRV",
        dh["SMS_PIN_LED_ERR"]:      "LED_ERR_DRV",
        dh["SMS_PIN_WR_N"]:         "MCU_WR_N",
        dh["SMS_PIN_RD_N"]:         "MCU_RD_N",
        dh["SMS_PIN_MREQ_N"]:       "MCU_MREQ_N",
        dh["SMS_PIN_CE_N"]:         "MCU_CE_N",
        dh["SMS_PIN_M07_N"]:        "MCU_M07_N",
        dh["SMS_PIN_M8B_N"]:        "MCU_M8B_N",
        dh["SMS_PIN_MCF_N"]:        "MCU_MCF_N",
        dh["SMS_PIN_RST_N"]:        "MCU_RST_N",
    }
    for i in range(8):
        sms_gpios[dh["SMS_PIN_A_LO_BASE"] + i] = f"MCU_A{i}"
        sms_gpios[dh["SMS_PIN_D_BASE"] + i]    = f"MCU_D{i}"
        sms_gpios[dh["SMS_PIN_A_HI_BASE"] + i] = f"MCU_A{8 + i}"
    verify_rp2350_gpio_parity(pcb, "U4", sms_gpios, "SMS Dock U4 <-> dock_hw.h 47-GPIO parity")

    verify_switches(pcb, {"SW1": "BOOTSEL_BTN_N", "SW2": "BTN_ACTION_N"}, "SMS Dock")
    sms_bom_rows = {
        r.strip(): row["Mfg Part #"].strip()
        for row in csv.DictReader(open(os.path.join(fab_dir, "jes_sms_cart_dock_pcbway_bom.csv")))
        for r in row["Designator"].split(",") if r.strip()
    }
    check(sms_bom_rows.get("J_SMS") == "EBC25DCWN" and sms_bom_rows.get("SW2") == "KSC221J LFS",
          f"SMS Dock BOM MPNs: J_SMS=Sullins EBC25DCWN (.200\" row, 3.18mm tail) & SW2=C&K KSC221J LFS (3.5mm) (got J_SMS='{sms_bom_rows.get('J_SMS')}', SW2='{sms_bom_rows.get('SW2')}')")
    verify_leds_and_blue_mosfets(
        pcb, ["D1", "D3"],
        [("D2", "R16", "Q1", "R21", "LED_ACT_DRV", "LED_ACT_K", "LED_ACT_A")],
        "SMS Dock",
    )
    verify_copper_dfm_and_fab(
        pcb, "U4",
        {"GND", "+5V_VBUS", "+5V_CART", "+3V3", "+1V1", "VREG_LX", "VREG_AVDD"},
        os.path.join(bdir, "jes_sms_cart_dock.dsn"), fab_dir, "jes_sms_cart_dock", "SMS Dock",
    )


def main() -> int:
    verify_console()
    verify_nes_dock()
    verify_sms_dock()
    print()
    if FAILURES:
        print(f"HARDWARE IC & DFM AUDIT FAILED ({len(FAILURES)} failure(s), {PASS_COUNT} passed):")
        for f in FAILURES:
            print(f"  - {f}")
        return 1
    print(f"ALL {PASS_COUNT} HARDWARE IC, CONNECTOR, BOM-MPN, COPPER/PLANE/DFM, PCBWAY-FILE, AND FIRMWARE-GPIO CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
