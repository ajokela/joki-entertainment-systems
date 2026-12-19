#!/usr/bin/env python3
"""
Programmatic KiCad 10 PCB Generator + Specctra DSN/SES Freerouting Pipeline
for the JES SMS 50-Pin USB-C Cartridge Reader Dock (Rev 0.1).

Board: 110 mm x 66 mm, 4-layer (F.Cu / In1.Cu GND / In2.Cu +3V3 / B.Cu)
Single-sided Top-Only SMD for PCBWay Turnkey PCBA + 1 Hand-Soldered 50-Pin 2.54mm Vertical SMS Slot.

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
MODEL_3D = "${KIPRJMOD}/../3dmodels/SMS_50Pin_Slot_2.54mm.wrl"

# Board envelope: 110 mm x 66 mm (matches 108mm US/EU Master System cartridge width)
BX0, BY0 = 45.0, 50.0
BW, BH = 110.0, 66.0
BX1, BY1 = BX0 + BW, BY0 + BH
CORNER_R = 3.0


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

        ds = b.GetDesignSettings()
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
        tb.SetTitle("JES SMS 50-Pin USB-C Cartridge Reader Dock")
        tb.SetCompany("Joki Entertainment Systems / tinycomputers.io")
        tb.SetRevision("v0.2")
        tb.SetDate("2026-12-18")

        all_nets = [
            "GND", "+3V3", "+5V_VBUS", "+5V_CART", "+1V1", "VREG_LX",
            "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN", "USB_DP", "USB_DM",
            "XIN", "XOUT_R", "XOUT",
            "QSPI_SCLK", "QSPI_SD0", "QSPI_SD1", "QSPI_SD2", "QSPI_SD3",
            "QSPI_SS_N", "BOOTSEL_BTN_N", "RP_RUN",
            "CART_PWR_EN", "CART_FAULT_N", "CART_OE_N", "SMS_DIR",
            "BTN_ACTION_N",
            "PWR_LED_A", "LED_ACT_DRV", "LED_ACT_A", "LED_ERR_DRV", "LED_ERR_A",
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

    def add_sms_50pin_slot(self, ref: str, cx: float, cy: float):
        """
        Custom parametric footprint for standard 50-pin 2.54mm (0.100") US/EU Sega Master System
        vertical card-edge connector (Sullins EBC25DRMN / EBC25DRMD compatible).
        Row spacing: 5.08mm (0.200").
          - Top row (y=-2.54mm): Odd pins 1, 3, ..., 49 (Left->Right, cart back/component side; Pin 1 = +5V left!)
          - Bottom row (y=+2.54mm): Even pins 2, 4, ..., 50 (Left->Right, front label facing user; Pin 2 = /WR left!)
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

        pitch = 2.54
        half_span = 0.5 * 24 * pitch  # 30.48 mm
        row_half = 2.54  # 5.08 mm between rows

        for i in range(25):
            # Pins 1/2 are LEFTMOST (-30.48), Pins 49/50 are RIGHTMOST (+30.48) with front label facing user!
            dx = -half_span + i * pitch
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

        # Silkscreen & Courtyard matching 71.0 x 9.4 mm flush body (plus wide 86mm clear corridor on board)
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
            "value": "SMS_50PIN_2.54MM",
            "footprint": "JES_Custom:SMS_50Pin_Slot_P2.54mm_Vertical",
            "mfg": "Sullins Connector Solutions",
            "mpn": "EBC25DRMN",
            "desc": "50-Pin 2.54mm Pitch Vertical Card-Edge Slot (Sega Master System, USER SOLDER)",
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
            ("H1", 49.8, 54.8), ("H2", 150.2, 54.8),
            ("H3", 49.8, 111.2), ("H4", 150.2, 111.2),
        ]:
            self.place_fp(ref, "M3", "MountingHole", "MountingHole_3.2mm_M3_Pad", mx, my, dnp=True, hide_ref=True)
            self.bind(ref, {"1": "GND"})

        # 2. Rear-Edge USB-C Receptacle (J_USB) + CC Pull-Downs + ESD + 27R Series
        self.place_fp(
            "J_USB", "USB_C_DOCK", "Connector_USB", "USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal",
            100.0, 53.6, 180.0,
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
        self.place_fp("R1", "5.1k", "Resistor_SMD", "R_0603_1608Metric", 92.6, 58.0, 0, mfg="Yageo", mpn="RC0603FR-075K1L", desc="RES 5.1K 1% 0603 USB-C CC1", ref_offset=(0, 1.4))
        self.bind("R1", {"1": "GND", "2": "USB_CC1"})
        self.place_fp("R2", "5.1k", "Resistor_SMD", "R_0603_1608Metric", 107.4, 58.0, 0, mfg="Yageo", mpn="RC0603FR-075K1L", desc="RES 5.1K 1% 0603 USB-C CC2", ref_offset=(0, 1.4))
        self.bind("R2", {"1": "USB_CC2", "2": "GND"})

        self.place_fp("U3", "USBLC6-2SC6", "Package_TO_SOT_SMD", "SOT-23-6", 100.0, 61.0, 0, mfg="STMicroelectronics", mpn="USBLC6-2SC6", desc="USB 2.0 Low-Cap ESD Protection SOT-23-6", ref_offset=(-3.4, 0))
        self.bind("U3", {
            "1": "USB_DM_CONN", "2": "GND", "3": "USB_DP_CONN",
            "4": "USB_DP_CONN", "5": "+5V_VBUS", "6": "USB_DM_CONN",
        })
        self.place_fp("R3", "27R", "Resistor_SMD", "R_0603_1608Metric", 98.2, 64.6, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB DM", ref_offset=(-2.2, 0))
        self.bind("R3", {"1": "USB_DM_CONN", "2": "USB_DM"})
        self.place_fp("R4", "27R", "Resistor_SMD", "R_0603_1608Metric", 101.8, 64.6, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB DP", ref_offset=(2.2, 0))
        self.bind("R4", {"1": "USB_DP_CONN", "2": "USB_DP"})

        # 3. 3.3V LDO (U1: AP2112K-3.3) on Rear-Left
        self.place_fp("U1", "AP2112K-3.3", "Package_TO_SOT_SMD", "SOT-23-5", 83.0, 56.0, 0, mfg="Diodes Incorporated", mpn="AP2112K-3.3TRG1", desc="3.3V 600mA Low-Dropout Regulator SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U1", {"1": "+5V_VBUS", "2": "GND", "3": "+5V_VBUS", "4": "NC", "5": "+3V3"})
        self.place_fp("C1", "10uF", "Capacitor_SMD", "C_0805_2012Metric", 83.0, 60.5, 0, mfg="Samsung", mpn="CL21A106KAYNNNE", desc="CAP CER 10UF 25V X5R 0805", ref_offset=(0, 1.7))
        self.bind("C1", {"1": "+5V_VBUS", "2": "GND"})
        self.place_fp("C2", "10uF", "Capacitor_SMD", "C_0805_2012Metric", 77.0, 56.0, 90, mfg="Samsung", mpn="CL21A106KAYNNNE", desc="CAP CER 10UF 25V X5R 0805", ref_offset=(-2.2, 0))
        self.bind("C2", {"1": "+3V3", "2": "GND"})
        self.place_fp("C3", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 77.0, 60.5, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, 1.4))
        self.bind("C3", {"1": "+3V3", "2": "GND"})

        # 4. Smart 5V 1A Cartridge Power Switch (U2: AP2171WG-7) on Rear-Right
        self.place_fp("U2", "AP2171WG-7", "Package_TO_SOT_SMD", "SOT-23-5", 119.5, 56.5, 0, mfg="Diodes Incorporated", mpn="AP2171WG-7", desc="5V 1A Current-Limited Cartridge Power Switch SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U2", {"1": "+5V_CART", "2": "GND", "3": "CART_FAULT_N", "4": "CART_PWR_EN", "5": "+5V_VBUS"})
        self.place_fp("C4", "10uF", "Capacitor_SMD", "C_0805_2012Metric", 113.5, 56.5, 90, mfg="Samsung", mpn="CL21A106KAYNNNE", desc="CAP CER 10UF 25V X5R 0805", ref_offset=(-2.2, 0))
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
            "61": "+3V3", "62": "GND", "63": "VREG_LX", "64": "+3V3", "65": "+1V1",
            "66": "USB_DM", "67": "USB_DP", "68": "+3V3", "69": "+3V3",
            "70": "QSPI_SD3", "71": "QSPI_SCLK", "72": "QSPI_SD0", "73": "QSPI_SD2",
            "74": "QSPI_SD1", "75": "QSPI_SS_N", "76": "+3V3",
            # GPIO0..3 (SMS Sense Inputs: CONT, WAIT_N, INT_N, NMI_N)
            "77": "MCU_CONT", "78": "MCU_WAIT_N", "79": "MCU_INT_N", "80": "MCU_NMI_N",
            "81": "GND",
        })

        # RP2350B 1.1V Core Regulator Inductor + Decoupling
        self.place_fp("L1", "3.3uH", "Inductor_SMD", "L_Cenker_CKCS201610", 110.5, 67.2, 0, mfg="Murata", mpn="LQM2MPN3R3MG0L", desc="IND 3.3UH 1.2A 0806 SHIELDED", ref_offset=(2.6, 0))
        self.bind("L1", {"1": "+1V1", "2": "VREG_LX"})
        self.place_fp("C7", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 110.5, 64.0, 0, mfg="Murata", mpn="GRM188R61C475KAAJD", desc="CAP CER 4.7UF 16V X5R 0603", ref_offset=(0, -1.4))
        self.bind("C7", {"1": "GND", "2": "+1V1"})
        self.place_fp("C8", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 110.5, 70.5, 0, mfg="Murata", mpn="GRM188R61C475KAAJD", desc="CAP CER 4.7UF 16V X5R 0603", ref_offset=(2.6, 0))
        self.bind("C8", {"1": "GND", "2": "+3V3"})
        self.place_fp("C9", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 91.5, 67.2, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(-2.4, 0))
        self.bind("C9", {"1": "+3V3", "2": "GND"})
        self.place_fp("C11", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 91.5, 76.0, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(-2.4, 0))
        self.bind("C11", {"1": "+1V1", "2": "GND"})
        self.place_fp("C12", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 110.5, 76.0, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(2.4, 0))
        self.bind("C12", {"1": "+3V3", "2": "GND"})

        # 12 MHz Crystal Y1 directly below RP2350B XIN/XOUT (Pins 30/31)
        self.place_fp("Y1", "12MHz", "Crystal", "Crystal_SMD_3225-4Pin_3.2x2.5mm", 100.0, 80.8, 0, mfg="Abracon", mpn="ABM8-272-T3", desc="XTAL 12.000MHZ 10PF SMD 3225 (RP2350 Certified)", ref_offset=(0, 2.7))
        self.bind("Y1", {"1": "XIN", "2": "GND", "3": "XOUT", "4": "GND"})
        self.place_fp("R7", "1k", "Resistor_SMD", "R_0603_1608Metric", 104.6, 80.8, 90, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", ref_offset=(2.2, 0))
        self.bind("R7", {"1": "XOUT_R", "2": "XOUT"})
        self.place_fp("C13", "15pF", "Capacitor_SMD", "C_0603_1608Metric", 95.2, 79.5, 0, mfg="Murata", mpn="GRM1885C1H150JA01D", desc="CAP CER 15PF 50V C0G 0603", ref_offset=(-2.6, 0))
        self.bind("C13", {"1": "XIN", "2": "GND"})
        self.place_fp("C14", "15pF", "Capacitor_SMD", "C_0603_1608Metric", 95.2, 82.1, 0, mfg="Murata", mpn="GRM1885C1H150JA01D", desc="CAP CER 15PF 50V C0G 0603", ref_offset=(-2.6, 0))
        self.bind("C14", {"1": "XOUT", "2": "GND"})
        self.place_fp("R8", "10k", "Resistor_SMD", "R_0603_1608Metric", 110.5, 80.8, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 RP_RUN PU", ref_offset=(0, -1.4))
        self.bind("R8", {"1": "RP_RUN", "2": "+3V3"})
        self.place_fp("R9", "10k", "Resistor_SMD", "R_0603_1608Metric", 117.5, 80.8, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 CART_OE_N PU", ref_offset=(0, -1.4))
        self.bind("R9", {"1": "CART_OE_N", "2": "+3V3"})

        # 7. Six Identical SN74LVC8T245PW Level Shifters (Y = 88.2, rot=-90 deg: 3.3V TOP, 5V CART BOTTOM!)
        # U6: 5V -> 3.3V Sense Inputs (CONT, WAIT_N, INT_N, NMI_N)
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

        # U7: 3.3V -> 5V Aux Z80 Controls (CLK, IORQ_N, M1_N, RFSH_N)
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

        # U8: 3.3V -> 5V Address Low (SMS_A0..7)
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

        # U9: Bidirectional Data Bus (SMS_D0..7)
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

        # U10: 3.3V -> 5V Address High (SMS_A8..15)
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

        # U11: 3.3V -> 5V Core Control Strobes (WR, RD, MREQ, CE, M0-7, M8-B, MC-F, RESET)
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

        # Local +5V_CART 22uF bulk cap cleanly outside even wide ear-mount Sullins EBC25DRMD corridor
        self.place_fp("C20", "22uF", "Capacitor_SMD", "C_0805_2012Metric", 148.5, 99.0, 90, mfg="Murata", mpn="GRM21BR61C226ME44L", desc="CAP CER 22UF 16V X5R 0805 SLOT +5V_CART", ref_offset=(0.0, -2.5))
        self.bind("C20", {"1": "+5V_CART", "2": "GND"})

        # 8. Authentic 50-Pin 2.54mm Vertical Sega Master System Cartridge Slot (DNP / User Hand-Solder)
        self.add_sms_50pin_slot("J_SMS", 100.0, 99.0)
        self.bind("J_SMS", {
            # Top row (Cart Back/Component Side, Odd Pins 1..49 Left->Right)
            "1": "+5V_CART", "3": "SMS_MREQ_N", "5": "SMS_M8B_N", "7": "SMS_A13",
            "9": "SMS_A9", "11": "SMS_M07_N", "13": "SMS_CE_N", "15": "SMS_D6",
            "17": "SMS_D4", "19": "GND", "21": "GND", "23": "SMS_D1",
            "25": "SMS_A0", "27": "SMS_A2", "29": "SMS_A4", "31": "SMS_A6",
            "33": "SMS_A12", "35": "+5V_CART", "37": "SMS_M1_N", "39": "SMS_RFSH_N",
            "41": "SMS_WAIT_N", "43": "NC", "45": "NC", "47": "SMS_CLK", "49": "SMS_MCF_N",
            # Bottom row (Front Label Side, Even Pins 2..50 Left->Right)
            "2": "SMS_WR_N", "4": "SMS_RD_N", "6": "SMS_A14", "8": "SMS_A8",
            "10": "SMS_A11", "12": "SMS_A10", "14": "SMS_D7", "16": "SMS_D5",
            "18": "SMS_D3", "20": "GND", "22": "SMS_D2", "24": "SMS_D0",
            "26": "SMS_A1", "28": "SMS_A3", "30": "SMS_A5", "32": "SMS_A7",
            "34": "SMS_CONT", "36": "SMS_A15", "38": "SMS_IORQ_N", "40": "NC",
            "42": "SMS_INT_N", "44": "NC", "46": "SMS_RST_N", "48": "NC", "50": "SMS_NMI_N",
        })

        # 9. Front-Edge Status LEDs (PWR Green, CART Cyan, FAULT Red) + READ/EJECT Button
        self.place_fp("D1", "PWR_GRN", "LED_SMD", "LED_0603_1608Metric", 58.0, 111.0, 0, mfg="Lite-On", mpn="LTST-C191KGKT", desc="LED GREEN 0603 USB POWER", ref_offset=(0, -1.5))
        self.bind("D1", {"1": "GND", "2": "PWR_LED_A"})
        self.place_fp("R15", "1k", "Resistor_SMD", "R_0603_1608Metric", 58.0, 107.2, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", hide_ref=True)
        self.bind("R15", {"1": "PWR_LED_A", "2": "+3V3"})

        self.place_fp("D2", "CART_CYN", "LED_SMD", "LED_0603_1608Metric", 65.0, 111.0, 0, mfg="Lite-On", mpn="LTST-C191TBKT", desc="LED CYAN/BLUE 0603 CART ACTIVE", ref_offset=(0, -1.5))
        self.bind("D2", {"1": "GND", "2": "LED_ACT_A"})
        self.place_fp("R16", "1k", "Resistor_SMD", "R_0603_1608Metric", 65.0, 107.2, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", hide_ref=True)
        self.bind("R16", {"1": "LED_ACT_A", "2": "LED_ACT_DRV"})

        self.place_fp("D3", "ERR_RED", "LED_SMD", "LED_0603_1608Metric", 72.0, 111.0, 0, mfg="Lite-On", mpn="LTST-C191KRKT", desc="LED RED 0603 OVERCURRENT FAULT", ref_offset=(0, -1.5))
        self.bind("D3", {"1": "GND", "2": "LED_ERR_A"})
        self.place_fp("R17", "1k", "Resistor_SMD", "R_0603_1608Metric", 72.0, 107.2, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", hide_ref=True)
        self.bind("R17", {"1": "LED_ERR_A", "2": "LED_ERR_DRV"})

        self.place_fp("SW2", "READ_EJECT", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 139.0, 110.2, 0, mfg="C&K", mpn="KSC621J LFS", desc="Tactile Switch SPST-NO SMD 6.2x6.2mm READ/EJECT", ref_offset=(0, -4.6))
        self.bind("SW2", {"1": "BTN_ACTION_N", "2": "GND"})
        self.place_fp("R18", "10k", "Resistor_SMD", "R_0603_1608Metric", 130.5, 110.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 BTN_ACTION PU", hide_ref=True)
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
        add_text("FRONT LABEL THIS SIDE", 100.0, 106.2, size=0.95, thick=0.15, bold=True)
        add_text("JES SMS CARTRIDGE READER DOCK", 100.0, 109.7, size=1.20, thick=0.19, bold=True)
        add_text("50-PIN 2.54MM · USB-C J_ACC / HOST · tinycomputers.io · REV 0.2", 100.0, 112.8, size=0.80, thick=0.13)

        # Pin-end legends & UI labels
        add_text("PIN 1/2 (+5V)", 67.0, 105.0, size=0.80, thick=0.13)
        add_text("PIN 49/50", 133.0, 105.0, size=0.80, thick=0.13)
        add_text("PWR", 58.0, 114.2, size=0.80, thick=0.13, bold=True)
        add_text("CART", 65.0, 114.2, size=0.80, thick=0.13, bold=True)
        add_text("ERR", 72.0, 114.2, size=0.80, thick=0.13, bold=True)
        add_text("READ/EJECT", 139.0, 114.6, size=0.80, thick=0.13, bold=True)
        add_text("BOOT", 62.5, 52.0, size=0.80, thick=0.13, bold=True)
        add_text("USB-C (JES/PC)", 90.0, 52.0, size=0.80, thick=0.13)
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
            "meta": {"filename": "jes_sms_cart_dock.kicad_pro", "version": 1},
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
        builder.add_silkscreen_artwork()
        builder.add_inner_power_planes(fill=False)
        builder.write_project_and_fab_csvs()
        pcbnew.SaveBoard(pcb_path, builder.board)
        ok = pcbnew.ExportSpecctraDSN(builder.board, args.dsn)
        print(f"Prepared unrouted SMS Dock PCB & exported DSN ({ok}): {args.dsn}")
    elif args.stage == "finalize":
        board = pcbnew.LoadBoard(pcb_path)
        board.GetDesignSettings().m_HoleClearance = mm(0.18)
        ok = pcbnew.ImportSpecctraSES(board, args.ses)
        print(f"Imported Freerouting SES ({ok}): {args.ses}")
        # Stitch J_SMS adjacent GND pins 19 <-> 20 <-> 21 directly on F.Cu + strip dead copper islands
        j_sms = board.FindFootprintByReference("J_SMS")
        if j_sms is not None:
            p19 = j_sms.FindPadByNumber("19").GetPosition()
            p20 = j_sms.FindPadByNumber("20").GetPosition()
            p21 = j_sms.FindPadByNumber("21").GetPosition()
            gnd_net = board.FindNet("GND")
            if gnd_net is not None:
                mid = pcbnew.VECTOR2I(p19.x + mm(0.30), (p19.y + p20.y) // 2)
                for a, b in [(p19, mid), (mid, p20), (p19, p21)]:
                    t = pcbnew.PCB_TRACK(board)
                    t.SetStart(a)
                    t.SetEnd(b)
                    t.SetLayer(pcbnew.F_Cu)
                    t.SetWidth(mm(0.30))
                    t.SetNet(gnd_net)
                    board.Add(t)
                # Pad 19 is solidly stitched to Pads 20 & 21 on F.Cu; skip starved isolated In1.Cu island
                j_sms.FindPadByNumber("19").SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_NONE)
        for z in board.Zones():
            z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        # Clamp any aggressive QFN neck-downs to >= 0.102 mm (4 mil, PCBWay standard 4-layer capability)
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
        print(f"Saved finalized 4-layer routed SMS Dock PCB: {pcb_path}")


if __name__ == "__main__":
    main()
