#!/usr/bin/env python3
"""
Programmatic KiCad 10 PCB Generator + Specctra DSN/SES Freerouting Pipeline
for the JES NES 72-Pin USB-C Cartridge Reader Dock (Rev 0.1).

Board: 124 mm x 68 mm, 4-layer (F.Cu / In1.Cu GND / In2.Cu +3V3 / B.Cu)
Single-sided Top-Only SMD for PCBWay Turnkey PCBA + 1 Hand-Soldered 72-Pin 2.50mm Vertical NES Slot.

Modes:
  --stage prepare   Build clean placed board + export .dsn
  --stage finalize  Import Freerouting .ses, pour 4-layer GND/+3V3 zones, save .kicad_pcb + PCBWay CSVs
"""

import argparse
import csv
import json
import math
import os
from collections import defaultdict
import pcbnew
import wx

wx.DisableAsserts()
_WX_APP = wx.App(False)

FP_DIR = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints"
OUT_DIR = os.path.dirname(os.path.abspath(__file__))
HW_DIR = os.path.dirname(OUT_DIR)
FAB_DIR = os.path.join(OUT_DIR, "fab", "pcbway")
# Project-relative so the board opens on any machine (KiCad expands ${KIPRJMOD})
MODEL_3D = "${KIPRJMOD}/../3dmodels/NES_72Pin_Slot_2.50mm.wrl"

# Board envelope: 124 mm x 68 mm (slightly wider than a 120mm NES cartridge for desktop stability)
BX0, BY0 = 40.0, 50.0
BW, BH = 124.0, 68.0
BX1, BY1 = BX0 + BW, BY0 + BH
CORNER_R = 3.0


def mm(val: float) -> int:
    return pcbnew.FromMM(float(val))


def to_mm(val: int) -> float:
    return pcbnew.ToMM(int(val))


def pt(x_mm: float, y_mm: float) -> pcbnew.VECTOR2I:
    return pcbnew.VECTOR2I(mm(x_mm), mm(y_mm))


class NESCartDockBuilder:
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

        ds = b.GetDesignSettings()
        ds.m_TrackMinWidth = mm(0.10)
        ds.m_MinClearance = mm(0.127)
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
        tb.SetTitle("JES NES 72-Pin USB-C Cartridge Reader Dock")
        tb.SetCompany("Joki Entertainment Systems / tinycomputers.io")
        tb.SetRevision("v0.1")
        tb.SetDate("2026-12-18")

        all_nets = [
            "GND", "+3V3", "+5V_VBUS", "+5V_CART", "+1V1", "VREG_LX",
            "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN", "USB_DP", "USB_DM",
            "XIN", "XOUT_R", "XOUT",
            "QSPI_SCLK", "QSPI_SD0", "QSPI_SD1", "QSPI_SD2", "QSPI_SD3",
            "QSPI_SS_N", "BOOTSEL_BTN_N", "RP_RUN",
            "CART_PWR_EN", "CART_FAULT_N", "CART_OE_N",
            "LATCH_OE_N_3V", "LATCH_OE_N",
            "CHR_DIR", "PRG_DIR",
            "LCLK_CHR_L", "LCLK_CHR_H", "LCLK_PRG_L", "LCLK_PRG_H",
            "BTN_ACTION_N",
            "PWR_LED_A", "LED_ACT_DRV", "LED_ACT_A", "LED_ERR_DRV", "LED_ERR_A",
            # RP2350B 3.3V-side buses
            *[f"LBUS{i}" for i in range(8)],
            *[f"MCU_CHR_D{i}" for i in range(8)],
            *[f"MCU_PRG_D{i}" for i in range(8)],
            "MCU_CHR_RD_N", "MCU_CHR_WR_N", "MCU_CIC_CLK",
            "MCU_PRG_CE_N", "MCU_PRG_RW", "MCU_M2", "MCU_NES_CLK",
            "MCU_IRQ_N", "MCU_CIRAM_A10", "MCU_CIRAM_CE_N", "MCU_CIC_MB",
            # 5V Cartridge-side buses
            *[f"NES_PRG_A{i}" for i in range(15)],
            *[f"NES_PRG_D{i}" for i in range(8)],
            *[f"NES_CHR_A{i}" for i in range(14)],
            *[f"NES_CHR_D{i}" for i in range(8)],
            "NES_CHR_NA13", "NES_CHR_RD_N", "NES_CHR_WR_N",
            "NES_CIRAM_A10", "NES_CIRAM_CE_N",
            "NES_PRG_CE_N", "NES_PRG_RW", "NES_M2", "NES_CLK", "NES_IRQ_N",
            "NES_CIC_RST", "NES_CIC_CLK", "NES_CIC_PAK", "NES_CIC_MB",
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

    def add_nes_72pin_slot(self, ref: str, cx: float, cy: float):
        """
        Custom parametric footprint for authentic 72-pin 2.50mm-pitch NES vertical slot.
        Row spacing: 5.00mm (bottom row y=+2.50mm = Pins 1..36 front-label side,
        top row y=-2.50mm = Pins 37..72 cart-back side, counting RIGHT-to-LEFT).
        """
        fp = pcbnew.FOOTPRINT(self.board)
        fp.SetFPID(pcbnew.LIB_ID("JES_Custom", "NES_72Pin_Slot_P2.50mm_Vertical"))
        fp.SetReference(ref)
        fp.SetValue("NES_72PIN_2.50MM")
        fp.SetDNP(True)
        fp.SetExcludedFromPosFiles(True)
        fp.Value().SetVisible(False)
        fp.Reference().SetTextSize(pcbnew.VECTOR2I(mm(0.90), mm(0.90)))
        fp.Reference().SetTextThickness(mm(0.14))
        fp.Reference().SetPosition(pt(-51.0, 0.0))

        pitch = 2.50
        half_span = 0.5 * 35 * pitch  # 43.75 mm
        row_half = 2.50  # 5.00 mm between rows

        for i in range(36):
            # Pin 1 is RIGHTMOST (+43.75), Pin 36 is LEFTMOST (-43.75)
            dx = half_span - i * pitch
            for pnum, dy in [(str(i + 1), +row_half), (str(i + 37), -row_half)]:
                pad = pcbnew.PAD(fp)
                pad.SetNumber(pnum)
                pad.SetAttribute(pcbnew.PAD_ATTRIB_PTH)
                pad.SetShape(pcbnew.PAD_SHAPE_RECT if pnum in ("1", "36") else pcbnew.PAD_SHAPE_CIRCLE)
                pad.SetSize(pcbnew.VECTOR2I(mm(1.65), mm(1.65)))
                pad.SetDrillSize(pcbnew.VECTOR2I(mm(1.00), mm(1.00)))
                pad.SetLayerSet(pad.PTHMask())
                pad.SetPosition(pt(dx, dy))
                fp.Add(pad)

        # Silkscreen & Courtyard outlines matching 97.0 x 9.8 mm vertical PBT housing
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

        add_rect(pcbnew.F_SilkS, 48.6, 5.0, 0.16)
        add_rect(pcbnew.F_Fab, 48.5, 4.9, 0.12)
        add_rect(pcbnew.F_CrtYd, 49.0, 5.4, 0.05)

        fp.SetPosition(pt(cx, cy))

        # Attach custom dimensionally accurate 3D VRML model
        m3d = pcbnew.FP_3DMODEL()
        m3d.m_Filename = MODEL_3D
        m3d.m_Scale = pcbnew.VECTOR3D(1.0, 1.0, 1.0)
        m3d.m_Offset = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        m3d.m_Rotation = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        m3d.m_Show = True
        fp.Models().push_back(m3d)

        self.board.Add(fp)
        self.footprints[ref] = fp
        self.bom_meta[ref] = {
            "ref": ref,
            "value": "NES_72PIN_2.50MM",
            "footprint": "JES_Custom:NES_72Pin_Slot_P2.50mm_Vertical",
            "mfg": "Generic / RetroStage",
            "mpn": "NES-72PIN-2.50MM-VERT",
            "desc": "72-Pin 2.50mm Pitch Vertical NES Cartridge Card-Edge Slot (USER SOLDER)",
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

    def populate_components(self):
        # 1. Mechanical M3 Corner Mounting Holes
        for ref, mx, my in [
            ("H1", 44.8, 54.8), ("H2", 159.2, 54.8),
            ("H3", 44.8, 113.2), ("H4", 159.2, 113.2),
        ]:
            self.place_fp(ref, "M3", "MountingHole", "MountingHole_3.2mm_M3_Pad", mx, my, dnp=True, hide_ref=True)
            self.bind(ref, {"1": "GND"})

        # 2. Rear-Edge USB-C Receptacle (J_USB) + CC Pull-Downs + ESD + 27R Series
        self.place_fp(
            "J_USB", "USB_C_DOCK", "Connector_USB", "USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal",
            102.0, 53.6, 180.0,
            mfg="GCT", mpn="USB4105-GF-A",
            desc="USB Type-C 16-Pin USB 2.0 Top-Mount SMD Receptacle",
            ref_offset=(-8.2, 0.8),
        )
        self.bind("J_USB", {
            "A1": "GND", "B1": "GND", "A12": "GND", "B12": "GND", "SH": "GND",
            "A4": "+5V_VBUS", "B4": "+5V_VBUS", "A9": "+5V_VBUS", "B9": "+5V_VBUS",
            "A5": "USB_CC1", "B5": "USB_CC2",
            "A6": "USB_DP_CONN", "B6": "USB_DP_CONN",
            "A7": "USB_DM_CONN", "B7": "USB_DM_CONN",
            "A8": "NC", "B8": "NC",
        })
        self.place_fp("R1", "5.1k", "Resistor_SMD", "R_0603_1608Metric", 94.6, 58.0, 0, mfg="Yageo", mpn="RC0603FR-075K1L", desc="RES 5.1K 1% 0603 USB-C CC1", ref_offset=(0, 1.4))
        self.bind("R1", {"1": "GND", "2": "USB_CC1"})
        self.place_fp("R2", "5.1k", "Resistor_SMD", "R_0603_1608Metric", 109.4, 58.0, 0, mfg="Yageo", mpn="RC0603FR-075K1L", desc="RES 5.1K 1% 0603 USB-C CC2", ref_offset=(0, 1.4))
        self.bind("R2", {"1": "USB_CC2", "2": "GND"})

        self.place_fp("U3", "USBLC6-2SC6", "Package_TO_SOT_SMD", "SOT-23-6", 102.0, 61.0, 0, mfg="STMicroelectronics", mpn="USBLC6-2SC6", desc="USB 2.0 Low-Cap ESD Protection SOT-23-6", ref_offset=(-3.4, 0))
        self.bind("U3", {
            "1": "USB_DM_CONN", "2": "GND", "3": "USB_DP_CONN",
            "4": "USB_DP_CONN", "5": "+5V_VBUS", "6": "USB_DM_CONN",
        })
        self.place_fp("R3", "27R", "Resistor_SMD", "R_0603_1608Metric", 100.2, 64.8, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB DM", ref_offset=(-1.6, 0))
        self.bind("R3", {"1": "USB_DM_CONN", "2": "USB_DM"})
        self.place_fp("R4", "27R", "Resistor_SMD", "R_0603_1608Metric", 103.8, 64.8, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB DP", ref_offset=(1.6, 0))
        self.bind("R4", {"1": "USB_DP_CONN", "2": "USB_DP"})

        # 3. 3.3V LDO (U1: AP2112K-3.3) on Rear-Left
        self.place_fp("U1", "AP2112K-3.3", "Package_TO_SOT_SMD", "SOT-23-5", 85.0, 56.0, 0, mfg="Diodes Incorporated", mpn="AP2112K-3.3TRG1", desc="3.3V 600mA Low-Dropout Regulator SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U1", {"1": "+5V_VBUS", "2": "GND", "3": "+5V_VBUS", "4": "NC", "5": "+3V3"})
        self.place_fp("C1", "10uF", "Capacitor_SMD", "C_0805_2012Metric", 85.0, 60.5, 0, mfg="Samsung", mpn="CL21A106KAYNNNE", desc="CAP CER 10UF 25V X5R 0805", ref_offset=(0, 1.7))
        self.bind("C1", {"1": "+5V_VBUS", "2": "GND"})
        self.place_fp("C2", "10uF", "Capacitor_SMD", "C_0805_2012Metric", 79.0, 56.0, 90, mfg="Samsung", mpn="CL21A106KAYNNNE", desc="CAP CER 10UF 25V X5R 0805", ref_offset=(-1.8, 0))
        self.bind("C2", {"1": "+3V3", "2": "GND"})
        self.place_fp("C3", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 79.0, 60.5, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, 1.4))
        self.bind("C3", {"1": "+3V3", "2": "GND"})

        # 4. Smart 5V 1A Cartridge Power Switch (U2: AP2171WG-7) on Rear-Right
        self.place_fp("U2", "AP2171WG-7", "Package_TO_SOT_SMD", "SOT-23-5", 121.0, 56.5, 0, mfg="Diodes Incorporated", mpn="AP2171WG-7", desc="5V 1A Current-Limited Cartridge Power Switch SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U2", {"1": "+5V_CART", "2": "GND", "3": "CART_FAULT_N", "4": "CART_PWR_EN", "5": "+5V_VBUS"})
        self.place_fp("C4", "10uF", "Capacitor_SMD", "C_0805_2012Metric", 115.2, 56.5, 90, mfg="Samsung", mpn="CL21A106KAYNNNE", desc="CAP CER 10UF 25V X5R 0805", ref_offset=(-1.8, 0))
        self.bind("C4", {"1": "+5V_VBUS", "2": "GND"})
        self.place_fp("C5", "22uF", "Capacitor_SMD", "C_0805_2012Metric", 127.0, 56.5, 90, mfg="Murata", mpn="GRM21BR61C226ME44L", desc="CAP CER 22UF 16V X5R 0805 +5V_CART", ref_offset=(1.8, 0))
        self.bind("C5", {"1": "+5V_CART", "2": "GND"})
        self.place_fp("C6", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 132.5, 56.5, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(1.6, 0))
        self.bind("C6", {"1": "+5V_CART", "2": "GND"})
        self.place_fp("R5", "10k", "Resistor_SMD", "R_0603_1608Metric", 121.0, 61.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 CART_PWR_EN PD", ref_offset=(0, 1.4))
        self.bind("R5", {"1": "CART_PWR_EN", "2": "GND"})
        self.place_fp("R6", "10k", "Resistor_SMD", "R_0603_1608Metric", 127.5, 61.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 CART_FAULT_N PU", ref_offset=(0, 1.4))
        self.bind("R6", {"1": "CART_FAULT_N", "2": "+3V3"})

        # 5. Rear-Left BOOTSEL Tactile Button + QSPI Flash (U5: W25Q32JVSSIQ)
        self.place_fp("SW1", "BOOTSEL", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 63.0, 56.8, 0, mfg="C&K", mpn="KSC621J LFS", desc="Tactile Switch SPST-NO SMD 6.2x6.2mm BOOTSEL", ref_offset=(0, 4.7))
        self.bind("SW1", {"1": "BOOTSEL_BTN_N", "2": "GND"})
        self.place_fp("R11", "1k", "Resistor_SMD", "R_0603_1608Metric", 70.5, 56.8, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 BOOTSEL", ref_offset=(0, -1.4))
        self.bind("R11", {"1": "QSPI_SS_N", "2": "BOOTSEL_BTN_N"})

        self.place_fp("U5", "W25Q32JVSSIQ", "Package_SO", "SOIC-8_5.3x5.3mm_P1.27mm", 82.0, 71.0, 0.0, mfg="Winbond", mpn="W25Q32JVSSIQ", desc="32Mbit (4MB) 3.3V Quad-SPI NOR Flash SOIC-8 208mil", ref_offset=(0.0, -3.7))
        self.bind("U5", {
            "1": "QSPI_SS_N", "2": "QSPI_SD1", "3": "QSPI_SD2", "4": "GND",
            "5": "QSPI_SD0", "6": "QSPI_SCLK", "7": "QSPI_SD3", "8": "+3V3",
        })
        self.place_fp("C10", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 82.0, 65.5, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -1.4))
        self.bind("C10", {"1": "+3V3", "2": "GND"})
        self.place_fp("R10", "10k", "Resistor_SMD", "R_0603_1608Metric", 75.5, 71.0, 90, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 QSPI_SS PU", ref_offset=(-2.4, 0))
        self.bind("R10", {"1": "QSPI_SS_N", "2": "+3V3"})

        # 6. U4: Raspberry Pi RP2350B (QFN-80 at 0 deg: USB+QSPI top, CHR left, PRG right!)
        u4_fp = self.place_fp(
            "U4", "RP2350B", "Package_DFN_QFN", "QFN-80-1EP_10x10mm_P0.4mm_EP3.4x3.4mm",
            102.0, 73.0, 0.0,
            mfg="Raspberry Pi", mpn="SC1632",
            desc="RP2350B Dual Cortex-M33 / Hazard3 150MHz+ 48-GPIO MCU QFN-80",
            ref_offset=(7.2, -5.0),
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
            # GPIO4..7 (CHR_D4..7)
            "1": "MCU_CHR_D4", "2": "MCU_CHR_D5", "3": "MCU_CHR_D6", "4": "MCU_CHR_D7",
            "5": "+3V3",
            # GPIO8..15 (LBUS0..7 shared 8-bit address latch bus)
            "6": "LBUS0", "7": "LBUS1", "8": "LBUS2", "9": "LBUS3",
            "10": "+1V1",
            "11": "LBUS4", "12": "LBUS5", "13": "LBUS6", "14": "LBUS7",
            "15": "+3V3",
            # GPIO16..23 (Fast direct control outputs via U6)
            "16": "MCU_CHR_RD_N", "17": "MCU_CHR_WR_N", "18": "MCU_CIC_CLK", "19": "LATCH_OE_N_3V",
            "20": "MCU_PRG_CE_N", "21": "MCU_PRG_RW", "22": "MCU_M2", "23": "MCU_NES_CLK",
            "24": "+3V3",
            # GPIO24..27 (4x Latch Clocks)
            "25": "LCLK_CHR_L", "26": "LCLK_CHR_H", "27": "LCLK_PRG_L", "28": "LCLK_PRG_H",
            "29": "+3V3",
            "30": "XIN", "31": "XOUT_R", "32": "+1V1",
            "33": "NC", "34": "NC", "35": "RP_RUN",
            # GPIO28..32 (Bus direction, OE, Power Switch)
            "36": "CHR_DIR", "37": "PRG_DIR", "38": "CART_OE_N", "39": "CART_PWR_EN", "40": "CART_FAULT_N",
            "41": "+3V3",
            # GPIO33..39 (4 Sense Inputs + Button + LEDs)
            "42": "MCU_IRQ_N", "43": "MCU_CIRAM_A10", "44": "MCU_CIRAM_CE_N", "45": "MCU_CIC_MB",
            "46": "BTN_ACTION_N", "47": "LED_ACT_DRV", "48": "LED_ERR_DRV",
            # GPIO40..47 (PRG_D0..7)
            "49": "MCU_PRG_D0", "50": "+3V3", "51": "+1V1",
            "52": "MCU_PRG_D1", "53": "MCU_PRG_D2", "54": "MCU_PRG_D3", "55": "MCU_PRG_D4",
            "56": "MCU_PRG_D5", "57": "MCU_PRG_D6", "58": "MCU_PRG_D7",
            "59": "+3V3", "60": "+3V3",
            "61": "+3V3", "62": "GND", "63": "VREG_LX", "64": "+3V3", "65": "+1V1",
            "66": "USB_DM", "67": "USB_DP", "68": "+3V3", "69": "+3V3",
            "70": "QSPI_SD3", "71": "QSPI_SCLK", "72": "QSPI_SD0", "73": "QSPI_SD2",
            "74": "QSPI_SD1", "75": "QSPI_SS_N", "76": "+3V3",
            # GPIO0..3 (CHR_D0..3)
            "77": "MCU_CHR_D0", "78": "MCU_CHR_D1", "79": "MCU_CHR_D2", "80": "MCU_CHR_D3",
            "81": "GND",
        })

        # RP2350B 1.1V Core Regulator Inductor + Decoupling
        self.place_fp("L1", "3.3uH", "Inductor_SMD", "L_Cenker_CKCS201610", 112.5, 67.5, 0, mfg="Murata", mpn="LQM2MPN3R3MG0L", desc="IND 3.3UH 1.2A 0806 SHIELDED", ref_offset=(2.5, 0))
        self.bind("L1", {"1": "+1V1", "2": "VREG_LX"})
        self.place_fp("C7", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 112.5, 64.2, 0, mfg="Murata", mpn="GRM188R61C475KAAJD", desc="CAP CER 4.7UF 16V X5R 0603", ref_offset=(0, -1.4))
        self.bind("C7", {"1": "GND", "2": "+1V1"})
        self.place_fp("C8", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 112.5, 70.8, 0, mfg="Murata", mpn="GRM188R61C475KAAJD", desc="CAP CER 4.7UF 16V X5R 0603", ref_offset=(2.5, 0))
        self.bind("C8", {"1": "GND", "2": "+3V3"})
        self.place_fp("C9", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 93.5, 67.5, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(-1.5, 0))
        self.bind("C9", {"1": "+3V3", "2": "GND"})
        self.place_fp("C11", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 93.5, 76.5, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(-1.5, 0))
        self.bind("C11", {"1": "+1V1", "2": "GND"})
        self.place_fp("C12", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 112.5, 76.5, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(2.4, 0))
        self.bind("C12", {"1": "+3V3", "2": "GND"})

        # 12 MHz Crystal Y1 directly below RP2350B XIN/XOUT (Pins 30/31)
        self.place_fp("Y1", "12MHz", "Crystal", "Crystal_SMD_3225-4Pin_3.2x2.5mm", 102.0, 81.8, 0, mfg="Abracon", mpn="ABM8-272-T3", desc="XTAL 12.000MHZ 10PF SMD 3225 (RP2350 Certified)", ref_offset=(0, 2.7))
        self.bind("Y1", {"1": "XIN", "2": "GND", "3": "XOUT", "4": "GND"})
        self.place_fp("R7", "1k", "Resistor_SMD", "R_0603_1608Metric", 106.5, 81.8, 90, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", ref_offset=(1.6, 0))
        self.bind("R7", {"1": "XOUT_R", "2": "XOUT"})
        self.place_fp("C13", "15pF", "Capacitor_SMD", "C_0603_1608Metric", 97.4, 80.5, 0, mfg="Murata", mpn="GRM1885C1H150JA01D", desc="CAP CER 15PF 50V C0G 0603", ref_offset=(-2.4, 0))
        self.bind("C13", {"1": "XIN", "2": "GND"})
        self.place_fp("C14", "15pF", "Capacitor_SMD", "C_0603_1608Metric", 97.4, 83.2, 0, mfg="Murata", mpn="GRM1885C1H150JA01D", desc="CAP CER 15PF 50V C0G 0603", ref_offset=(-2.4, 0))
        self.bind("C14", {"1": "XOUT", "2": "GND"})
        self.place_fp("R8", "10k", "Resistor_SMD", "R_0603_1608Metric", 111.5, 81.8, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 RP_RUN PU", ref_offset=(0, -1.4))
        self.bind("R8", {"1": "RP_RUN", "2": "+3V3"})
        self.place_fp("R9", "10k", "Resistor_SMD", "R_0603_1608Metric", 117.5, 81.8, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 CART_OE_N PU", ref_offset=(0, -1.4))
        self.bind("R9", {"1": "CART_OE_N", "2": "+3V3"})

        # 7. Horizontal Level-Shifter & Latch Bank (Y = 89.2, rot=-90 deg: 3.3V TOP, 5V CART BOTTOM!)
        # U7: CHR_D0..7 Bidir (SN74LVC8T245PW)
        self.place_fp("U7", "SN74LVC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 52.0, 89.2, -90.0, mfg="Texas Instruments", mpn="SN74LVC8T245PW", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (CHR_D)", ref_offset=(0, -4.6))
        self.bind("U7", {
            "1": "+3V3", "2": "CHR_DIR",
            "3": "MCU_CHR_D0", "4": "MCU_CHR_D1", "5": "MCU_CHR_D2", "6": "MCU_CHR_D3",
            "7": "MCU_CHR_D4", "8": "MCU_CHR_D5", "9": "MCU_CHR_D6", "10": "MCU_CHR_D7",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "NES_CHR_D7", "15": "NES_CHR_D6", "16": "NES_CHR_D5", "17": "NES_CHR_D4",
            "18": "NES_CHR_D3", "19": "NES_CHR_D2", "20": "NES_CHR_D1", "21": "NES_CHR_D0",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        # U8: CHR_A0..7 5V Latch (SN74AHCT574PW)
        self.place_fp("U8", "SN74AHCT574PW", "Package_SO", "TSSOP-20_4.4x6.5mm_P0.65mm", 65.5, 89.2, -90.0, mfg="Texas Instruments", mpn="SN74AHCT574PW", desc="Octal D-Type 3-State Flip-Flop 5V TTL-In TSSOP-20 (CHR_A_LO)", ref_offset=(0, -4.6))
        self.bind("U8", {
            "1": "LATCH_OE_N",
            "2": "LBUS0", "3": "LBUS1", "4": "LBUS2", "5": "LBUS3",
            "6": "LBUS4", "7": "LBUS5", "8": "LBUS6", "9": "LBUS7",
            "10": "GND", "11": "LCLK_CHR_L",
            "12": "NES_CHR_A7", "13": "NES_CHR_A6", "14": "NES_CHR_A5", "15": "NES_CHR_A4",
            "16": "NES_CHR_A3", "17": "NES_CHR_A2", "18": "NES_CHR_A1", "19": "NES_CHR_A0",
            "20": "+5V_CART",
        })

        # U9: CHR_A8..13 + CHR_/A13 + CIC_RST 5V Latch (SN74AHCT574PW)
        self.place_fp("U9", "SN74AHCT574PW", "Package_SO", "TSSOP-20_4.4x6.5mm_P0.65mm", 78.5, 89.2, -90.0, mfg="Texas Instruments", mpn="SN74AHCT574PW", desc="Octal D-Type 3-State Flip-Flop 5V TTL-In TSSOP-20 (CHR_A_HI)", ref_offset=(0, -4.6))
        self.bind("U9", {
            "1": "LATCH_OE_N",
            "2": "LBUS0", "3": "LBUS1", "4": "LBUS2", "5": "LBUS3",
            "6": "LBUS4", "7": "LBUS5", "8": "LBUS6", "9": "LBUS7",
            "10": "GND", "11": "LCLK_CHR_H",
            "12": "NES_CIC_RST", "13": "NES_CHR_NA13", "14": "NES_CHR_A13", "15": "NES_CHR_A12",
            "16": "NES_CHR_A11", "17": "NES_CHR_A10", "18": "NES_CHR_A9", "19": "NES_CHR_A8",
            "20": "+5V_CART",
        })

        # U13: 5V -> 3.3V Sense Inputs (SN74LVC8T245PW, DIR = GND)
        self.place_fp("U13", "SN74LVC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 92.5, 89.2, -90.0, mfg="Texas Instruments", mpn="SN74LVC8T245PW", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (SENSE IN)", ref_offset=(0, -4.6))
        self.bind("U13", {
            "1": "+3V3", "2": "GND",
            "3": "MCU_IRQ_N", "4": "MCU_CIRAM_A10", "5": "MCU_CIRAM_CE_N", "6": "MCU_CIC_MB",
            "7": "NC", "8": "NC", "9": "NC", "10": "NC",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "GND", "15": "GND", "16": "GND", "17": "GND",
            "18": "NES_CIC_MB", "19": "NES_CIRAM_CE_N", "20": "NES_CIRAM_A10", "21": "NES_IRQ_N",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        # U6: Fast 3.3V -> 5V Direct Control & Clocks (SN74LVC8T245PW, DIR = +3V3)
        self.place_fp("U6", "SN74LVC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 107.0, 89.2, -90.0, mfg="Texas Instruments", mpn="SN74LVC8T245PW", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (CTRL OUT)", ref_offset=(0, -4.6))
        self.bind("U6", {
            "1": "+3V3", "2": "+3V3",
            "3": "MCU_CHR_RD_N", "4": "MCU_CHR_WR_N", "5": "MCU_CIC_CLK", "6": "LATCH_OE_N_3V",
            "7": "MCU_PRG_CE_N", "8": "MCU_PRG_RW", "9": "MCU_M2", "10": "MCU_NES_CLK",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "NES_CLK", "15": "NES_M2", "16": "NES_PRG_RW", "17": "NES_PRG_CE_N",
            "18": "LATCH_OE_N", "19": "NES_CIC_CLK", "20": "NES_CHR_WR_N", "21": "NES_CHR_RD_N",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        # U10: PRG_A0..7 5V Latch (SN74AHCT574PW)
        self.place_fp("U10", "SN74AHCT574PW", "Package_SO", "TSSOP-20_4.4x6.5mm_P0.65mm", 121.0, 89.2, -90.0, mfg="Texas Instruments", mpn="SN74AHCT574PW", desc="Octal D-Type 3-State Flip-Flop 5V TTL-In TSSOP-20 (PRG_A_LO)", ref_offset=(0, -4.6))
        self.bind("U10", {
            "1": "LATCH_OE_N",
            "2": "LBUS0", "3": "LBUS1", "4": "LBUS2", "5": "LBUS3",
            "6": "LBUS4", "7": "LBUS5", "8": "LBUS6", "9": "LBUS7",
            "10": "GND", "11": "LCLK_PRG_L",
            "12": "NES_PRG_A7", "13": "NES_PRG_A6", "14": "NES_PRG_A5", "15": "NES_PRG_A4",
            "16": "NES_PRG_A3", "17": "NES_PRG_A2", "18": "NES_PRG_A1", "19": "NES_PRG_A0",
            "20": "+5V_CART",
        })

        # U11: PRG_A8..14 + CIC_TO_PAK 5V Latch (SN74AHCT574PW)
        self.place_fp("U11", "SN74AHCT574PW", "Package_SO", "TSSOP-20_4.4x6.5mm_P0.65mm", 134.0, 89.2, -90.0, mfg="Texas Instruments", mpn="SN74AHCT574PW", desc="Octal D-Type 3-State Flip-Flop 5V TTL-In TSSOP-20 (PRG_A_HI)", ref_offset=(0, -4.6))
        self.bind("U11", {
            "1": "LATCH_OE_N",
            "2": "LBUS0", "3": "LBUS1", "4": "LBUS2", "5": "LBUS3",
            "6": "LBUS4", "7": "LBUS5", "8": "LBUS6", "9": "LBUS7",
            "10": "GND", "11": "LCLK_PRG_H",
            "12": "NES_CIC_PAK", "13": "NES_PRG_A14", "14": "NES_PRG_A13", "15": "NES_PRG_A12",
            "16": "NES_PRG_A11", "17": "NES_PRG_A10", "18": "NES_PRG_A9", "19": "NES_PRG_A8",
            "20": "+5V_CART",
        })

        # U12: PRG_D0..7 Bidir (SN74LVC8T245PW)
        self.place_fp("U12", "SN74LVC8T245PW", "Package_SO", "TSSOP-24_4.4x7.8mm_P0.65mm", 148.5, 89.2, -90.0, mfg="Texas Instruments", mpn="SN74LVC8T245PW", desc="8-Bit Dual-Supply Bus Transceiver Ioff TSSOP-24 (PRG_D)", ref_offset=(0, -4.6))
        self.bind("U12", {
            "1": "+3V3", "2": "PRG_DIR",
            "3": "MCU_PRG_D0", "4": "MCU_PRG_D1", "5": "MCU_PRG_D2", "6": "MCU_PRG_D3",
            "7": "MCU_PRG_D4", "8": "MCU_PRG_D5", "9": "MCU_PRG_D6", "10": "MCU_PRG_D7",
            "11": "GND", "12": "GND", "13": "GND",
            "14": "NES_PRG_D7", "15": "NES_PRG_D6", "16": "NES_PRG_D5", "17": "NES_PRG_D4",
            "18": "NES_PRG_D3", "19": "NES_PRG_D2", "20": "NES_PRG_D1", "21": "NES_PRG_D0",
            "22": "CART_OE_N", "23": "+5V_CART", "24": "+5V_CART",
        })

        # Decoupling Caps for the 8 TSSOP ICs + 5V Pull-ups (open-drain /IRQ, LATCH_OE_N, CIC_MB)
        dec_caps = [
            ("C15", 58.8, 89.2, "+5V_CART"),
            ("C16", 72.0, 89.2, "+5V_CART"),
            ("C17", 85.2, 89.2, "+3V3"),
            ("C18", 99.8, 89.2, "+5V_CART"),
            ("C19", 114.2, 89.2, "+3V3"),
            ("C21", 127.5, 89.2, "+5V_CART"),
            ("C22", 141.0, 89.2, "+5V_CART"),
            ("C23", 155.8, 89.2, "+3V3"),
        ]
        for cref, cx, cy, net in dec_caps:
            self.place_fp(cref, "100nF", "Capacitor_SMD", "C_0603_1608Metric", cx, cy, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc=f"CAP CER 100NF 50V X7R 0603 ({net})", hide_ref=True)
            self.bind(cref, {"1": net, "2": "GND"})

        # Local +5V_CART 22uF bulk capacitor right next to J_NES Pin 36 (+5V_CART)
        self.place_fp("C20", "22uF", "Capacitor_SMD", "C_0805_2012Metric", 48.0, 99.5, 90, mfg="Murata", mpn="GRM21BR61C226ME44L", desc="CAP CER 22UF 16V X5R 0805 SLOT +5V_CART", ref_offset=(0.0, -2.5))
        self.bind("C20", {"1": "+5V_CART", "2": "GND"})

        # 5V-side safety pull-ups / pull-downs (placed cleanly above TSSOP row)
        self.place_fp("R12", "10k", "Resistor_SMD", "R_0603_1608Metric", 126.0, 81.8, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 LATCH_OE_N +5V PU", ref_offset=(0, -1.4))
        self.bind("R12", {"1": "LATCH_OE_N", "2": "+5V_CART"})
        self.place_fp("R13", "4.7k", "Resistor_SMD", "R_0603_1608Metric", 133.0, 81.8, 0, mfg="Yageo", mpn="RC0603FR-074K7L", desc="RES 4.7K 1% 0603 NES /IRQ PU", ref_offset=(0, -1.4))
        self.bind("R13", {"1": "NES_IRQ_N", "2": "+5V_CART"})
        self.place_fp("R14", "47k", "Resistor_SMD", "R_0603_1608Metric", 140.0, 81.8, 0, mfg="Yageo", mpn="RC0603FR-0747KL", desc="RES 47K 1% 0603 CIC_MB PD", ref_offset=(0, -1.4))
        self.bind("R14", {"1": "NES_CIC_MB", "2": "GND"})

        # 8. Authentic 72-Pin 2.50mm Vertical NES Cartridge Slot (DNP / User Hand-Solder)
        self.add_nes_72pin_slot("J_NES", 102.0, 101.0)
        self.bind("J_NES", {
            # Bottom row (Front Label Side, Right->Left: Pins 1..36)
            "1": "GND",
            "2": "NES_PRG_A11", "3": "NES_PRG_A10", "4": "NES_PRG_A9", "5": "NES_PRG_A8",
            "6": "NES_PRG_A7", "7": "NES_PRG_A6", "8": "NES_PRG_A5", "9": "NES_PRG_A4",
            "10": "NES_PRG_A3", "11": "NES_PRG_A2", "12": "NES_PRG_A1", "13": "NES_PRG_A0",
            "14": "NES_PRG_RW", "15": "NES_IRQ_N",
            "16": "NC", "17": "NC", "18": "NC", "19": "NC", "20": "NC",
            "21": "NES_CHR_RD_N", "22": "NES_CIRAM_A10",
            "23": "NES_CHR_A6", "24": "NES_CHR_A5", "25": "NES_CHR_A4", "26": "NES_CHR_A3",
            "27": "NES_CHR_A2", "28": "NES_CHR_A1", "29": "NES_CHR_A0",
            "30": "NES_CHR_D0", "31": "NES_CHR_D1", "32": "NES_CHR_D2", "33": "NES_CHR_D3",
            "34": "NES_CIC_PAK", "35": "NES_CIC_MB", "36": "+5V_CART",
            # Top row (Cart Back Side, Right->Left: Pins 37..72)
            "37": "NES_CLK", "38": "NES_M2",
            "39": "NES_PRG_A12", "40": "NES_PRG_A13", "41": "NES_PRG_A14",
            "42": "NES_PRG_D7", "43": "NES_PRG_D6", "44": "NES_PRG_D5", "45": "NES_PRG_D4",
            "46": "NES_PRG_D3", "47": "NES_PRG_D2", "48": "NES_PRG_D1", "49": "NES_PRG_D0",
            "50": "NES_PRG_CE_N",
            "51": "NC", "52": "NC", "53": "NC", "54": "NC", "55": "NC",
            "56": "NES_CHR_WR_N", "57": "NES_CIRAM_CE_N", "58": "NES_CHR_NA13",
            "59": "NES_CHR_A7", "60": "NES_CHR_A8", "61": "NES_CHR_A9",
            "62": "NES_CHR_A11", "63": "NES_CHR_A10", "64": "NES_CHR_A12", "65": "NES_CHR_A13",
            "66": "NES_CHR_D7", "67": "NES_CHR_D6", "68": "NES_CHR_D5", "69": "NES_CHR_D4",
            "70": "NES_CIC_RST", "71": "NES_CIC_CLK", "72": "GND",
        })

        # 9. Front-Edge Status LEDs (PWR Green, CART Cyan, FAULT Red) + READ/EJECT Button
        self.place_fp("D1", "PWR_GRN", "LED_SMD", "LED_0603_1608Metric", 56.5, 113.0, 0, mfg="Lite-On", mpn="LTST-C191KGKT", desc="LED GREEN 0603 USB POWER", ref_offset=(0, -1.5))
        self.bind("D1", {"1": "GND", "2": "PWR_LED_A"})
        self.place_fp("R15", "1k", "Resistor_SMD", "R_0603_1608Metric", 56.5, 109.2, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", hide_ref=True)
        self.bind("R15", {"1": "PWR_LED_A", "2": "+3V3"})

        self.place_fp("D2", "CART_CYN", "LED_SMD", "LED_0603_1608Metric", 64.0, 113.0, 0, mfg="Lite-On", mpn="LTST-C191TBKT", desc="LED CYAN/BLUE 0603 CART ACTIVE", ref_offset=(0, -1.5))
        self.bind("D2", {"1": "GND", "2": "LED_ACT_A"})
        self.place_fp("R16", "1k", "Resistor_SMD", "R_0603_1608Metric", 64.0, 109.2, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", hide_ref=True)
        self.bind("R16", {"1": "LED_ACT_A", "2": "LED_ACT_DRV"})

        self.place_fp("D3", "ERR_RED", "LED_SMD", "LED_0603_1608Metric", 71.5, 113.0, 0, mfg="Lite-On", mpn="LTST-C191KRKT", desc="LED RED 0603 OVERCURRENT FAULT", ref_offset=(0, -1.5))
        self.bind("D3", {"1": "GND", "2": "LED_ERR_A"})
        self.place_fp("R17", "1k", "Resistor_SMD", "R_0603_1608Metric", 71.5, 109.2, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", hide_ref=True)
        self.bind("R17", {"1": "LED_ERR_A", "2": "LED_ERR_DRV"})

        self.place_fp("SW2", "READ_EJECT", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 148.0, 112.2, 0, mfg="C&K", mpn="KSC621J LFS", desc="Tactile Switch SPST-NO SMD 6.2x6.2mm READ/EJECT", ref_offset=(-6.2, 0))
        self.bind("SW2", {"1": "BTN_ACTION_N", "2": "GND"})
        self.place_fp("R18", "10k", "Resistor_SMD", "R_0603_1608Metric", 139.0, 112.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 BTN_ACTION PU", hide_ref=True)
        self.bind("R18", {"1": "BTN_ACTION_N", "2": "+3V3"})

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
        add_text("FRONT LABEL THIS SIDE", 102.0, 108.3, size=0.95, thick=0.15, bold=True)
        add_text("JES NES CARTRIDGE READER DOCK", 102.0, 111.8, size=1.30, thick=0.20, bold=True)
        add_text("72-PIN 2.50MM · USB-C J_ACC / HOST · tinycomputers.io · REV 0.1", 102.0, 114.8, size=0.80, thick=0.13)

        # Pin-end legends & UI labels
        add_text("PIN 36 (+5V)", 53.5, 107.2, size=0.80, thick=0.13)
        add_text("PIN 1 (GND)", 150.5, 107.2, size=0.80, thick=0.13)
        add_text("PWR", 56.5, 116.2, size=0.80, thick=0.13, bold=True)
        add_text("CART", 64.0, 116.2, size=0.80, thick=0.13, bold=True)
        add_text("ERR", 71.5, 116.2, size=0.80, thick=0.13, bold=True)
        add_text("READ/EJECT", 148.0, 116.8, size=0.80, thick=0.13, bold=True)
        add_text("BOOT", 63.0, 52.0, size=0.80, thick=0.13, bold=True)
        add_text("USB-C (JES/PC)", 92.0, 52.0, size=0.80, thick=0.13)
        add_text("5V SAFE SWITCH", 125.0, 52.2, size=0.80, thick=0.13)
        add_text("3.3V<->5V ISOLATED PRG + CHR LEVEL SHIFTERS", 145.0, 71.5, size=0.80, thick=0.13)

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
            outline = zone.Outline()
            outline.NewOutline()
            for px, py in poly_pts:
                outline.Append(mm(px), mm(py))
            self.board.Add(zone)

        if fill:
            pcbnew.ZONE_FILLER(self.board).Fill(self.board.Zones())

    def write_project_and_fab_csvs(self):
        os.makedirs(FAB_DIR, exist_ok=True)
        pro_path = os.path.join(OUT_DIR, "jes_nes_cart_dock.kicad_pro")
        pro = {
            "board": {
                "design_settings": {
                    "defaults": {"board_outline_line_width": 0.15},
                    "rules": {
                        "min_clearance": 0.127,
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
                        "min_track_width": 0.10,
                        "min_via_annular_width": 0.10,
                        "min_via_diameter": 0.45,
                        "solder_mask_to_copper_clearance": 0.0,
                    },
                }
            },
            "meta": {"filename": "jes_nes_cart_dock.kicad_pro", "version": 1},
            "net_settings": {
                "classes": [
                    {
                        "name": "Default",
                        "clearance": 0.15,
                        "track_width": 0.16,
                        "via_diameter": 0.50,
                        "via_drill": 0.25,
                    }
                ],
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

        bom_csv = os.path.join(FAB_DIR, "jes_nes_cart_dock_pcbway_bom.csv")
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

        cpl_csv = os.path.join(FAB_DIR, "jes_nes_cart_dock_pcbway_centroid_pos.csv")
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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--stage", choices=["prepare", "finalize"], required=True)
    ap.add_argument("--dsn", default=os.path.join(OUT_DIR, "jes_nes_cart_dock.dsn"))
    ap.add_argument("--ses", default=os.path.join(OUT_DIR, "jes_nes_cart_dock.ses"))
    args = ap.parse_args()

    pcb_path = os.path.join(OUT_DIR, "jes_nes_cart_dock.kicad_pcb")

    if args.stage == "prepare":
        builder = NESCartDockBuilder()
        builder.add_outline()
        builder.populate_components()
        builder.add_silkscreen_artwork()
        builder.add_inner_power_planes(fill=False)
        builder.write_project_and_fab_csvs()
        pcbnew.SaveBoard(pcb_path, builder.board)
        ok = pcbnew.ExportSpecctraDSN(builder.board, args.dsn)
        print(f"Prepared unrouted NES Dock PCB & exported DSN ({ok}): {args.dsn}")
    elif args.stage == "finalize":
        board = pcbnew.LoadBoard(pcb_path)
        board.GetDesignSettings().m_HoleClearance = mm(0.18)
        board.GetDesignSettings().m_TrackMinWidth = mm(0.10)
        ok = pcbnew.ImportSpecctraSES(board, args.ses)
        print(f"Imported Freerouting SES ({ok}): {args.ses}")
        widened = 0
        for trk in board.GetTracks():
            if isinstance(trk, pcbnew.PCB_TRACK) and not isinstance(trk, pcbnew.PCB_VIA):
                if trk.GetWidth() < mm(0.102):
                    trk.SetWidth(mm(0.102))
                    widened += 1
        if widened:
            print(f"Widened {widened} narrow neck-down track segment(s) to 0.102 mm (4 mil)")
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
        pcbnew.SaveBoard(pcb_path, board)
        print(f"Saved finalized 4-layer routed NES Dock PCB: {pcb_path}")


if __name__ == "__main__":
    main()
