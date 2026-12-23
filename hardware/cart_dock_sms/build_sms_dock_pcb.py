#!/usr/bin/env python3
"""
Programmatic KiCad 10 PCB Generator + Specctra DSN/SES Freerouting Pipeline
for the JES SMS 50-Pin USB-C Cartridge Reader Dock (`JES-DS50` Rev 0.3).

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
from collections import defaultdict
import pcbnew
import wx

wx.DisableAsserts()
_WX_APP = wx.App(False)

FP_DIR = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints"
OUT_DIR = os.path.dirname(os.path.abspath(__file__))
HW_DIR = os.path.dirname(OUT_DIR)
CUSTOM_PRETTY_DIR = os.path.join(HW_DIR, "JES_Custom.pretty")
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
        tb.SetRevision("v0.3")
        tb.SetDate("2026-12-23")

        all_nets = [
            "GND", "+3V3", "+5V_VBUS", "+5V_CART", "+1V1", "VREG_LX", "VREG_AVDD",
            "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN", "USB_DP", "USB_DM",
            "XIN", "XOUT_R", "XOUT",
            "QSPI_SCLK", "QSPI_SD0", "QSPI_SD1", "QSPI_SD2", "QSPI_SD3",
            "QSPI_SS_N", "BOOTSEL_BTN_N", "RP_RUN",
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
        fp = pcbnew.FootprintLoad(os.path.join(FP_DIR, f"{lib}.pretty"), fp_name)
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
            fp.Reference().SetTextThickness(mm(0.12))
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
        fp.Reference().SetTextThickness(mm(0.14))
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
        fp.Reference().SetTextThickness(mm(0.14))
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

    def populate_components(self):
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

        self.place_fp("U3", "USBLC6-2SC6", "Package_TO_SOT_SMD", "SOT-23-6", 100.0, 61.0, 0, mfg="STMicroelectronics", mpn="USBLC6-2SC6", desc="USB 2.0 Low-Cap ESD Protection SOT-23-6", ref_offset=(-3.4, 0))
        self.bind("U3", {
            "1": "USB_DM_CONN", "2": "GND", "3": "USB_DP_CONN",
            "4": "USB_DP_CONN", "5": "+5V_VBUS", "6": "USB_DM_CONN",
        })
        self.place_fp("R3", "27R", "Resistor_SMD", "R_0603_1608Metric", 97.6, 64.4, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB DM", ref_offset=(-1.9, 0))
        self.bind("R3", {"1": "USB_DM_CONN", "2": "USB_DM"})
        self.place_fp("R4", "27R", "Resistor_SMD", "R_0603_1608Metric", 100.4, 64.4, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB DP", ref_offset=(2.3, -1.3))
        self.bind("R4", {"1": "USB_DP_CONN", "2": "USB_DP"})

        # 3. 3.3V LDO (U1: AP2112K-3.3) on Rear-Left; C1+C4 = 4.7uF + 4.7uF = 9.4uF <= 10uF USB 2.0 UFP max!
        self.place_fp("U1", "AP2112K-3.3", "Package_TO_SOT_SMD", "SOT-23-5", 83.0, 56.0, 0, mfg="Diodes Incorporated", mpn="AP2112K-3.3TRG1", desc="3.3V 600mA Low-Dropout Regulator SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U1", {"1": "+5V_VBUS", "2": "GND", "3": "+5V_VBUS", "4": "NC", "5": "+3V3"})
        self.place_fp("C1", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 83.0, 60.2, 0, mfg="Murata", mpn="GRM188R61C475KAAJD", desc="CAP CER 4.7UF 16V X5R 0603 VBUS IN", ref_offset=(0, 1.4))
        self.bind("C1", {"1": "+5V_VBUS", "2": "GND"})
        self.place_fp("C2", "10uF", "Capacitor_SMD", "C_0805_2012Metric", 77.0, 56.0, 90, mfg="Samsung", mpn="CL21A106KAYNNNE", desc="CAP CER 10UF 25V X5R 0805", ref_offset=(-2.2, 0))
        self.bind("C2", {"1": "+3V3", "2": "GND"})
        self.place_fp("C3", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 77.0, 60.5, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, 1.4))
        self.bind("C3", {"1": "+3V3", "2": "GND"})

        # 4. Smart 5V 1A Cartridge Power Switch (U2: AP2171WG-7) on Rear-Right (C4 = 4.7uF)
        self.place_fp("U2", "AP2171WG-7", "Package_TO_SOT_SMD", "SOT-23-5", 119.5, 56.5, 0, mfg="Diodes Incorporated", mpn="AP2171WG-7", desc="5V 1A Current-Limited Cartridge Power Switch SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U2", {"1": "+5V_CART", "2": "GND", "3": "CART_FAULT_N", "4": "CART_PWR_EN", "5": "+5V_VBUS"})
        self.place_fp("C4", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 113.8, 56.5, 90, mfg="Murata", mpn="GRM188R61C475KAAJD", desc="CAP CER 4.7UF 16V X5R 0603 VBUS SW IN", ref_offset=(-2.0, 0))
        self.bind("C4", {"1": "+5V_VBUS", "2": "GND"})
        self.place_fp("C5", "22uF", "Capacitor_SMD", "C_0805_2012Metric", 125.5, 56.5, 90, mfg="Murata", mpn="GRM21BR61C226ME44L", desc="CAP CER 22UF 16V X5R 0805 +5V_CART", ref_offset=(2.2, 0))
        self.bind("C5", {"1": "+5V_CART", "2": "GND"})
        self.place_fp("C6", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 131.5, 56.5, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(2.2, 0))
        self.bind("C6", {"1": "+5V_CART", "2": "GND"})
        self.place_fp("R5", "10k", "Resistor_SMD", "R_0603_1608Metric", 119.5, 61.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 CART_PWR_EN PD", ref_offset=(0, 1.4))
        self.bind("R5", {"1": "CART_PWR_EN", "2": "GND"})
        self.place_fp("R6", "10k", "Resistor_SMD", "R_0603_1608Metric", 126.0, 61.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 CART_FAULT_N PU", ref_offset=(0, 1.4))
        self.bind("R6", {"1": "CART_FAULT_N", "2": "+3V3"})

        # 5. Rear-Left BOOTSEL Tactile Button + QSPI Flash (U5: W25Q32JVSSIQ)
        self.place_fp("SW1", "BOOTSEL", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 62.5, 56.8, 0, mfg="C&K", mpn="KSC621J LFS", desc="Tactile Switch SPST-NO SMD 6.2x6.2mm BOOTSEL", ref_offset=(0, 4.7))
        self.bind("SW1", {"1": "BOOTSEL_BTN_N", "2": "GND"})
        self.place_fp("R11", "1k", "Resistor_SMD", "R_0603_1608Metric", 70.0, 56.8, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 BOOTSEL", ref_offset=(0, -1.4))
        self.bind("R11", {"1": "QSPI_SS_N", "2": "BOOTSEL_BTN_N"})

        self.place_fp("U5", "W25Q32JVSSIQ", "Package_SO", "SOIC-8_5.3x5.3mm_P1.27mm", 80.5, 70.5, 0.0, mfg="Winbond", mpn="W25Q32JVSSIQ", desc="32Mbit (4MB) 3.3V Quad-SPI NOR Flash SOIC-8 208mil", ref_offset=(0.0, -3.7))
        self.bind("U5", {
            "1": "QSPI_SS_N", "2": "QSPI_SD1", "3": "QSPI_SD2", "4": "GND",
            "5": "QSPI_SD0", "6": "QSPI_SCLK", "7": "QSPI_SD3", "8": "+3V3",
        })
        self.place_fp("C10", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 80.5, 65.2, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -1.4))
        self.bind("C10", {"1": "+3V3", "2": "GND"})
        self.place_fp("R10", "10k", "Resistor_SMD", "R_0603_1608Metric", 74.0, 70.5, 90, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 QSPI_SS PU", ref_offset=(-2.4, 0))
        self.bind("R10", {"1": "QSPI_SS_N", "2": "+3V3"})

        # 6. U4: Raspberry Pi RP2350B (QFN-80 at 0 deg: 1-to-1 zero-latch SMS bus!)
        u4_fp = self.place_fp(
            "U4", "RP2350B", "Package_DFN_QFN", "QFN-80-1EP_10x10mm_P0.4mm_EP3.4x3.4mm",
            100.0, 72.5, 0.0,
            mfg="Raspberry Pi", mpn="SC1510-A4",
            desc="RP2350B Dual Cortex-M33 / Hazard3 150MHz+ 48-GPIO MCU QFN-80",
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
            "33": "NC", "34": "NC", "35": "RP_RUN",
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

        # RP2350B 1.1V Core Regulator Qualified Molded Inductor (Pin 1 = VREG_LX, Pin 2 = +1V1) + VREG_AVDD RC Filter!
        # U4.61..65 sit along top-right of U4 at y=67.55, x=102.2..103.8.
        # At rot=-90.0, L_Cenker_CKCS201610 puts Pad 1 at y+0.70 (bottom, facing U4.63) and Pad 2 at y-0.70 (top).
        l1_fp = self.place_fp(
            "L1", "3.3uH", "Inductor_SMD", "L_Cenker_CKCS201610",
            106.0, 65.0, -90.0,
            mfg="Abracon", mpn="AOTA-B201610S3R3-101-T",
            desc="IND 3.3UH 1.6A MOLDED POWER 2016 (RP2350 Qualified)",
            ref_offset=(0, -2.0),
        )
        if to_mm(l1_fp.FindPadByNumber("1").GetPosition().y) < to_mm(l1_fp.FindPadByNumber("2").GetPosition().y):
            l1_fp.SetOrientationDegrees(90.0)
            self.bom_meta["L1"]["rot"] = 90.0
            l1_fp.Reference().SetTextAngleDegrees(0.0)
            l1_fp.Reference().SetPosition(pt(106.0, 62.7))
        self.bind("L1", {"1": "VREG_LX", "2": "+1V1"})

        self.place_fp("C7", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 110.2, 64.3, 0, mfg="Murata", mpn="GRM188R61C475KAAJD", desc="CAP CER 4.7UF 16V X5R 0603 +1V1 OUT", ref_offset=(0, -1.4))
        self.bind("C7", {"1": "+1V1", "2": "GND"})
        self.place_fp("C8", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 112.4, 72.2, 180, mfg="Murata", mpn="GRM188R61C475KAAJD", desc="CAP CER 4.7UF 16V X5R 0603 VREG_VIN", ref_offset=(2.6, 0))
        self.bind("C8", {"1": "+3V3", "2": "GND"})

        # RP2350 Hardware Design Guide mandated 33R + 4.7uF VREG_AVDD low-pass filter on Pin 61
        self.place_fp("C23", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 110.8, 67.2, 0, mfg="Murata", mpn="GRM188R61C475KAAJD", desc="CAP CER 4.7UF 16V X5R 0603 VREG_AVDD", ref_offset=(2.6, 0))
        self.bind("C23", {"1": "VREG_AVDD", "2": "GND"})
        self.place_fp("R20", "33R", "Resistor_SMD", "R_0603_1608Metric", 110.8, 69.7, 0, mfg="Yageo", mpn="RC0603FR-0733RL", desc="RES 33R 1% 0603 VREG_AVDD RC FILTER", ref_offset=(2.6, 0))
        self.bind("R20", {"1": "VREG_AVDD", "2": "+3V3"})

        self.place_fp("C9", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 91.5, 67.2, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(-2.4, 0))
        self.bind("C9", {"1": "+3V3", "2": "GND"})
        self.place_fp("C11", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 91.5, 76.0, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(-2.4, 0))
        self.bind("C11", {"1": "+1V1", "2": "GND"})
        self.place_fp("C12", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 112.4, 76.0, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(2.4, 0))
        self.bind("C12", {"1": "+3V3", "2": "GND"})

        # 12 MHz Crystal Y1 directly below RP2350B XIN/XOUT (Pins 30/31) with C14 moved beside R7/Y1.3 for 0-via F.Cu routing!
        self.place_fp("Y1", "12MHz", "Crystal", "Crystal_SMD_3225-4Pin_3.2x2.5mm", 100.0, 81.5, 0, mfg="Abracon", mpn="ABM8-272-T3", desc="XTAL 12.000MHZ 10PF SMD 3225 (RP2350 Certified)", ref_offset=(0, -2.2))
        self.bind("Y1", {"1": "XIN", "2": "GND", "3": "XOUT", "4": "GND"})
        self.place_fp("C13", "15pF", "Capacitor_SMD", "C_0603_1608Metric", 94.8, 82.35, 0, mfg="Murata", mpn="GRM1885C1H150JA01D", desc="CAP CER 15PF 50V C0G 0603 XIN", ref_offset=(-2.5, 0))
        self.bind("C13", {"1": "GND", "2": "XIN"})
        self.place_fp("R7", "1k", "Resistor_SMD", "R_0603_1608Metric", 105.2, 79.5, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 XOUT DAMP", ref_offset=(2.5, 0))
        self.bind("R7", {"1": "XOUT_R", "2": "XOUT"})
        self.place_fp("C14", "15pF", "Capacitor_SMD", "C_0603_1608Metric", 106.0, 82.35, 0, mfg="Murata", mpn="GRM1885C1H150JA01D", desc="CAP CER 15PF 50V C0G 0603 XOUT", ref_offset=(2.5, 0))
        self.bind("C14", {"1": "XOUT", "2": "GND"})
        self.place_fp("R8", "10k", "Resistor_SMD", "R_0603_1608Metric", 112.4, 80.8, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 RP_RUN PU", ref_offset=(0, -1.4))
        self.bind("R8", {"1": "RP_RUN", "2": "+3V3"})
        self.place_fp("R9", "10k", "Resistor_SMD", "R_0603_1608Metric", 119.5, 80.8, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 CART_OE_N PU", ref_offset=(0, -1.4))
        self.bind("R9", {"1": "CART_OE_N", "2": "+3V3"})

        # 7. Six Identical SN74LVC8T245PW Level Shifters (Y = 88.2, rot=-90 deg: 3.3V TOP, 5V CART BOTTOM!)
        self.place_fp("U6", "SN74LVC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 59.0, 88.2, -90.0, mfg="Texas Instruments", mpn="SN74LVC8T245PW", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (SENSE IN)", ref_offset=(0, -4.6))
        self.bind("U6", {
            "1": "+3V3", "2": "GND",
            "3": "MCU_CONT", "4": "MCU_WAIT_N", "5": "MCU_INT_N", "6": "MCU_NMI_N",
            "7": "NC", "8": "NC", "9": "NC", "10": "NC",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "GND", "15": "GND", "16": "GND", "17": "GND",
            "18": "SMS_NMI_N", "19": "SMS_INT_N", "20": "SMS_WAIT_N", "21": "SMS_CONT",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        self.place_fp("U7", "SN74LVC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 75.4, 88.2, -90.0, mfg="Texas Instruments", mpn="SN74LVC8T245PW", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (AUX OUT)", ref_offset=(0, -4.6))
        self.bind("U7", {
            "1": "+3V3", "2": "+3V3",
            "3": "MCU_CLK", "4": "MCU_IORQ_N", "5": "MCU_M1_N", "6": "MCU_RFSH_N",
            "7": "GND", "8": "GND", "9": "GND", "10": "GND",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "NC", "15": "NC", "16": "NC", "17": "NC",
            "18": "SMS_RFSH_N", "19": "SMS_M1_N", "20": "SMS_IORQ_N", "21": "SMS_CLK",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        self.place_fp("U8", "SN74LVC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 91.8, 88.2, -90.0, mfg="Texas Instruments", mpn="SN74LVC8T245PW", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (SMS_A_LO)", ref_offset=(0, -4.6))
        self.bind("U8", {
            "1": "+3V3", "2": "+3V3",
            "3": "MCU_A0", "4": "MCU_A1", "5": "MCU_A2", "6": "MCU_A3",
            "7": "MCU_A4", "8": "MCU_A5", "9": "MCU_A6", "10": "MCU_A7",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "SMS_A7", "15": "SMS_A6", "16": "SMS_A5", "17": "SMS_A4",
            "18": "SMS_A3", "19": "SMS_A2", "20": "SMS_A1", "21": "SMS_A0",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        self.place_fp("U9", "SN74LVC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 108.2, 88.2, -90.0, mfg="Texas Instruments", mpn="SN74LVC8T245PW", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (SMS_D)", ref_offset=(0, -4.6))
        self.bind("U9", {
            "1": "+3V3", "2": "SMS_DIR",
            "3": "MCU_D0", "4": "MCU_D1", "5": "MCU_D2", "6": "MCU_D3",
            "7": "MCU_D4", "8": "MCU_D5", "9": "MCU_D6", "10": "MCU_D7",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "SMS_D7", "15": "SMS_D6", "16": "SMS_D5", "17": "SMS_D4",
            "18": "SMS_D3", "19": "SMS_D2", "20": "SMS_D1", "21": "SMS_D0",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        self.place_fp("U10", "SN74LVC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 124.6, 88.2, -90.0, mfg="Texas Instruments", mpn="SN74LVC8T245PW", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (SMS_A_HI)", ref_offset=(0, -4.6))
        self.bind("U10", {
            "1": "+3V3", "2": "+3V3",
            "3": "MCU_A8", "4": "MCU_A9", "5": "MCU_A10", "6": "MCU_A11",
            "7": "MCU_A12", "8": "MCU_A13", "9": "MCU_A14", "10": "MCU_A15",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "SMS_A15", "15": "SMS_A14", "16": "SMS_A13", "17": "SMS_A12",
            "18": "SMS_A11", "19": "SMS_A10", "20": "SMS_A9", "21": "SMS_A8",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        self.place_fp("U11", "SN74LVC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 141.0, 88.2, -90.0, mfg="Texas Instruments", mpn="SN74LVC8T245PW", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (SMS_CTL)", ref_offset=(0, -4.6))
        self.bind("U11", {
            "1": "+3V3", "2": "+3V3",
            "3": "MCU_WR_N", "4": "MCU_RD_N", "5": "MCU_MREQ_N", "6": "MCU_CE_N",
            "7": "MCU_M07_N", "8": "MCU_M8B_N", "9": "MCU_MCF_N", "10": "MCU_RST_N",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "SMS_RST_N", "15": "SMS_MCF_N", "16": "SMS_M8B_N", "17": "SMS_M07_N",
            "18": "SMS_CE_N", "19": "SMS_MREQ_N", "20": "SMS_RD_N", "21": "SMS_WR_N",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        # Decoupling Caps between the 6 TSSOP-24 ICs (+3V3 and +5V_CART rails)
        for cref, cx, net in [
            ("C15", 50.8, "+5V_CART"),
            ("C16", 67.2, "+3V3"),
            ("C17", 83.6, "+5V_CART"),
            ("C18", 100.0, "+3V3"),
            ("C19", 116.4, "+5V_CART"),
            ("C21", 132.8, "+3V3"),
            ("C22", 149.2, "+5V_CART"),
        ]:
            self.place_fp(cref, "100nF", "Capacitor_SMD", "C_0603_1608Metric", cx, 88.2, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc=f"CAP CER 100NF 50V X7R 0603 ({net})", hide_ref=True)
            self.bind(cref, {"1": net, "2": "GND"})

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
        self.place_fp("R15", "1k", "Resistor_SMD", "R_0603_1608Metric", 58.0, 107.4, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 PWR LED", ref_offset=(-2.3, 0))
        self.bind("R15", {"1": "PWR_LED_A", "2": "+3V3"})

        self.place_fp("D2", "CART_BLUE", "LED_SMD", "LED_0603_1608Metric", 65.0, 111.0, 0, mfg="Lite-On", mpn="LTST-C191TBKT", desc="LED BLUE 0603 CART ACTIVE (5V MOSFET DRIVEN)", ref_offset=(0, -1.4))
        self.bind("D2", {"1": "LED_ACT_K", "2": "LED_ACT_A"})
        self.place_fp("R16", "1k", "Resistor_SMD", "R_0603_1608Metric", 65.0, 107.4, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 CART BLUE LED +5V", ref_offset=(-2.3, 0))
        self.bind("R16", {"1": "LED_ACT_A", "2": "+5V_VBUS"})
        self.place_fp("Q1", "BSS138", "Package_TO_SOT_SMD", "SOT-23", 52.4, 105.2, 0, mfg="onsemi", mpn="BSS138", desc="MOSFET N-CH 50V 220MA SOT-23 BLUE LED DRIVER", ref_offset=(0, -2.2))
        self.bind("Q1", {"1": "LED_ACT_DRV", "2": "GND", "3": "LED_ACT_K"})
        self.place_fp("R21", "100k", "Resistor_SMD", "R_0603_1608Metric", 52.4, 101.2, 0, mfg="Yageo", mpn="RC0603FR-07100KL", desc="RES 100K 1% 0603 Q1 GATE PD", ref_offset=(0, -1.4))
        self.bind("R21", {"1": "LED_ACT_DRV", "2": "GND"})

        self.place_fp("D3", "ERR_RED", "LED_SMD", "LED_0603_1608Metric", 72.0, 111.0, 0, mfg="Lite-On", mpn="LTST-C191KRKT", desc="LED RED 0603 OVERCURRENT FAULT", ref_offset=(0, -1.4))
        self.bind("D3", {"1": "GND", "2": "LED_ERR_A"})
        self.place_fp("R17", "1k", "Resistor_SMD", "R_0603_1608Metric", 72.0, 107.4, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 ERR LED", ref_offset=(2.3, 0))
        self.bind("R17", {"1": "LED_ERR_A", "2": "LED_ERR_DRV"})

        self.place_fp("SW2", "READ_EJECT", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 139.0, 110.2, 0, mfg="C&K", mpn="KSC221J LFS", desc="Tactile Switch SPST-NO Low-Profile 3.5mm SMD 6.2x6.2mm READ/EJECT", ref_offset=(0, -4.6))
        self.bind("SW2", {"1": "BTN_ACTION_N", "2": "GND"})
        self.place_fp("R18", "10k", "Resistor_SMD", "R_0603_1608Metric", 130.5, 110.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 BTN_ACTION PU", ref_offset=(0, -1.5))
        self.bind("R18", {"1": "BTN_ACTION_N", "2": "+3V3"})

    def preroute_critical_nets(self):
        """
        Lock critical SMPS (0-via F.Cu VREG_LX, +1V1 feedback, VREG_AVDD RC filter),
        12 MHz crystal (0-via F.Cu!), 3x3 RP2350B EP Pad 81 thermal/ground via grid,
        dedicated VREG_PGND via, and QFN-80 0.40mm->0.60mm power escape tapers.
        All remaining power distribution (+5V_VBUS, +5V_CART, +1V1) routes automatically
        under the 0.60mm / 0.60:0.30-via Specctra Power netclass with solid inner planes!
        """
        # 1. RP2350B (U4 @ 100.0, 72.5) 3x3 EP Pad 81 GND Via Grid is inserted in --stage finalize
        #    (protected during Freerouting by a B.Cu keepout under EP Pad 81 so via_in_pad=false sees 0 initial flags!).

        # Dedicated VREG_PGND (U4.62) local GND via isolated from EP Pad 81
        p62x, p62y = self.pad_xy("U4", "62")
        self.add_chain([(p62x, p62y), (p62x, 66.85), (104.05, 66.45)], pcbnew.F_Cu, "GND", width=0.20, locked=True)
        self.add_via(104.05, 66.45, "GND", size=0.50, drill=0.25, locked=True)

        # 2. Zero-Via F.Cu VREG_LX (U4.63 -> L1.1)
        p63x, p63y = self.pad_xy("U4", "63")
        l1_1x, l1_1y = self.pad_xy("L1", "1")
        self.add_chain([(p63x, p63y), (p63x, 65.70), (104.45, 65.70)], pcbnew.F_Cu, "VREG_LX", width=0.20, locked=True)
        self.add_track(104.45, 65.70, l1_1x, l1_1y, pcbnew.F_Cu, "VREG_LX", width=0.60, locked=True)

        # U4.64 (+3V3 VREG_VIN) immediate local +3V3 via
        p64x, p64y = self.pad_xy("U4", "64")
        self.add_chain([(p64x, p64y), (p64x, 66.65), (102.30, 66.15), (102.30, 65.15)], pcbnew.F_Cu, "+3V3", width=0.20, locked=True)
        self.add_via(102.30, 65.15, "+3V3", size=0.50, drill=0.25, locked=True)

        # Zero-Via F.Cu +1V1 Feedback & Core Output Cap Loop (U4.65 -> L1.2 -> C7.1)
        p65x, p65y = self.pad_xy("U4", "65")
        l1_2x, l1_2y = self.pad_xy("L1", "2")
        c7_1x, c7_1y = self.pad_xy("C7", "1")
        c7_2x, c7_2y = self.pad_xy("C7", "2")
        self.add_chain([(p65x, p65y), (p65x, 66.75), (101.55, 66.20), (101.55, l1_2y)], pcbnew.F_Cu, "+1V1", width=0.20, locked=True)
        self.add_track(101.55, l1_2y, 103.50, l1_2y, pcbnew.F_Cu, "+1V1", width=0.50, locked=True)
        self.add_chain([(103.50, l1_2y), (l1_2x, l1_2y), (c7_1x, c7_1y)], pcbnew.F_Cu, "+1V1", width=0.60, locked=True)
        self.add_track(c7_2x, c7_2y, c7_2x + 0.90, c7_2y, pcbnew.F_Cu, "GND", width=0.60, locked=True)
        self.add_via(c7_2x + 0.90, c7_2y, "GND", size=0.50, drill=0.25, locked=True)

        # Short F.Cu VREG_AVDD RC Filter (U4.61 -> C23.1 & R20.1; R20.2 -> +3V3 via; C23.2 -> GND via)
        p61x, p61y = self.pad_xy("U4", "61")
        c23_1x, c23_1y = self.pad_xy("C23", "1")
        c23_2x, c23_2y = self.pad_xy("C23", "2")
        r20_1x, r20_1y = self.pad_xy("R20", "1")
        r20_2x, r20_2y = self.pad_xy("R20", "2")
        self.add_chain([(p61x, p61y), (p61x, 67.20), (104.80, 67.20)], pcbnew.F_Cu, "VREG_AVDD", width=0.20, locked=True)
        self.add_chain([(104.80, 67.20), (c23_1x, c23_1y), (r20_1x, r20_1y)], pcbnew.F_Cu, "VREG_AVDD", width=0.55, locked=True)
        self.add_track(c23_2x, c23_2y, c23_2x + 0.90, c23_2y, pcbnew.F_Cu, "GND", width=0.55, locked=True)
        self.add_via(c23_2x + 0.90, c23_2y, "GND", size=0.50, drill=0.25, locked=True)
        self.add_track(r20_2x, r20_2y, r20_2x + 0.90, r20_2y, pcbnew.F_Cu, "+3V3", width=0.55, locked=True)
        self.add_via(r20_2x + 0.90, r20_2y, "+3V3", size=0.50, drill=0.25, locked=True)

        # 2B. Inward Low-Inductance +3V3 Via Stitching & 0.60mm B.Cu +1V1 Core Ring inside U4's 2.85mm Moat!
        ucx, ucy = 100.0, 72.5

        def inward_neck(px, py):
            dx, dy = px - ucx, py - ucy
            if abs(dx) > abs(dy):
                return (px - math.copysign(0.70, dx), py)
            return (px, py - math.copysign(0.70, dy))

        # Single-pin inward +3V3 stitches -> solid In2.Cu (+3V3) plane
        for pnum, vx, vy in [
            ("5",  ucx - 3.55, ucy - 2.20),
            ("15", ucx - 3.55, ucy + 1.80),
            ("24", ucx - 2.60, ucy + 3.55),
            ("29", ucx - 0.60, ucy + 3.55),
            ("41", ucx + 3.55, ucy + 3.60),
            ("50", ucx + 3.55, ucy + 0.55),
            ("76", ucx - 3.40, ucy - 3.55),
        ]:
            px, py = self.pad_xy("U4", pnum)
            nx, ny = inward_neck(px, py)
            self.add_chain([(px, py), (nx, ny), (vx, vy)], pcbnew.F_Cu, "+3V3", width=0.20, locked=True)
            self.add_via(vx, vy, "+3V3", size=0.50, drill=0.25, locked=True)
        # Paired adjacent +3V3 pins (59+60, 68+69) -> shared inward +3V3 via
        for p_a, p_b, vx, vy in [
            ("59", "60", ucx + 3.55, ucy - 3.55),
            ("68", "69", ucx - 0.40, ucy - 3.55),
        ]:
            pax, pay = self.pad_xy("U4", p_a)
            pbx, pby = self.pad_xy("U4", p_b)
            nax, nay = inward_neck(pax, pay)
            nbx, nby = inward_neck(pbx, pby)
            self.add_chain([(pax, pay), (nax, nay), (vx, vy)], pcbnew.F_Cu, "+3V3", width=0.20, locked=True)
            self.add_chain([(pbx, pby), (nbx, nby), (vx, vy)], pcbnew.F_Cu, "+3V3", width=0.20, locked=True)
            self.add_via(vx, vy, "+3V3", size=0.50, drill=0.25, locked=True)

        # Complete 0.60mm B.Cu +1V1 Core Ring around EP Pad 81 connecting Pins 10, 32, 51, 65 + C11 + C7!
        v10 = (ucx - 2.55, ucy - 0.20)
        v32 = (ucx + 0.60, ucy + 2.55)
        v51 = (ucx + 2.55, ucy - 0.45)
        v65 = (ucx + 2.15, ucy - 2.55)
        for pnum, (vx, vy) in [("10", v10), ("32", v32), ("51", v51), ("65", v65)]:
            px, py = self.pad_xy("U4", pnum)
            nx, ny = inward_neck(px, py)
            self.add_chain([(px, py), (nx, ny), (vx, vy)], pcbnew.F_Cu, "+1V1", width=0.20, locked=True)
            self.add_via(vx, vy, "+1V1", size=0.50, drill=0.25, locked=True)
        ring_pts = [
            (ucx - 2.55, ucy - 2.55),
            v65,
            (ucx + 2.55, ucy - 2.15),
            v51,
            (ucx + 2.55, ucy + 2.55),
            v32,
            (ucx - 2.55, ucy + 2.55),
            v10,
            (ucx - 2.55, ucy - 2.55),
        ]
        self.add_chain(ring_pts, pcbnew.B_Cu, "+1V1", width=0.60, locked=True)
        # Stitch C11 (+1V1 100nF decoupling cap) outward from each pad into the +1V1 B.Cu ring + local GND via!
        c11_1x, c11_1y = self.pad_xy("C11", "1")
        c11_2x, c11_2y = self.pad_xy("C11", "2")
        s1 = 0.90 if c11_1y > c11_2y else -0.90
        self.add_track(c11_1x, c11_1y, c11_1x, c11_1y + s1, pcbnew.F_Cu, "+1V1", width=0.50, locked=True)
        self.add_via(c11_1x, c11_1y + s1, "+1V1", size=0.50, drill=0.25, locked=True)
        self.add_chain([(c11_1x, c11_1y + s1), (ucx - 2.55, ucy + 2.55)], pcbnew.B_Cu, "+1V1", width=0.60, locked=True)
        self.add_track(c11_2x, c11_2y, c11_2x, c11_2y - s1, pcbnew.F_Cu, "GND", width=0.50, locked=True)
        self.add_via(c11_2x, c11_2y - s1, "GND", size=0.50, drill=0.25, locked=True)

        # 3. Zero-Via F.Cu 12 MHz Crystal Routing (U4.30 -> Y1.1 -> C13.2; U4.31 -> R7.1, R7.2 -> Y1.3 -> C14.1)
        p30x, p30y = self.pad_xy("U4", "30")
        p31x, p31y = self.pad_xy("U4", "31")
        y1_1x, y1_1y = self.pad_xy("Y1", "1")
        y1_2x, y1_2y = self.pad_xy("Y1", "2")
        y1_3x, y1_3y = self.pad_xy("Y1", "3")
        y1_4x, y1_4y = self.pad_xy("Y1", "4")
        c13_1x, c13_1y = self.pad_xy("C13", "1")
        c13_2x, c13_2y = self.pad_xy("C13", "2")
        r7_1x, r7_1y = self.pad_xy("R7", "1")
        r7_2x, r7_2y = self.pad_xy("R7", "2")
        c14_1x, c14_1y = self.pad_xy("C14", "1")
        c14_2x, c14_2y = self.pad_xy("C14", "2")

        self.add_chain(
            [(p30x, p30y), (p30x, 78.80), (96.50, 78.80), (96.50, y1_1y), (y1_1x, y1_1y)],
            pcbnew.F_Cu, "XIN", width=0.20, locked=True,
        )
        self.add_track(c13_2x, c13_2y, 96.50, y1_1y, pcbnew.F_Cu, "XIN", width=0.20, locked=True)
        self.add_chain(
            [(p31x, p31y), (p31x, 79.50), (r7_1x, r7_1y)],
            pcbnew.F_Cu, "XOUT_R", width=0.20, locked=True,
        )
        self.add_chain(
            [(r7_2x, r7_2y), (r7_2x, y1_3y), (y1_3x, y1_3y)],
            pcbnew.F_Cu, "XOUT", width=0.20, locked=True,
        )
        self.add_track(r7_2x, y1_3y, c14_1x, c14_1y, pcbnew.F_Cu, "XOUT", width=0.20, locked=True)

        # Local crystal GND vias
        self.add_track(c13_1x, c13_1y, c13_1x - 0.85, c13_1y, pcbnew.F_Cu, "GND", width=0.40, locked=True)
        self.add_via(c13_1x - 0.85, c13_1y, "GND", size=0.50, drill=0.25, locked=True)
        self.add_track(c14_2x, c14_2y, c14_2x + 0.85, c14_2y, pcbnew.F_Cu, "GND", width=0.40, locked=True)
        self.add_via(c14_2x + 0.85, c14_2y, "GND", size=0.50, drill=0.25, locked=True)
        self.add_track(y1_4x, y1_4y, y1_4x - 0.95, y1_4y, pcbnew.F_Cu, "GND", width=0.35, locked=True)
        self.add_via(y1_4x - 0.95, y1_4y, "GND", size=0.50, drill=0.25, locked=True)
        self.add_track(y1_2x, y1_2y, y1_2x + 0.95, y1_2y, pcbnew.F_Cu, "GND", width=0.35, locked=True)
        self.add_via(y1_2x + 0.95, y1_2y, "GND", size=0.50, drill=0.25, locked=True)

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
        add_text("50-PIN 2.54MM · USB-C · https://tinycomputers.io/ · REV 0.3", 101.5, 112.8, size=0.82, thick=0.13)

        # Pin-end legends matching authentic Right->Left chirality (Pin 49/50 LEFT, Pin 1/2 RIGHT!)
        add_text("PIN 49/50", 69.5, 104.8, size=0.82, thick=0.13)
        add_text("PIN 1/2 (+5V)", 130.5, 104.8, size=0.82, thick=0.13)
        add_text("PWR", 58.0, 114.2, size=0.80, thick=0.13, bold=True)
        add_text("CART", 65.0, 114.2, size=0.80, thick=0.13, bold=True)
        add_text("ERR", 72.0, 114.2, size=0.80, thick=0.13, bold=True)
        add_text("READ/EJECT", 139.0, 114.6, size=0.80, thick=0.13, bold=True)
        add_text("BOOT", 62.5, 52.0, size=0.80, thick=0.13, bold=True)
        add_text("USB-C (JES/PC)", 89.2, 52.0, size=0.80, thick=0.13)
        add_text("5V SAFE SWITCH", 124.0, 52.2, size=0.80, thick=0.13)
        add_text("3.3V<->5V ISOLATED Z80 BUS", 136.5, 72.0, size=0.80, thick=0.13)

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

        groups = defaultdict(list)
        for ref, m in sorted(self.bom_meta.items()):
            if ref.startswith("H"):
                continue
            key = (m["value"], m["footprint"], m["mfg"], m["mpn"], m["desc"], m["dnp"])
            groups[key].append(ref)

        bom_csv = os.path.join(FAB_DIR, "jes_sms_cart_dock_pcbway_bom.csv")
        with open(bom_csv, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow([
                "Item #", "Designator", "Quantity", "Manufacturer",
                "Mfg Part #", "Description / Value", "Package/Footprint",
                "Your Instructions / Notes",
            ])
            for idx, (key, refs) in enumerate(sorted(groups.items(), key=lambda x: (x[0][5], x[1][0])), 1):
                val, fp_str, mfg, mpn, desc, dnp = key
                note = "DNP - DO NOT POPULATE (User Hand-Solder Through-Hole)" if dnp else "Populate SMT (Top Side)"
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
        builder.add_inner_power_planes(fill=False)
        builder.write_project_and_fab_csvs()
        pcbnew.SaveBoard(pcb_path, builder.board)
        ok = pcbnew.ExportSpecctraDSN(builder.board, args.dsn)
        sanitize_and_harden_dsn(args.dsn)
        print(f"Prepared unrouted SMS Dock Rev 0.3 PCB & sanitized DSN ({ok}): {args.dsn}")
    elif args.stage == "finalize":
        board = pcbnew.LoadBoard(pcb_path)
        board.GetDesignSettings().SetAuxOrigin(pt(BX0, BY1))
        board.GetDesignSettings().SetGridOrigin(pt(BX0, BY1))
        board.GetDesignSettings().m_HoleClearance = mm(0.18)
        ok = pcbnew.ImportSpecctraSES(board, args.ses)
        print(f"Imported Freerouting SES ({ok}): {args.ses}")

        import sys as _sys
        _sys.path.insert(0, os.path.dirname(OUT_DIR))
        from power_widen_helper import widen_power_tracks, add_bcu_5v_cart_pour
        widen_power_tracks(board, POWER_NETS)
        add_bcu_5v_cart_pour(board, BX0, BY0, BX1, BY1, CORNER_R)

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
        print(f"Saved finalized 4-layer routed SMS Dock Rev 0.3 PCB: {pcb_path}")


if __name__ == "__main__":
    main()
