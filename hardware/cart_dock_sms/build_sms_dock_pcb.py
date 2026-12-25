#!/usr/bin/env python3
"""
Programmatic KiCad 10 PCB Generator + Specctra DSN/SES Freerouting Pipeline
for the JES SMS 50-Pin USB-C Cartridge Reader Dock (`JES-DS50` Rev 0.6).

Board: 110 mm x 66 mm, 4-layer (F.Cu / solid In1.Cu GND / solid In2.Cu +3V3 / B.Cu)
Single-sided Top-Only SMD for PCBWay Turnkey PCBA + 1 Hand-Soldered 50-Pin 2.54mm Vertical SMS Slot
(Sullins EBC25DCWN .200"/5.08mm row spacing, 15.49mm height, 3.18mm PC dip-solder tail, authentic Right->Left Odd-Rear / Even-Front chirality).

Modes:
  --stage prepare   Build clean placed board + locked power/clock/SMPS copper + sanitized .dsn
  --stage finalize  Import Freerouting .ses, pour solid 4-layer GND/+3V3 planes, save .kicad_pcb + PCBWay CSVs
"""

import argparse
import csv
import json
import math
import os
import re
import sys
import pcbnew
import wx

wx.DisableAsserts()
_WX_APP = wx.App(False)

FP_DIR = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints"
OUT_DIR = os.path.dirname(os.path.abspath(__file__))
HW_DIR = os.path.dirname(OUT_DIR)
CUSTOM_PRETTY_DIR = os.path.join(HW_DIR, "JES_Custom.pretty")
sys.path.insert(0, HW_DIR)
from bom_helper import alternates, one_line_per_part
from rp2350_core import RP2350Core, L1_NOTE, pour as pour_rp2350_core, skip_centre_pad
FAB_DIR = os.path.join(OUT_DIR, "fab", "pcbway")
# Project-relative so the board opens on any machine (KiCad expands ${KIPRJMOD})
MODEL_3D = "${KIPRJMOD}/../3dmodels/SMS_50Pin_Slot_2.54mm.wrl"

# Board envelope: 110 mm x 66 mm (matches 108.5mm US/EU Master System cartridge width)
BX0, BY0 = 45.0, 50.0
BW, BH = 110.0, 66.0
BX1, BY1 = BX0 + BW, BY0 + BH
CORNER_R = 3.0

POWER_NETS = [
    "GND", "+3V3", "+5V_VBUS", "+5V_CART", "+1V1", "VREG_LX", "VREG_AVDD",
]


def mm(val: float) -> int:
    return pcbnew.FromMM(float(val))


def to_mm(val: int) -> float:
    return pcbnew.ToMM(int(val))


def pt(x_mm: float, y_mm: float) -> pcbnew.VECTOR2I:
    return pcbnew.VECTOR2I(mm(x_mm), mm(y_mm))


class SMSCartDockBuilder:
    def __init__(self):
        self.board = pcbnew.BOARD()
        self.nets = {}
        self.footprints = {}
        self.bom_meta = {}
        self._configure_board()

    def _configure_board(self):
        b = self.board
        b.SetCopperLayerCount(4)
        b.SetLayerName(pcbnew.F_Cu, "F.Cu")
        b.SetLayerName(pcbnew.In1_Cu, "In1.Cu")
        b.SetLayerName(pcbnew.In2_Cu, "In2.Cu")
        b.SetLayerName(pcbnew.B_Cu, "B.Cu")
        b.SetLayerType(pcbnew.F_Cu, pcbnew.LT_SIGNAL)
        b.SetLayerType(pcbnew.In1_Cu, pcbnew.LT_POWER)
        b.SetLayerType(pcbnew.In2_Cu, pcbnew.LT_POWER)
        b.SetLayerType(pcbnew.B_Cu, pcbnew.LT_SIGNAL)

        ds = b.GetDesignSettings()
        # Synchronize Gerber/Drill AuxOrigin with CPL lower-left corner (0, 0)
        ds.SetAuxOrigin(pt(BX0, BY1))
        ds.SetGridOrigin(pt(BX0, BY1))

        ds.m_TrackMinWidth = mm(0.15)
        ds.m_MinClearance = mm(0.15)
        ds.m_ViasMinSize = mm(0.45)
        ds.m_ViasMinDrill = mm(0.20)
        ds.m_MinThroughDrill = mm(0.20)
        ds.m_HoleClearance = mm(0.18)
        ds.m_HoleToHoleMin = mm(0.20)
        ds.m_CopperEdgeClearance = mm(0.30)

        nc = ds.m_NetSettings.GetDefaultNetclass()
        nc.SetClearance(mm(0.15))
        nc.SetTrackWidth(mm(0.16))
        nc.SetViaDiameter(mm(0.50))
        nc.SetViaDrill(mm(0.25))

        tb = b.GetTitleBlock()
        tb.SetTitle("JES SMS 50-Pin USB-C Cartridge Reader Dock (JES-DS50)")
        tb.SetCompany("Joki Entertainment Systems / https://tinycomputers.io/")
        tb.SetRevision("v0.6")
        tb.SetDate("2026-12-25")

        all_nets = [
            "GND", "+3V3", "+5V_VBUS", "+5V_CART", "+1V1", "VREG_LX", "VREG_AVDD",
            "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN", "USB_DP", "USB_DM",
            "XIN", "XOUT_R", "XOUT",
            "QSPI_SCLK", "QSPI_SD0", "QSPI_SD1", "QSPI_SD2", "QSPI_SD3",
            "QSPI_SS_N", "BOOTSEL_BTN_N", "RP_RUN", "SWCLK", "SWDIO",
            "CART_PWR_EN", "CART_FAULT_N", "CART_OE_N", "SMS_DIR",
            "BTN_ACTION_N",
            "PWR_LED_A", "LED_ACT_DRV", "LED_ACT_K", "LED_ACT_A", "LED_ERR_DRV", "LED_ERR_A",
            # RP2350B 3.3V-side buses (1-to-1 zero-latch mapping)
            *[f"MCU_A{i}" for i in range(16)],
            *[f"MCU_D{i}" for i in range(8)],
            "MCU_WR_N", "MCU_RD_N", "MCU_MREQ_N", "MCU_CE_N",
            "MCU_M07_N", "MCU_M8B_N", "MCU_MCF_N", "MCU_RST_N",
            "MCU_CLK", "MCU_IORQ_N", "MCU_M1_N", "MCU_RFSH_N",
            "MCU_CONT", "MCU_WAIT_N", "MCU_INT_N", "MCU_NMI_N",
            # 5V Sega Master System Cartridge-side buses
            *[f"SMS_A{i}" for i in range(16)],
            *[f"SMS_D{i}" for i in range(8)],
            "SMS_WR_N", "SMS_RD_N", "SMS_MREQ_N", "SMS_CE_N",
            "SMS_M07_N", "SMS_M8B_N", "SMS_MCF_N", "SMS_RST_N",
            "SMS_CLK", "SMS_IORQ_N", "SMS_M1_N", "SMS_RFSH_N",
            "SMS_CONT", "SMS_WAIT_N", "SMS_INT_N", "SMS_NMI_N",
            # Chip side of the 68 ohm series resistors
            *[f"SMS_A{i}_R" for i in range(16)],
            *[f"SMS_D{i}_R" for i in range(8)],
            *[f"SMS_{n}_R" for n in ("WR_N", "RD_N", "MREQ_N", "CE_N", "M07_N", "M8B_N", "MCF_N", "RST_N", "CLK", "IORQ_N", "M1_N", "RFSH_N")],
            "VBUS_DAMP",
        ]
        for name in all_nets:
            ni = pcbnew.NETINFO_ITEM(b, name)
            b.Add(ni)
            self.nets[name] = ni

    def add_outline(self):
        b = self.board
        r = CORNER_R
        segs = [
            ((BX0 + r, BY0), (BX1 - r, BY0)),
            ((BX1, BY0 + r), (BX1, BY1 - r)),
            ((BX1 - r, BY1), (BX0 + r, BY1)),
            ((BX0, BY1 - r), (BX0, BY0 + r)),
        ]
        for (x1, y1), (x2, y2) in segs:
            s = pcbnew.PCB_SHAPE(b)
            s.SetShape(pcbnew.SHAPE_T_SEGMENT)
            s.SetLayer(pcbnew.Edge_Cuts)
            s.SetWidth(mm(0.15))
            s.SetStart(pt(x1, y1))
            s.SetEnd(pt(x2, y2))
            b.Add(s)

        corners = [
            (BX0 + r, BY0 + r, 180, 270),
            (BX1 - r, BY0 + r, 270, 360),
            (BX1 - r, BY1 - r, 0, 90),
            (BX0 + r, BY1 - r, 90, 180),
        ]
        for cx, cy, a0, a1 in corners:
            am = 0.5 * (a0 + a1)
            s = pcbnew.PCB_SHAPE(b)
            s.SetShape(pcbnew.SHAPE_T_ARC)
            s.SetLayer(pcbnew.Edge_Cuts)
            s.SetWidth(mm(0.15))
            s.SetArcGeometry(
                pt(cx + r * math.cos(math.radians(a0)), cy + r * math.sin(math.radians(a0))),
                pt(cx + r * math.cos(math.radians(am)), cy + r * math.sin(math.radians(am))),
                pt(cx + r * math.cos(math.radians(a1)), cy + r * math.sin(math.radians(a1))),
            )
            b.Add(s)

    def _clip_edge_silkscreen(self, fp: pcbnew.FOOTPRINT, margin: float = 0.25):
        """Trim or remove any footprint F.Silkscreen lines protruding past Edge.Cuts."""
        xmin, xmax = BX0 + margin, BX1 - margin
        ymin, ymax = BY0 + margin, BY1 - margin
        for gi in list(fp.GraphicalItems()):
            if gi.GetLayer() != pcbnew.F_SilkS or not isinstance(gi, pcbnew.PCB_SHAPE):
                continue
            if gi.GetShape() != pcbnew.SHAPE_T_SEGMENT:
                continue
            sx, sy = to_mm(gi.GetStart().x), to_mm(gi.GetStart().y)
            ex, ey = to_mm(gi.GetEnd().x), to_mm(gi.GetEnd().y)
            if (sy < ymin and ey < ymin) or (sy > ymax and ey > ymax) or (sx < xmin and ex < xmin) or (sx > xmax and ex > xmax):
                fp.Remove(gi)
            elif sy < ymin or ey < ymin:
                if abs(ex - sx) < 1e-4:
                    gi.SetStart(pt(sx, max(sy, ymin)))
                    gi.SetEnd(pt(ex, max(ey, ymin)))
                else:
                    fp.Remove(gi)

    def place_fp(
        self,
        ref: str,
        value: str,
        lib: str,
        fp_name: str,
        x: float,
        y: float,
        rot: float = 0.0,
        dnp: bool = False,
        mfg: str = "",
        mpn: str = "",
        desc: str = "",
        hide_val: bool = True,
        hide_ref: bool = False,
        ref_offset=None,
    ):
        lib_dir = CUSTOM_PRETTY_DIR if lib == "JES_Custom" else os.path.join(FP_DIR, f"{lib}.pretty")
        fp = pcbnew.FootprintLoad(lib_dir, fp_name)
        if fp is None:
            raise RuntimeError(f"Missing footprint {lib}:{fp_name}")
        fp.SetReference(ref)
        fp.SetValue(value)
        fp.SetPosition(pt(x, y))
        fp.SetOrientationDegrees(rot)

        if hide_val:
            fp.Value().SetVisible(False)
        if hide_ref:
            fp.Reference().SetVisible(False)
        else:
            fp.Reference().SetTextSize(pcbnew.VECTOR2I(mm(0.80), mm(0.80)))
            fp.Reference().SetTextThickness(mm(0.15))
            fp.Reference().SetKeepUpright(True)
            if ref_offset is not None:
                fp.Reference().SetTextAngleDegrees(0.0)
                fp.Reference().SetPosition(pt(x + ref_offset[0], y + ref_offset[1]))

        if dnp:
            fp.SetDNP(True)
            fp.SetExcludedFromPosFiles(True)

        self._clip_edge_silkscreen(fp)
        self.board.Add(fp)
        self.footprints[ref] = fp
        self.bom_meta[ref] = {
            "ref": ref,
            "value": value,
            "footprint": f"{lib}:{fp_name}",
            "mfg": mfg,
            "mpn": mpn,
            "desc": desc or value,
            "dnp": dnp,
            "x": x,
            "y": y,
            "rot": rot,
        }
        return fp

    def add_sms_50pin_slot(self, ref: str, cx: float, cy: float):
        """
        Custom parametric footprint for standard 50-pin 2.54mm (0.100") US/EU Sega Master System
        vertical card-edge connector (Sullins EBC25DCWN: 5.08mm/.200" row spacing, 15.49mm/.610" height,
        3.18mm/.125" PC dip-solder tail, 0.76mm min PTH drill -> fits 1.00mm drills cleanly).
        Row spacing: 5.08mm (0.200").
        Authentic SMS label-forward chirality (verified against sanni/cartreader, barbeque, reidrac):
          - Top/Rear row (y=-2.54mm): Odd pins 1, 3, ..., 49 counting RIGHT->LEFT (Pin 1 = +5V RIGHT at X=130.480!)
          - Bottom/Front row (y=+2.54mm): Even pins 2, 4, ..., 50 counting RIGHT->LEFT (Pin 2 = /WR RIGHT at X=130.480!)
          - Pin 49 (/MC-F) & Pin 50 (/NMI) on far LEFT (X=69.520)!
        """
        fp = pcbnew.FOOTPRINT(self.board)
        fp.SetFPID(pcbnew.LIB_ID("JES_Custom", "SMS_50Pin_Slot_P2.54mm_Vertical"))
        fp.SetReference(ref)
        fp.SetValue("SMS_50PIN_2.54MM")
        fp.SetDNP(True)
        fp.SetExcludedFromPosFiles(True)
        fp.Value().SetVisible(False)
        fp.Reference().SetTextSize(pcbnew.VECTOR2I(mm(0.90), mm(0.90)))
        fp.Reference().SetTextThickness(mm(0.15))
        fp.Reference().SetPosition(pt(-39.0, 0.0))

        fab_ref = pcbnew.PCB_TEXT(fp)
        fab_ref.SetLayer(pcbnew.F_Fab)
        fab_ref.SetText("${REFERENCE}")
        fab_ref.SetPosition(pt(0.0, 0.0))
        fab_ref.SetTextSize(pcbnew.VECTOR2I(mm(1.20), mm(1.20)))
        fab_ref.SetTextThickness(mm(0.18))
        fp.Add(fab_ref)

        pitch = 2.54
        half_span = 0.5 * 24 * pitch  # 30.48 mm
        row_half = 2.54  # 5.08 mm between rows

        for i in range(25):
            # Pins 1/2 are RIGHTMOST (+30.48), Pins 49/50 are LEFTMOST (-30.48) with front label facing user!
            dx = +half_span - i * pitch
            odd_pin = str(2 * i + 1)
            even_pin = str(2 * i + 2)
            for pnum, dy in [(odd_pin, -row_half), (even_pin, +row_half)]:
                pad = pcbnew.PAD(fp)
                pad.SetNumber(pnum)
                pad.SetAttribute(pcbnew.PAD_ATTRIB_PTH)
                pad.SetShape(pcbnew.PAD_SHAPE_RECT if pnum in ("1", "2") else pcbnew.PAD_SHAPE_CIRCLE)
                pad.SetSize(pcbnew.VECTOR2I(mm(1.65), mm(1.65)))
                pad.SetDrillSize(pcbnew.VECTOR2I(mm(1.00), mm(1.00)))
                pad.SetLayerSet(pad.PTHMask())
                pad.SetPosition(pt(dx, dy))
                fp.Add(pad)

        def add_rect(layer, hw, hh, width=0.15):
            pts = [(-hw, -hh), (hw, -hh), (hw, hh), (-hw, hh)]
            for k in range(4):
                s = pcbnew.PCB_SHAPE(fp)
                s.SetShape(pcbnew.SHAPE_T_SEGMENT)
                s.SetLayer(layer)
                s.SetWidth(mm(width))
                x1, y1 = pts[k]
                x2, y2 = pts[(k + 1) % 4]
                s.SetStart(pt(x1, y1))
                s.SetEnd(pt(x2, y2))
                fp.Add(s)

        add_rect(pcbnew.F_SilkS, 35.6, 4.8, 0.16)
        add_rect(pcbnew.F_Fab, 35.5, 4.7, 0.12)
        add_rect(pcbnew.F_CrtYd, 36.2, 5.2, 0.05)

        m3d = pcbnew.FP_3DMODEL()
        m3d.m_Filename = MODEL_3D
        m3d.m_Scale = pcbnew.VECTOR3D(1.0, 1.0, 1.0)
        m3d.m_Offset = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        m3d.m_Rotation = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        m3d.m_Show = True
        fp.Models().push_back(m3d)

        # Save footprint to hardware/JES_Custom.pretty + write project fp-lib-table so KiCad DRC finds JES_Custom
        os.makedirs(CUSTOM_PRETTY_DIR, exist_ok=True)
        fp.SetReference("REF**")
        pcbnew.PCB_IO_KICAD_SEXPR().FootprintSave(CUSTOM_PRETTY_DIR, fp)
        fp.SetReference(ref)
        fp.Reference().SetTextSize(pcbnew.VECTOR2I(mm(0.90), mm(0.90)))
        fp.Reference().SetTextThickness(mm(0.15))
        fp.Reference().SetPosition(pt(-39.0, 0.0))
        with open(os.path.join(OUT_DIR, "fp-lib-table"), "w") as f:
            f.write(
                "(fp_lib_table\n"
                "  (version 7)\n"
                '  (lib (name "JES_Custom")(type "KiCad")(uri "${KIPRJMOD}/../JES_Custom.pretty")(options "")(descr "JES Custom Cartridge Connectors"))\n'
                ")\n"
            )

        fp.SetPosition(pt(cx, cy))
        self.board.Add(fp)
        self.footprints[ref] = fp
        self.bom_meta[ref] = {
            "ref": ref,
            "value": "SMS_50PIN_2.54MM",
            "footprint": "JES_Custom:SMS_50Pin_Slot_P2.54mm_Vertical",
            "mfg": "Sullins Connector Solutions",
            "mpn": "EBC25DCWN",
            "desc": "50-Pin (2x25) 2.54mm Pitch x 5.08mm Row Vertical Card-Edge Slot PC Dip-Solder 3.18mm Tail (Sega Master System, USER SOLDER)",
            "dnp": True,
            "x": cx,
            "y": cy,
            "rot": 0.0,
        }
        return fp

    def bind(self, ref: str, pad_map: dict):
        fp = self.footprints[ref]
        matched = set()
        for pad in fp.Pads():
            pnum = pad.GetNumber()
            if pnum in pad_map:
                net_name = pad_map[pnum]
                matched.add(pnum)
                if net_name and net_name != "NC":
                    pad.SetNet(self.nets[net_name])
        missing = set(pad_map.keys()) - matched
        if missing:
            raise RuntimeError(f"{ref} missing pads: {missing}")

    def add_track(self, x1, y1, x2, y2, layer, net_name, width=0.16, locked=True):
        if abs(x1 - x2) < 1e-4 and abs(y1 - y2) < 1e-4:
            return
        t = pcbnew.PCB_TRACK(self.board)
        t.SetStart(pt(x1, y1))
        t.SetEnd(pt(x2, y2))
        t.SetLayer(layer)
        t.SetWidth(mm(width))
        t.SetNet(self.nets[net_name])
        t.SetLocked(locked)
        self.board.Add(t)

    def add_chain(self, pts_list, layer, net_name, width=0.16, locked=True):
        for (x1, y1), (x2, y2) in zip(pts_list, pts_list[1:]):
            self.add_track(x1, y1, x2, y2, layer, net_name, width=width, locked=locked)

    def add_via(self, x, y, net_name, size=0.50, drill=0.25, locked=True):
        v = pcbnew.PCB_VIA(self.board)
        v.SetPosition(pt(x, y))
        v.SetWidth(mm(size))
        v.SetDrill(mm(drill))
        v.SetViaType(pcbnew.VIATYPE_THROUGH)
        v.SetNet(self.nets[net_name])
        v.SetLocked(locked)
        self.board.Add(v)

    def pad_xy(self, ref: str, pnum: str):
        p = self.footprints[ref].FindPadByNumber(pnum).GetPosition()
        return to_mm(p.x), to_mm(p.y)

    def series_array(self, ref: str, chip: str, x: float, y: float, nets: list):
        """
        Four 68 ohm resistors between a slot driver and the cartridge. The driver pin carries the net name plus _R.
        These drivers are far stronger and faster than the consoles old cartridges were made for. Without the
        resistors the lines overshoot to 9 V and ring back above a ROM's low level.
        nets: the four cartridge nets from left to right.
        """
        self.place_fp(ref, "4x68R", "Resistor_SMD", "R_Array_Convex_4x0603", x, y, -90, mfg="Yageo", mpn="YC164-JR-0768RL", desc="RES ARRAY 4X68R 5% 1206 CONVEX, SLOT SERIES", ref_offset=(0, 2.15))
        self.bind(ref, {str(4 - i): n + "_R" for i, n in enumerate(nets)} | {str(5 + i): n for i, n in enumerate(nets)})
        self.slot_arrays.append((ref, chip))

    def pullup_array(self, ref: str, x: float, y: float, nets: list, label: float = 2.15):
        """
        Four 4.7k pull-ups to +5V_CART on lines the cartridge itself drives. An old ROM only promises 2.4 V for a high,
        and the 5 V side of the SN74LXC8T245 may ask for up to 3.3 V. The pull-ups go off together with the cartridge.
        nets: the four cartridge nets from left to right.
        """
        self.place_fp(ref, "4x4.7k", "Resistor_SMD", "R_Array_Convex_4x0603", x, y, -90, mfg="Yageo", mpn="YC164-JR-074K7L", desc="RES ARRAY 4X4.7K 5% 1206 CONVEX, SLOT PULL-UPS", ref_offset=(0, label))
        self.bind(ref, {str(4 - i): "+5V_CART" for i in range(4)} | {str(5 + i): n for i, n in enumerate(nets)})

    def chip_cap(self, ref: str, x: float, y: float, rot: float, net: str):
        """100 nF at one supply pin of a slot chip."""
        self.place_fp(ref, "100nF", "Capacitor_SMD", "C_0603_1608Metric", x, y, rot, mfg="Samsung", mpn="CL10B104KB8NNNC", desc=f"CAP CER 100NF 50V X7R 0603 ({net})", hide_ref=True)
        self.bind(ref, {"1": net, "2": "GND"})

    def route_slot_drivers(self):
        """Lock the short tracks from the slot drivers to their 68 ohm resistors."""
        for ref, chip in self.slot_arrays:
            for pin in "1234":
                pad = self.footprints[ref].FindPadByNumber(pin)
                src = [p for p in self.footprints[chip].Pads() if p.GetNetname() == pad.GetNetname()]
                assert len(src) == 1, (ref, chip, pin, pad.GetNetname())
                (cx, cy), (ax, ay) = [(to_mm(p.GetPosition().x), to_mm(p.GetPosition().y)) for p in (src[0], pad)]
                self.add_chain([(cx, cy), (cx, cy + 0.95), (ax, ay - 0.60), (ax, ay)], pcbnew.F_Cu, pad.GetNetname(), width=0.20, locked=True)

    def route_supply_cap(self, cap: str, chip: str, pins: list, out: tuple, gnd: tuple):
        """Lock supply pin -> capacitor -> via, and the capacitor's own ground via. out and gnd: via offsets from the two pads."""
        cx, cy = self.pad_xy(cap, "1")
        net = self.footprints[cap].FindPadByNumber("1").GetNetname()
        pts = [self.pad_xy(chip, p) for p in pins] + [(cx, cy)]
        self.add_chain(pts, pcbnew.F_Cu, net, width=0.35, locked=True)
        self.add_track(cx, cy, cx + out[0], cy + out[1], pcbnew.F_Cu, net, width=0.50, locked=True)
        self.add_via(cx + out[0], cy + out[1], net, size=0.60, drill=0.30, locked=True)
        gx, gy = self.pad_xy(cap, "2")
        self.add_track(gx, gy, gx + gnd[0], gy + gnd[1], pcbnew.F_Cu, "GND", width=0.50, locked=True)
        self.add_via(gx + gnd[0], gy + gnd[1], "GND", size=0.60, drill=0.30, locked=True)

    def populate_components(self):
        self.slot_arrays = []
        # 1. Mechanical M3 Corner Mounting Holes
        for ref, mx, my in [
            ("H1", 49.8, 54.8), ("H2", 150.2, 54.8),
            ("H3", 49.8, 111.2), ("H4", 150.2, 111.2),
        ]:
            self.place_fp(ref, "M3", "MountingHole", "MountingHole_3.2mm_M3_Pad", mx, my, dnp=True, hide_ref=True)
            self.bind(ref, {"1": "GND"})

        # 2. Rear-Edge USB-C Receptacle (J_USB) shifted +0.50mm rearward to exact 3.10mm datasheet edge (Y = 53.10)
        self.place_fp(
            "J_USB", "USB_C_DOCK", "Connector_USB", "USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal",
            100.0, 53.1, 180.0,
            mfg="GCT", mpn="USB4105-GF-A",
            desc="USB Type-C 16-Pin USB 2.0 Top-Mount SMD Receptacle",
            ref_offset=(-8.2, 1.3),
        )
        self.bind("J_USB", {
            "A1": "GND", "B1": "GND", "A12": "GND", "B12": "GND", "SH": "GND",
            "A4": "+5V_VBUS", "B4": "+5V_VBUS", "A9": "+5V_VBUS", "B9": "+5V_VBUS",
            "A5": "USB_CC1", "B5": "USB_CC2",
            "A6": "USB_DP_CONN", "B6": "USB_DP_CONN",
            "A7": "USB_DM_CONN", "B7": "USB_DM_CONN",
            "A8": "NC", "B8": "NC",
        })
        self.place_fp("R1", "5.1k", "Resistor_SMD", "R_0603_1608Metric", 92.6, 58.0, 0, mfg="Yageo", mpn="RC0603FR-075K1L", desc="RES 5.1K 1% 0603 USB-C CC1", ref_offset=(0, 1.4))
        self.bind("R1", {"1": "GND", "2": "USB_CC1"})
        self.place_fp("R2", "5.1k", "Resistor_SMD", "R_0603_1608Metric", 107.4, 58.0, 0, mfg="Yageo", mpn="RC0603FR-075K1L", desc="RES 5.1K 1% 0603 USB-C CC2", ref_offset=(0, 1.4))
        self.bind("R2", {"1": "USB_CC2", "2": "GND"})

        self.place_fp("U3", "USBLC6-2SC6", "Package_TO_SOT_SMD", "SOT-23-6", 100.0, 60.5, 0, mfg="STMicroelectronics", mpn="USBLC6-2SC6", desc="USB 2.0 Low-Cap ESD Protection SOT-23-6", ref_offset=(-3.4, 0))
        # The two protection channels are identical. D+ takes 1/6 and D- takes 3/4 so the pair reaches U4 without crossing.
        self.bind("U3", {
            "1": "USB_DP_CONN", "2": "GND", "3": "USB_DM_CONN",
            "4": "USB_DM_CONN", "5": "+5V_VBUS", "6": "USB_DP_CONN",
        })
        self.place_fp("C39", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 104.0, 59.05, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603 (USB ESD)", hide_ref=True)
        self.bind("C39", {"1": "+5V_VBUS", "2": "GND"})

        # 3. 3.3V LDO (U1: AP2112K-3.3) on Rear-Left; C1+C4 = 9.4uF, plus 47uF behind 0.2 ohm (R23/C33)
        self.place_fp("U1", "AP2112K-3.3", "Package_TO_SOT_SMD", "SOT-23-5", 83.0, 56.0, 0, mfg="Diodes Incorporated", mpn="AP2112K-3.3TRG1", desc="3.3V 600mA Low-Dropout Regulator SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U1", {"1": "+5V_VBUS", "2": "GND", "3": "+5V_VBUS", "4": "NC", "5": "+3V3"})
        self.place_fp("C1", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 83.0, 60.2, 0, mfg="Murata", mpn="GRM188R61C475KE11D", desc="CAP CER 4.7UF 16V X5R 0603 VBUS IN", ref_offset=(0, 1.4))
        self.bind("C1", {"1": "+5V_VBUS", "2": "GND"})
        self.place_fp("C2", "10uF", "Capacitor_SMD", "C_0805_2012Metric", 77.0, 56.0, 90, mfg="Samsung", mpn="CL21A106KAYNNNE", desc="CAP CER 10UF 25V X5R 0805", ref_offset=(-2.2, 0))
        self.bind("C2", {"1": "+3V3", "2": "GND"})
        self.place_fp("C3", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 77.0, 60.5, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, 1.4))
        self.bind("C3", {"1": "+3V3", "2": "GND"})

        # 4. Smart 5V 1A Cartridge Power Switch (U2: AP2171WG-7) on Rear-Right (C4 = 4.7uF)
        self.place_fp("U2", "AP2171WG-7", "Package_TO_SOT_SMD", "SOT-23-5", 119.5, 56.5, 0, mfg="Diodes Incorporated", mpn="AP2171WG-7", desc="5V 1A Current-Limited Cartridge Power Switch SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U2", {"1": "+5V_CART", "2": "GND", "3": "CART_FAULT_N", "4": "CART_PWR_EN", "5": "+5V_VBUS"})
        self.place_fp("C4", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 113.8, 56.5, 90, mfg="Murata", mpn="GRM188R61C475KE11D", desc="CAP CER 4.7UF 16V X5R 0603 VBUS SW IN", ref_offset=(1.9, 0))
        self.bind("C4", {"1": "+5V_VBUS", "2": "GND"})
        # Plugging in a live USB cable makes 5 V ring towards 10 V: cable inductance against C1 and C4. R23 and C33 soak that up,
        # so U1 and U2 stay below their 6.5 V limit. R23 must stay a 1206 metal strip: it takes up to 19 A for a few microseconds.
        self.place_fp("R23", "0.2R", "Resistor_SMD", "R_1206_3216Metric", 109.0, 55.2, 180, mfg="Vishay Dale", mpn="WSL1206R2000FEA", desc="RES 0.2R 1% 0.25W 1206 METAL STRIP, USB SURGE", ref_offset=(0, 1.62))
        self.bind("R23", {"1": "+5V_VBUS", "2": "VBUS_DAMP"})
        self.place_fp("C33", "47uF", "Capacitor_SMD", "C_1206_3216Metric", 109.0, 52.55, 0, mfg="Murata", mpn="GRM31CR61A476KE15L", desc="CAP CER 47UF 10V X5R 1206 USB SURGE", ref_offset=(4.9, 0))
        self.bind("C33", {"1": "VBUS_DAMP", "2": "GND"})
        self.place_fp("C5", "22uF", "Capacitor_SMD", "C_0805_2012Metric", 125.5, 56.5, 90, mfg="Murata", mpn="GRM21BR61C226ME44L", desc="CAP CER 22UF 16V X5R 0805 +5V_CART", ref_offset=(2.2, 0))
        self.bind("C5", {"1": "+5V_CART", "2": "GND"})
        self.place_fp("C6", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 131.5, 56.5, 90, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(2.2, 0))
        self.bind("C6", {"1": "+5V_CART", "2": "GND"})
        # U2 leaves its output floating when it is off. R22 drains +5V_CART so the slot is dead soon after READ/EJECT.
        self.place_fp("R22", "1k", "Resistor_SMD", "R_0603_1608Metric", 136.0, 56.45, 90, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 +5V_CART DISCHARGE", ref_offset=(1.9, 0))
        self.bind("R22", {"1": "+5V_CART", "2": "GND"})
        self.place_fp("R5", "10k", "Resistor_SMD", "R_0603_1608Metric", 119.5, 61.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 CART_PWR_EN PD", ref_offset=(0, 1.4))
        self.bind("R5", {"1": "CART_PWR_EN", "2": "GND"})
        self.place_fp("R6", "10k", "Resistor_SMD", "R_0603_1608Metric", 126.0, 61.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 CART_FAULT_N PU", ref_offset=(0, 1.4))
        self.bind("R6", {"1": "CART_FAULT_N", "2": "+3V3"})

        # 5. Rear-Left BOOTSEL Tactile Button + QSPI Flash (U5: W25Q128JVSIQ)
        self.place_fp("SW1", "BOOTSEL", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 62.5, 56.8, 0, mfg="C&K", mpn="KSC621J LFS", desc="Tactile Switch SPST-NO SMD 6.2x6.2mm BOOTSEL", ref_offset=(0, 4.7))
        self.bind("SW1", {"1": "BOOTSEL_BTN_N", "2": "GND"})
        self.place_fp("R11", "1k", "Resistor_SMD", "R_0603_1608Metric", 70.0, 56.8, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 BOOTSEL", ref_offset=(0, -1.4))
        self.bind("R11", {"1": "QSPI_SS_N", "2": "BOOTSEL_BTN_N"})

        self.place_fp("U5", "W25Q128JVSIQ", "Package_SO", "SOIC-8_5.3x5.3mm_P1.27mm", 80.5, 70.5, 0.0, mfg="Winbond", mpn="W25Q128JVSIQ", desc="128Mbit (16MB) 3.3V Quad-SPI NOR Flash SOIC-8 208mil", ref_offset=(0.0, -3.7))
        self.bind("U5", {
            "1": "QSPI_SS_N", "2": "QSPI_SD1", "3": "QSPI_SD2", "4": "GND",
            "5": "QSPI_SD0", "6": "QSPI_SCLK", "7": "QSPI_SD3", "8": "+3V3",
        })
        self.place_fp("C10", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 80.5, 65.2, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -1.4))
        self.bind("C10", {"1": "+3V3", "2": "GND"})
        self.place_fp("R10", "10k", "Resistor_SMD", "R_0603_1608Metric", 74.0, 70.5, 90, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 QSPI_SS PU", ref_offset=(-2.4, 0))
        self.bind("R10", {"1": "QSPI_SS_N", "2": "+3V3"})

        # 6. U4: Raspberry Pi RP2350B (QFN-80 at 0 deg: 1-to-1 zero-latch SMS bus!)
        u4_fp = self.place_fp(
            "U4", "RP2350B", "Package_DFN_QFN", "QFN-80-1EP_10x10mm_P0.4mm_EP3.4x3.4mm",
            100.0, 72.5, 0.0,
            mfg="Raspberry Pi", mpn="SC1510-A4",
            desc="RP2350B Dual Cortex-M33 / Hazard3 48-GPIO MCU QFN-80",
            ref_offset=(-5.6, -5.8),
        )
        u4_fp.Models().clear()
        u4_3d = pcbnew.FP_3DMODEL()
        u4_3d.m_Filename = "${KICAD10_3DMODEL_DIR}/Package_DFN_QFN.3dshapes/ArtInChip_QFN-88-1EP_10x10mm_P0.4mm_EP6.74x6.74mm.step"
        u4_3d.m_Scale = pcbnew.VECTOR3D(1.0, 1.0, 1.0)
        u4_3d.m_Offset = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        u4_3d.m_Rotation = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        u4_3d.m_Show = True
        u4_fp.Models().push_back(u4_3d)

        self.bind("U4", {
            # GPIO4..7 (SMS_AUX: CLK, IORQ_N, M1_N, RFSH_N)
            "1": "MCU_CLK", "2": "MCU_IORQ_N", "3": "MCU_M1_N", "4": "MCU_RFSH_N",
            "5": "+3V3",
            # GPIO8..15 (SMS_A0..7 PIO byte)
            "6": "MCU_A0", "7": "MCU_A1", "8": "MCU_A2", "9": "MCU_A3",
            "10": "+1V1",
            "11": "MCU_A4", "12": "MCU_A5", "13": "MCU_A6", "14": "MCU_A7",
            "15": "+3V3",
            # GPIO16..23 (SMS_D0..7 Bidir PIO byte)
            "16": "MCU_D0", "17": "MCU_D1", "18": "MCU_D2", "19": "MCU_D3",
            "20": "MCU_D4", "21": "MCU_D5", "22": "MCU_D6", "23": "MCU_D7",
            "24": "+3V3",
            # GPIO24..27 (Bus Dir, OE, Power Switch)
            "25": "SMS_DIR", "26": "CART_OE_N", "27": "CART_PWR_EN", "28": "CART_FAULT_N",
            "29": "+3V3",
            "30": "XIN", "31": "XOUT_R", "32": "+1V1",
            "33": "SWCLK", "34": "SWDIO", "35": "RP_RUN",
            # GPIO28..31 (UI Button & LEDs) + GPIO32 (A8)
            "36": "BTN_ACTION_N", "37": "LED_ACT_DRV", "38": "LED_ERR_DRV", "39": "NC", "40": "MCU_A8",
            "41": "+3V3",
            # GPIO33..39 (SMS_A9..15 completing A8..15 PIO byte)
            "42": "MCU_A9", "43": "MCU_A10", "44": "MCU_A11", "45": "MCU_A12",
            "46": "MCU_A13", "47": "MCU_A14", "48": "MCU_A15",
            # GPIO40..47 (SMS_CTL: WR, RD, MREQ, CE, M0-7, M8-B, MC-F, RESET)
            "49": "MCU_WR_N", "50": "+3V3", "51": "+1V1",
            "52": "MCU_RD_N", "53": "MCU_MREQ_N", "54": "MCU_CE_N", "55": "MCU_M07_N",
            "56": "MCU_M8B_N", "57": "MCU_MCF_N", "58": "MCU_RST_N",
            "59": "+3V3", "60": "+3V3",
            "61": "VREG_AVDD", "62": "GND", "63": "VREG_LX", "64": "+3V3", "65": "+1V1",
            "66": "USB_DM", "67": "USB_DP", "68": "+3V3", "69": "+3V3",
            "70": "QSPI_SD3", "71": "QSPI_SCLK", "72": "QSPI_SD0", "73": "QSPI_SD2",
            "74": "QSPI_SD1", "75": "QSPI_SS_N", "76": "+3V3",
            # GPIO0..3 (SMS Sense Inputs: CONT, WAIT_N, INT_N, NMI_N)
            "77": "MCU_CONT", "78": "MCU_WAIT_N", "79": "MCU_INT_N", "80": "MCU_NMI_N",
            "81": "GND",
        })

        # Regulator, supply-pin capacitors, crystal and USB series resistors: shared layout in rp2350_core.py
        self.core = RP2350Core(self, "U4", {
            "L": "L1", "COUT": "C7", "CIN": "C8", "CFILT": "C23", "RFILT": "R20",
            "C5": "C9", "C10": "C11", "C15": "C24", "C24": "C25", "C29": "C26", "C32": "C27",
            "C41": "C12", "C50": "C28", "C51": "C29", "C60": "C30", "C69": "C31", "C76": "C32",
            "Y": "Y1", "RX": "R7", "CXI": "C13", "CXO": "C14",
            "RDM": "R3", "RDP": "R4",
        })
        self.core.place(ref_text={"L": (3.0, -10.4), "Y": (1.7, 11.65)})
        # Debug port for the RP2350B: matches the 3-pin 0.1 inch cable of a Raspberry Pi Debug Probe (user-soldered, optional)
        self.place_fp(
            "J_SWD", "SWD_1x03", "Connector_PinHeader_2.54mm", "PinHeader_1x03_P2.54mm_Vertical",
            112.5, 61.46, 0.0, dnp=True,
            mfg="Harwin", mpn="M20-9990346",
            desc="Optional 1x3 2.54mm RP2350B SWD Debug Header (USER SOLDER / DNP)",
            ref_offset=(0.0, -2.5),
        )
        self.bind("J_SWD", {"1": "SWCLK", "2": "GND", "3": "SWDIO"})
        self.place_fp("R8", "10k", "Resistor_SMD", "R_0603_1608Metric", 112.4, 78.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 RP_RUN PU", ref_offset=(0, -1.4))
        self.bind("R8", {"1": "RP_RUN", "2": "+3V3"})
        self.place_fp("R9", "10k", "Resistor_SMD", "R_0603_1608Metric", 119.5, 78.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 CART_OE_N PU", ref_offset=(0, -1.4))
        self.bind("R9", {"1": "CART_OE_N", "2": "+3V3"})

        # 7. Six Identical SN74LXC8T245PW Level Shifters (Y = 85.2, rot=-90 deg: 3.3V TOP, 5V CART BOTTOM!)
        self.place_fp("U6", "SN74LXC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 59.0, 85.2, -90.0, mfg="Texas Instruments", mpn="SN74LXC8T245PWR", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (SENSE IN)", ref_offset=(0, -4.6))
        self.bind("U6", {
            "1": "+3V3", "2": "GND",
            "3": "MCU_CONT", "4": "MCU_WAIT_N", "5": "MCU_INT_N", "6": "MCU_NMI_N",
            "7": "NC", "8": "NC", "9": "NC", "10": "NC",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "GND", "15": "GND", "16": "GND", "17": "GND",
            "18": "SMS_NMI_N", "19": "SMS_INT_N", "20": "SMS_WAIT_N", "21": "SMS_CONT",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        self.place_fp("U7", "SN74LXC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 75.4, 85.2, -90.0, mfg="Texas Instruments", mpn="SN74LXC8T245PWR", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (AUX OUT)", ref_offset=(0, -4.6))
        self.bind("U7", {
            "1": "+3V3", "2": "+3V3",
            "3": "MCU_CLK", "4": "MCU_IORQ_N", "5": "MCU_M1_N", "6": "MCU_RFSH_N",
            "7": "GND", "8": "GND", "9": "GND", "10": "GND",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "NC", "15": "NC", "16": "NC", "17": "NC",
            "18": "SMS_RFSH_N_R", "19": "SMS_M1_N_R", "20": "SMS_IORQ_N_R", "21": "SMS_CLK_R",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        self.place_fp("U8", "SN74LXC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 91.8, 85.2, -90.0, mfg="Texas Instruments", mpn="SN74LXC8T245PWR", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (SMS_A_LO)", ref_offset=(0, -4.6))
        self.bind("U8", {
            "1": "+3V3", "2": "+3V3",
            "3": "MCU_A0", "4": "MCU_A1", "5": "MCU_A2", "6": "MCU_A3",
            "7": "MCU_A4", "8": "MCU_A5", "9": "MCU_A6", "10": "MCU_A7",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "SMS_A7_R", "15": "SMS_A6_R", "16": "SMS_A5_R", "17": "SMS_A4_R",
            "18": "SMS_A3_R", "19": "SMS_A2_R", "20": "SMS_A1_R", "21": "SMS_A0_R",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        self.place_fp("U9", "SN74LXC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 108.2, 85.2, -90.0, mfg="Texas Instruments", mpn="SN74LXC8T245PWR", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (SMS_D)", ref_offset=(0, -4.6))
        self.bind("U9", {
            "1": "+3V3", "2": "SMS_DIR",
            "3": "MCU_D0", "4": "MCU_D1", "5": "MCU_D2", "6": "MCU_D3",
            "7": "MCU_D4", "8": "MCU_D5", "9": "MCU_D6", "10": "MCU_D7",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "SMS_D7_R", "15": "SMS_D6_R", "16": "SMS_D5_R", "17": "SMS_D4_R",
            "18": "SMS_D3_R", "19": "SMS_D2_R", "20": "SMS_D1_R", "21": "SMS_D0_R",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        self.place_fp("U10", "SN74LXC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 124.6, 85.2, -90.0, mfg="Texas Instruments", mpn="SN74LXC8T245PWR", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (SMS_A_HI)", ref_offset=(0, -4.6))
        self.bind("U10", {
            "1": "+3V3", "2": "+3V3",
            "3": "MCU_A8", "4": "MCU_A9", "5": "MCU_A10", "6": "MCU_A11",
            "7": "MCU_A12", "8": "MCU_A13", "9": "MCU_A14", "10": "MCU_A15",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "SMS_A15_R", "15": "SMS_A14_R", "16": "SMS_A13_R", "17": "SMS_A12_R",
            "18": "SMS_A11_R", "19": "SMS_A10_R", "20": "SMS_A9_R", "21": "SMS_A8_R",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        self.place_fp("U11", "SN74LXC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 141.0, 85.2, -90.0, mfg="Texas Instruments", mpn="SN74LXC8T245PWR", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (SMS_CTL)", ref_offset=(0, -4.6))
        self.bind("U11", {
            "1": "+3V3", "2": "+3V3",
            "3": "MCU_WR_N", "4": "MCU_RD_N", "5": "MCU_MREQ_N", "6": "MCU_CE_N",
            "7": "MCU_M07_N", "8": "MCU_M8B_N", "9": "MCU_MCF_N", "10": "MCU_RST_N",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "SMS_RST_N_R", "15": "SMS_MCF_N_R", "16": "SMS_M8B_N_R", "17": "SMS_M07_N_R",
            "18": "SMS_CE_N_R", "19": "SMS_MREQ_N_R", "20": "SMS_RD_N_R", "21": "SMS_WR_N_R",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        # 68 ohm in every line that drives the cartridge
        for ref, chip, x, nets in [
            ("RN1", "U7", 76.05, ("SMS_RFSH_N", "SMS_M1_N", "SMS_IORQ_N", "SMS_CLK")),
            ("RN2", "U8", 89.30, ("SMS_A7", "SMS_A6", "SMS_A5", "SMS_A4")),
            ("RN3", "U8", 93.00, ("SMS_A3", "SMS_A2", "SMS_A1", "SMS_A0")),
            ("RN4", "U9", 105.70, ("SMS_D7", "SMS_D6", "SMS_D5", "SMS_D4")),
            ("RN5", "U9", 109.40, ("SMS_D3", "SMS_D2", "SMS_D1", "SMS_D0")),
            ("RN6", "U10", 122.10, ("SMS_A15", "SMS_A14", "SMS_A13", "SMS_A12")),
            ("RN7", "U10", 125.80, ("SMS_A11", "SMS_A10", "SMS_A9", "SMS_A8")),
            ("RN8", "U11", 138.50, ("SMS_RST_N", "SMS_MCF_N", "SMS_M8B_N", "SMS_M07_N")),
            ("RN9", "U11", 142.20, ("SMS_CE_N", "SMS_MREQ_N", "SMS_RD_N", "SMS_WR_N")),
        ]:
            self.series_array(ref, chip, x, 91.4, nets)

        # Pull-ups on the data lines. The other lines the cartridge drives have R12, R13, R14 and R19
        self.pullup_array("RN10", 101.90, 91.4, ("SMS_D4", "SMS_D5", "SMS_D6", "SMS_D7"))
        self.pullup_array("RN11", 113.20, 91.7, ("SMS_D0", "SMS_D1", "SMS_D2", "SMS_D3"), label=1.85)

        # 100 nF at each supply pin of the six slot chips: pin 1 (3.3 V) and pins 23/24 (5 V)
        for x, c33, c5 in [(59.0, "C15", "C16"), (75.4, "C17", "C18"), (91.8, "C19", "C21"), (108.2, "C22", "C34"), (124.6, "C35", "C36"), (141.0, "C37", "C38")]:
            if c33 == "C19":  # the crystal sits beside U8, so this one goes above pin 1
                self.chip_cap(c33, 94.60, 80.40, 180, "+3V3")
            else:
                self.chip_cap(c33, x + 5.2, 82.55, -90, "+3V3")
            self.chip_cap(c5, x + 5.2, 87.85, 90, "+5V_CART")

        # 5V-side pull-ups for open-drain / optional cartridge inputs (CONT, WAIT, INT, NMI)
        for rref, rx, net in [
            ("R12", 52.0, "SMS_CONT"),
            ("R13", 58.0, "SMS_WAIT_N"),
            ("R14", 64.0, "SMS_INT_N"),
            ("R19", 70.0, "SMS_NMI_N"),
        ]:
            self.place_fp(rref, "10k", "Resistor_SMD", "R_0603_1608Metric", rx, 78.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc=f"RES 10K 1% 0603 {net} +5V PU", ref_offset=(0, -1.4))
            self.bind(rref, {"1": net, "2": "+5V_CART"})

        # Local +5V_CART 22uF bulk cap right beside J_SMS Pin 1 (+5V_CART at X=130.48)
        self.place_fp("C20", "22uF", "Capacitor_SMD", "C_0805_2012Metric", 148.5, 99.0, 90, mfg="Murata", mpn="GRM21BR61C226ME44L", desc="CAP CER 22UF 16V X5R 0805 SLOT +5V_CART", ref_offset=(0.0, -2.5))
        self.bind("C20", {"1": "+5V_CART", "2": "GND"})

        # 8. Authentic 50-Pin 2.54mm Vertical Sega Master System Cartridge Slot (DNP / User Hand-Solder)
        self.add_sms_50pin_slot("J_SMS", 100.0, 99.0)
        self.bind("J_SMS", {
            # Top/Rear row (Cart Back/Component Side, Odd Pins 1..49 Right->Left!)
            "1": "+5V_CART", "3": "SMS_MREQ_N", "5": "SMS_M8B_N", "7": "SMS_A13",
            "9": "SMS_A9", "11": "SMS_M07_N", "13": "SMS_CE_N", "15": "SMS_D6",
            "17": "SMS_D4", "19": "GND", "21": "GND", "23": "SMS_D1",
            "25": "SMS_A0", "27": "SMS_A2", "29": "SMS_A4", "31": "SMS_A6",
            "33": "SMS_A12", "35": "+5V_CART", "37": "SMS_M1_N", "39": "SMS_RFSH_N",
            "41": "SMS_WAIT_N", "43": "NC", "45": "NC", "47": "SMS_CLK", "49": "SMS_MCF_N",
            # Bottom/Front row (Front Label Side, Even Pins 2..50 Right->Left!)
            "2": "SMS_WR_N", "4": "SMS_RD_N", "6": "SMS_A14", "8": "SMS_A8",
            "10": "SMS_A11", "12": "SMS_A10", "14": "SMS_D7", "16": "SMS_D5",
            "18": "SMS_D3", "20": "GND", "22": "SMS_D2", "24": "SMS_D0",
            "26": "SMS_A1", "28": "SMS_A3", "30": "SMS_A5", "32": "SMS_A7",
            "34": "SMS_CONT", "36": "SMS_A15", "38": "SMS_IORQ_N", "40": "NC",
            "42": "SMS_INT_N", "44": "NC", "46": "SMS_RST_N", "48": "NC", "50": "SMS_NMI_N",
        })

        # 9. Front-Edge Status LEDs (PWR Green, CART Blue via Q1 BSS138 from +5V_VBUS, FAULT Red) + READ/EJECT Button
        # All mixed-value R15..R18 have visible silkscreen + F.Fab RefDes!
        self.place_fp("D1", "PWR_GRN", "LED_SMD", "LED_0603_1608Metric", 58.0, 111.0, 0, mfg="Lite-On", mpn="LTST-C191KGKT", desc="LED GREEN 0603 USB POWER", ref_offset=(0, -1.4))
        self.bind("D1", {"1": "GND", "2": "PWR_LED_A"})
        self.place_fp("R15", "1k", "Resistor_SMD", "R_0603_1608Metric", 58.0, 107.4, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 PWR LED", ref_offset=(-2.5, 0))
        self.bind("R15", {"1": "PWR_LED_A", "2": "+3V3"})

        self.place_fp("D2", "CART_BLUE", "LED_SMD", "LED_0603_1608Metric", 65.0, 111.0, 0, mfg="Lite-On", mpn="LTST-C191TBKT", desc="LED BLUE 0603 CART ACTIVE (5V MOSFET DRIVEN)", ref_offset=(0, -1.4))
        self.bind("D2", {"1": "LED_ACT_K", "2": "LED_ACT_A"})
        self.place_fp("R16", "1k", "Resistor_SMD", "R_0603_1608Metric", 65.0, 107.4, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 CART BLUE LED +5V", ref_offset=(-2.5, 0))
        self.bind("R16", {"1": "LED_ACT_A", "2": "+5V_VBUS"})
        self.place_fp("Q1", "BSS138", "Package_TO_SOT_SMD", "SOT-23", 52.4, 105.2, 0, mfg="onsemi", mpn="BSS138", desc="MOSFET N-CH 50V 220MA SOT-23 BLUE LED DRIVER", ref_offset=(0, -2.2))
        self.bind("Q1", {"1": "LED_ACT_DRV", "2": "GND", "3": "LED_ACT_K"})
        self.place_fp("R21", "100k", "Resistor_SMD", "R_0603_1608Metric", 52.4, 101.2, 0, mfg="Yageo", mpn="RC0603FR-07100KL", desc="RES 100K 1% 0603 Q1 GATE PD", ref_offset=(0, -1.4))
        self.bind("R21", {"1": "LED_ACT_DRV", "2": "GND"})

        self.place_fp("D3", "ERR_RED", "LED_SMD", "LED_0603_1608Metric", 72.0, 111.0, 0, mfg="Lite-On", mpn="LTST-C191KRKT", desc="LED RED 0603 OVERCURRENT FAULT", ref_offset=(0, -1.4))
        self.bind("D3", {"1": "GND", "2": "LED_ERR_A"})
        self.place_fp("R17", "1k", "Resistor_SMD", "R_0603_1608Metric", 72.0, 107.4, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 ERR LED", ref_offset=(2.5, 0))
        self.bind("R17", {"1": "LED_ERR_A", "2": "LED_ERR_DRV"})

        self.place_fp("SW2", "READ_EJECT", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 139.0, 110.2, 0, mfg="C&K", mpn="KSC221J LFS", desc="Tactile Switch SPST-NO Low-Profile 3.5mm SMD 6.2x6.2mm READ/EJECT", ref_offset=(0, -4.6))
        self.bind("SW2", {"1": "BTN_ACTION_N", "2": "GND"})
        self.place_fp("R18", "1k", "Resistor_SMD", "R_0603_1608Metric", 130.5, 110.2, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 BTN_ACTION PU", ref_offset=(0, -1.5))
        self.bind("R18", {"1": "BTN_ACTION_N", "2": "+3V3"})

    def preroute_critical_nets(self):
        """Lock the RP2350B regulator, supply-pin, crystal and USB copper. Everything else is autorouted."""
        self.core.route()

        # Slot drivers: 68 ohm resistors and supply capacitors
        self.route_slot_drivers()
        for chip, c33, c5 in [("U6", "C15", "C16"), ("U7", "C17", "C18"), ("U8", "C19", "C21"), ("U9", "C22", "C34"), ("U10", "C35", "C36"), ("U11", "C37", "C38")]:
            self.route_supply_cap(c33, chip, ["1"], *(((0.0, -1.05), (0.0, -1.05)) if c33 == "C19" else ((1.1, 0.0), (1.1, 0.0))))
            self.route_supply_cap(c5, chip, ["23", "24"], (0.0, 1.15), (1.1, 0.0))

        # USB 5 V: connector -> U3 -> surge filter R23/C33 -> C4, wide and without a via
        vx, vy = self.pad_xy("J_USB", "A4")
        ux, uy = self.pad_xy("U3", "5")
        rx, ry = self.pad_xy("R23", "1")
        self.add_chain([(vx, vy), (vx, uy), (ux, uy)], pcbnew.F_Cu, "+5V_VBUS", width=0.50, locked=True)
        self.add_chain([(vx, uy), (rx - 1.5, uy), (rx, uy - 1.5), (rx, ry)], pcbnew.F_Cu, "+5V_VBUS", width=1.00, locked=True)
        x, y = self.pad_xy("C4", "1")
        self.add_track(rx, y, x, y, pcbnew.F_Cu, "+5V_VBUS", width=0.90, locked=True)
        (x1, y1), (x2, y2) = self.pad_xy("R23", "2"), self.pad_xy("C33", "1")
        self.add_track(x1, y1, x2, y2, pcbnew.F_Cu, "VBUS_DAMP", width=1.10, locked=True)
        x, y = self.pad_xy("C33", "2")
        for dy in (-0.75, 0.0, 0.75):
            self.add_chain([(x, y + dy * 0.6), (x + 1.3, y + dy)], pcbnew.F_Cu, "GND", width=0.60, locked=True)
            self.add_via(x + 1.3, y + dy, "GND", size=0.60, drill=0.30, locked=True)

        # Capacitor of the USB protection chip
        x, y = self.pad_xy("C39", "1")
        self.add_track(x, y, x, uy, pcbnew.F_Cu, "+5V_VBUS", width=0.60, locked=True)
        x, y = self.pad_xy("C39", "2")
        self.add_track(x, y, 105.85, y, pcbnew.F_Cu, "GND", width=0.50, locked=True)
        self.add_via(105.85, y, "GND", size=0.60, drill=0.30, locked=True)

        # +5V_CART side of the pull-ups on the cartridge's own outputs
        for width, pts in [
            (0.3, [(100.7, 90.5), (103.1, 90.5)]),
            (0.3, [(100.7, 90.5), (100.7, 91.1)]),
            (0.3, [(112.0, 90.8), (114.4, 90.8)]),
            (0.5, [(113.4, 89.775), (113.6, 90.8)]),
        ]:
            self.add_chain(pts, pcbnew.F_Cu, "+5V_CART", width=width, locked=True)

        # USB 5 V to U1, C1, the power switch U2 and the blue LED
        for layer, width, pts in [
            (pcbnew.B_Cu, 0.6, [(97.6, 57.85), (97.6, 58.15), (98.35, 58.9), (101.6, 58.9), (103.2, 60.5)]),
            (pcbnew.F_Cu, 0.6, [(97.6, 57.85), (97.6, 56.775)]),
            (pcbnew.B_Cu, 0.6, [(97.6, 57.85), (96.32, 59.13), (82.81, 59.13), (81.3, 57.62)]),
            (pcbnew.F_Cu, 0.6, [(81.3, 57.62), (81.8625, 56.95)]),
            (pcbnew.F_Cu, 0.6, [(82.225, 60.2), (81.8625, 59.84), (81.8625, 56.95)]),
            (pcbnew.F_Cu, 0.5, [(81.8625, 55.05), (82.43, 55.05), (83.03, 55.65), (83.03, 56.36), (82.44, 56.95), (81.8625, 56.95)]),
            (pcbnew.F_Cu, 0.6, [(113.8, 57.275), (114.62, 57.275)]),
            (pcbnew.B_Cu, 0.6, [(114.62, 57.275), (116.05, 55.85), (119.11, 55.85), (120.08, 54.88)]),
            (pcbnew.F_Cu, 0.6, [(120.08, 54.88), (120.6375, 55.55)]),
            (pcbnew.B_Cu, 0.5, [(81.3, 57.62), (81.3, 60.15), (76.32, 65.14), (76.32, 68.25), (66.54, 78.04), (66.54, 107.47)]),
            (pcbnew.F_Cu, 0.5, [(66.54, 107.47), (65.825, 107.4)]),
        ]:
            self.add_chain(pts, layer, "+5V_VBUS", width=width, locked=True)
        for x, y in [(97.6, 57.85), (103.2, 60.5), (81.3, 57.62), (114.62, 57.275), (120.08, 54.88), (66.54, 107.47)]:
            self.add_via(x, y, "+5V_VBUS", size=0.60, drill=0.30, locked=True)

        # Firm 5 V feeds from the slot's supply pins into the bottom copper, so signal tracks cannot cut them off
        x, y = self.pad_xy("J_SMS", "1")
        self.add_track(x, y, x + 4.0, y, pcbnew.B_Cu, "+5V_CART", width=1.0, locked=True)
        x, y = self.pad_xy("J_SMS", "35")
        self.add_chain([(x, y), (x + 1.27, y + 1.27), (x + 1.27, y + 8.3)], pcbnew.B_Cu, "+5V_CART", width=0.5, locked=True)

    def add_fiducials(self, spots):
        """Bare copper dots for the pick-and-place camera. They are no part, so the parts list and position file skip them."""
        for i, (x, y) in enumerate(spots, 1):
            fp = pcbnew.FootprintLoad(os.path.join(FP_DIR, "Fiducial.pretty"), "Fiducial_1mm_Mask2mm")
            fp.SetReference(f"FID{i}")
            fp.SetPosition(pt(x, y))
            fp.Reference().SetVisible(False)
            fp.Value().SetVisible(False)
            fp.SetExcludedFromBOM(True)
            fp.SetExcludedFromPosFiles(True)
            self.board.Add(fp)

    def add_silkscreen_artwork(self):
        b = self.board

        def add_text(txt, x, y, size=1.1, thick=0.17, bold=False):
            t = pcbnew.PCB_TEXT(b)
            t.SetLayer(pcbnew.F_SilkS)
            t.SetText(txt)
            t.SetPosition(pt(x, y))
            t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
            t.SetTextThickness(mm(thick))
            if bold:
                t.SetBold(True)
            t.SetHorizJustify(pcbnew.GR_TEXT_H_ALIGN_CENTER)
            b.Add(t)

        # Front branding & cartridge insertion guidance
        add_text("FRONT LABEL THIS SIDE", 100.0, 106.2, size=0.95, thick=0.15, bold=True)
        add_text("JES SMS CARTRIDGE READER DOCK", 101.5, 109.7, size=1.15, thick=0.19, bold=True)
        add_text("50-PIN 2.54MM · USB-C · https://tinycomputers.io/ · REV 0.6", 101.5, 112.8, size=0.82, thick=0.15)

        # Pin-end legends matching authentic Right->Left chirality (Pin 49/50 LEFT, Pin 1/2 RIGHT!)
        add_text("PIN 49/50", 69.5, 104.8, size=0.82, thick=0.15)
        add_text("PIN 1/2 (1=+5V)", 130.5, 104.8, size=0.82, thick=0.15)
        add_text("PWR", 58.0, 114.2, size=0.80, thick=0.15, bold=True)
        add_text("CART", 65.0, 114.2, size=0.80, thick=0.15, bold=True)
        add_text("ERR", 72.0, 114.2, size=0.80, thick=0.15, bold=True)
        add_text("READ/EJECT", 139.0, 114.6, size=0.80, thick=0.15, bold=True)
        add_text("BOOT", 62.5, 52.0, size=0.80, thick=0.15, bold=True)
        add_text("USB-C (JES/PC)", 89.2, 52.0, size=0.80, thick=0.15)
        add_text("5V SAFE SWITCH", 124.0, 52.2, size=0.80, thick=0.15)
        add_text("CLK", 115.10, 61.46, size=0.80, thick=0.15)
        add_text("GND", 115.10, 64.00, size=0.80, thick=0.15)
        add_text("DIO", 115.10, 66.54, size=0.80, thick=0.15)
        add_text("3.3V<->5V ISOLATED Z80 BUS", 136.5, 72.0, size=0.80, thick=0.15)

    def add_inner_power_planes(self, fill: bool = False):
        m = 0.65
        c = CORNER_R
        poly_pts = [
            (BX0 + c, BY0 + m),
            (BX1 - c, BY0 + m),
            (BX1 - m, BY0 + c),
            (BX1 - m, BY1 - c),
            (BX1 - c, BY1 - m),
            (BX0 + c, BY1 - m),
            (BX0 + m, BY1 - c),
            (BX0 + m, BY0 + c),
        ]
        for layer, net_name in [(pcbnew.In1_Cu, "GND"), (pcbnew.In2_Cu, "+3V3")]:
            zone = pcbnew.ZONE(self.board)
            zone.SetLayer(layer)
            zone.SetNet(self.nets[net_name])
            zone.SetLocalClearance(mm(0.20))
            zone.SetMinThickness(mm(0.20))
            zone.SetThermalReliefGap(mm(0.25))
            zone.SetThermalReliefSpokeWidth(mm(0.35))
            zone.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
            outline = zone.Outline()
            outline.NewOutline()
            for px, py in poly_pts:
                outline.Append(mm(px), mm(py))
            self.board.Add(zone)

        if fill:
            pcbnew.ZONE_FILLER(self.board).Fill(self.board.Zones())

    def write_project_and_fab_csvs(self):
        os.makedirs(FAB_DIR, exist_ok=True)
        pro_path = os.path.join(OUT_DIR, "jes_sms_cart_dock.kicad_pro")
        pro = {
            "board": {
                "design_settings": {
                    "defaults": {"board_outline_line_width": 0.15},
                    "rules": {
                        "min_clearance": 0.15,
                        "min_copper_edge_clearance": 0.30,
                        "min_hole_clearance": 0.18,
                        "min_hole_to_hole": 0.20,
                        "min_microvia_diameter": 0.20,
                        "min_microvia_drill": 0.10,
                        "min_resolved_spokes": 1,
                        "min_silk_clearance": 0.0,
                        "min_text_height": 0.70,
                        "min_text_thickness": 0.08,
                        "min_through_hole_diameter": 0.20,
                        "min_track_width": 0.15,
                        "min_via_annular_width": 0.10,
                        "min_via_diameter": 0.45,
                        "solder_mask_to_copper_clearance": 0.0,
                    },
                }
            },
            "meta": {"filename": "jes_sms_cart_dock.kicad_pro", "version": 1},
            "net_settings": {
                "classes": [
                    {
                        "name": "Default",
                        "clearance": 0.15,
                        "track_width": 0.16,
                        "via_diameter": 0.50,
                        "via_drill": 0.25,
                    },
                    {
                        "name": "Power",
                        "clearance": 0.15,
                        "track_width": 0.60,
                        "via_diameter": 0.60,
                        "via_drill": 0.30,
                    },
                ],
                "netclass_assignments": {n: ["Power"] for n in POWER_NETS},
                "meta": {"version": 3},
            },
        }
        with open(pro_path, "w") as f:
            json.dump(pro, f, indent=2)

        rows = one_line_per_part(self.bom_meta)

        bom_csv = os.path.join(FAB_DIR, "jes_sms_cart_dock_pcbway_bom.csv")
        with open(bom_csv, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow([
                "Item #", "Designator", "Quantity", "Manufacturer",
                "Mfg Part #", "Description / Value", "Package/Footprint",
                "Your Instructions / Notes",
            ])
            for idx, (dnp, refs, mfg, mpn, desc, fp_str) in enumerate(rows, 1):
                note = "DNP - DO NOT POPULATE (User Hand-Solder Through-Hole)" if dnp else "Populate SMT (Top Side)" + alternates(mpn)
                if "L1" in refs:
                    note += L1_NOTE
                w.writerow([
                    idx, ", ".join(refs), len(refs), mfg, mpn,
                    desc, fp_str.split(":")[-1], note,
                ])

        cpl_csv = os.path.join(FAB_DIR, "jes_sms_cart_dock_pcbway_centroid_pos.csv")
        with open(cpl_csv, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["Designator", "Val", "Package", "Mid X (mm)", "Mid Y (mm)", "Rotation", "Layer"])
            for ref, m in sorted(self.bom_meta.items()):
                if m["dnp"] or ref.startswith("H"):
                    continue
                mid_x = round(m["x"] - BX0, 3)
                mid_y = round(BY1 - m["y"], 3)
                rot = round(m["rot"] % 360.0, 1)
                w.writerow([ref, m["value"], m["footprint"].split(":")[-1], mid_x, mid_y, rot, "Top"])


def sanitize_and_harden_dsn(dsn_path: str):
    """
    1. Strip any private absolute file path in `(pcb "..."` header.
    2. Enforce `(type power)` on `In1.Cu` and `In2.Cu` so inner planes stay 100% solid unbroken copper.
    3. Add `(via_at_smd off)` so Freerouting places zero non-EP vias in SMD pads.
    4. Split `Power` nets into an explicit `600 um` (`0.60 mm`) Specctra netclass (`600:300 um` vias).
    """
    txt = open(dsn_path, "r").read()
    # 1. Strip private path
    base = os.path.basename(dsn_path)
    txt = re.sub(r'^\(pcb\s+"[^"]+"', f'(pcb "{base}"', txt, count=1)

    # 2. Ensure In1.Cu and In2.Cu are power plane layers (no signal routing!)
    for lyr in ("In1.Cu", "In2.Cu"):
        txt = re.sub(
            rf'(\(layer\s+{re.escape(lyr)}\s+\(type\s+)signal(\))',
            r'\1power\2',
            txt,
        )

    # 3. Add (via_at_smd off), B.Cu keepout under U4 EP Pad 81 (100.0, 72.5 +-1.60mm), and Power 600:300 via
    x0, x1 = int((100.0 - 1.60) * 1000), int((100.0 + 1.60) * 1000)
    y0, y1 = int(-(72.5 - 1.60) * 1000), int(-(72.5 + 1.60) * 1000)
    ep_keepout = f'    (keepout "ep81_bcu" (polygon B.Cu 0  {x0} {y0}  {x1} {y0}  {x1} {y1}  {x0} {y1}  {x0} {y0}))\n'
    if "(via_at_smd" not in txt:
        txt = txt.replace(
            '(via "Via[0-3]_500:250_um")',
            ep_keepout + '    (via "Via[0-3]_500:250_um" "Via[0-3]_600:300_um")\n    (via_at_smd off)',
            1,
        )

    # Add 600:300 via padstack to (library ...)
    padstack_600 = (
        '    (padstack "Via[0-3]_600:300_um"\n'
        '      (shape (circle F.Cu 600))\n'
        '      (shape (circle In1.Cu 600))\n'
        '      (shape (circle In2.Cu 600))\n'
        '      (shape (circle B.Cu 600))\n'
        '      (attach off)\n'
        '    )\n'
    )
    if '"Via[0-3]_600:300_um"' in txt and '(padstack "Via[0-3]_600:300_um"' not in txt:
        txt = txt.replace(
            '    (padstack "Via[0-3]_500:250_um"',
            padstack_600 + '    (padstack "Via[0-3]_500:250_um"',
            1,
        )

    # 4. Extract POWER_NETS from kicad_default class into dedicated 600 um Power class
    m = re.search(r'(\(class\s+kicad_default\s+)(.*?)(\s*\(circuit)', txt, re.S)
    if m and "(class Power " not in txt:
        tokens = m.group(2).split()
        pset = set(POWER_NETS)
        sig_tokens = [t for t in tokens if t not in pset]
        pwr_tokens = [t for t in tokens if t in pset]
        new_default = m.group(1) + " ".join(sig_tokens) + m.group(3)
        txt = txt[:m.start()] + new_default + txt[m.end():]

        power_cls = (
            "\n    (class Power " + " ".join(pwr_tokens) + "\n"
            "      (circuit\n"
            '        (use_via "Via[0-3]_600:300_um")\n'
            "      )\n"
            "      (rule\n"
            "        (width 600)\n"
            "        (clearance 150)\n"
            "      )\n"
            "    )"
        )
        net_end = txt.rfind("\n  )\n  (wiring")
        if net_end != -1:
            txt = txt[:net_end] + power_cls + txt[net_end:]

    txt = skip_centre_pad(txt, "U4")

    with open(dsn_path, "w") as f:
        f.write(txt)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--stage", choices=["prepare", "finalize"], required=True)
    ap.add_argument("--dsn", default=os.path.join(OUT_DIR, "jes_sms_cart_dock.dsn"))
    ap.add_argument("--ses", default=os.path.join(OUT_DIR, "jes_sms_cart_dock.ses"))
    args = ap.parse_args()

    pcb_path = os.path.join(OUT_DIR, "jes_sms_cart_dock.kicad_pcb")

    if args.stage == "prepare":
        builder = SMSCartDockBuilder()
        builder.add_outline()
        builder.populate_components()
        builder.preroute_critical_nets()
        builder.add_silkscreen_artwork()
        builder.add_fiducials([(54.62, 55.12), (145.12, 55.12), (54.62, 110.62)])
        builder.add_inner_power_planes(fill=False)
        builder.write_project_and_fab_csvs()
        pcbnew.SaveBoard(pcb_path, builder.board)
        ok = pcbnew.ExportSpecctraDSN(builder.board, args.dsn)
        sanitize_and_harden_dsn(args.dsn)
        print(f"Prepared unrouted SMS Dock Rev 0.6 PCB & sanitized DSN ({ok}): {args.dsn}")
    elif args.stage == "finalize":
        board = pcbnew.LoadBoard(pcb_path)
        board.GetDesignSettings().SetAuxOrigin(pt(BX0, BY1))
        board.GetDesignSettings().SetGridOrigin(pt(BX0, BY1))
        board.GetDesignSettings().m_HoleClearance = mm(0.18)
        ok = pcbnew.ImportSpecctraSES(board, args.ses)
        print(f"Imported Freerouting SES ({ok}): {args.ses}")

        from power_widen_helper import widen_power_tracks, add_bcu_5v_cart_pour
        widen_power_tracks(board, POWER_NETS)
        add_bcu_5v_cart_pour(board, BX0, BY0, BX1, BY1, CORNER_R)
        pour_rp2350_core(board, "U4")

        # Insert 3x3 thermal/ground via grid cleanly inside RP2350B (U4) EP Pad 81 -> solid In1.Cu GND
        gnd_net = board.FindNet("GND")
        for dx in (-1.10, 0.0, 1.10):
            for dy in (-1.10, 0.0, 1.10):
                v = pcbnew.PCB_VIA(board)
                v.SetPosition(pt(100.0 + dx, 72.5 + dy))
                v.SetWidth(mm(0.50))
                v.SetDrill(mm(0.25))
                v.SetViaType(pcbnew.VIATYPE_THROUGH)
                v.SetNet(gnd_net)
                v.SetLocked(True)
                board.Add(v)

        for z in board.Zones():
            z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
        pcbnew.SaveBoard(pcb_path, board)
        print(f"Saved finalized 4-layer routed SMS Dock Rev 0.6 PCB: {pcb_path}")


if __name__ == "__main__":
    main()
