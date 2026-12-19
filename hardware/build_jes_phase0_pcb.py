#!/usr/bin/env python3
"""
Programmatic KiCad 10 PCB Generator + Specctra DSN/SES Freerouting Pipeline
for the Joki Entertainment System (JES) — Phase 0 Dual-CPU (W65C02S + Z84C00 Z80) Motherboard.

Modes:
  --stage prepare   Build clean placed board (with locked straight-line HSTX HDMI traces) + export .dsn
  --stage finalize  Import Freerouting .ses, pour 4-layer GND/+3V3 zones, save .kicad_pcb + PCBWay PCBA files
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
FAB_DIR = os.path.join(OUT_DIR, "fab", "pcbway")

# Board envelope: 136 mm x 86 mm centered on A4 sheet (twin DIP-40 bays on left, media/RF/storage on right)
BX0, BY0 = 32.0, 44.0
BW, BH = 136.0, 86.0
BX1, BY1 = BX0 + BW, BY0 + BH
CORNER_R = 3.0


def mm(val: float) -> int:
    return pcbnew.FromMM(float(val))


def to_mm(val: int) -> float:
    return pcbnew.ToMM(int(val))


def pt(x_mm: float, y_mm: float) -> pcbnew.VECTOR2I:
    return pcbnew.VECTOR2I(mm(x_mm), mm(y_mm))


class JESBoardBuilder:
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

        # Configure default netclass for 0.40mm-pitch QFN-80 + PCBWay standard 4-layer rules (6 mil / 0.15mm)
        nc = ds.m_NetSettings.GetDefaultNetclass()
        nc.SetClearance(mm(0.15))
        nc.SetTrackWidth(mm(0.16))
        nc.SetViaDiameter(mm(0.50))
        nc.SetViaDrill(mm(0.25))

        tb = b.GetTitleBlock()
        tb.SetTitle("Joki Entertainment System (JES) - Phase 0 Dual-CPU + USB-C Host Console")
        tb.SetCompany("Joki Entertainment Systems / tinycomputers.io")
        tb.SetRevision("v0.5")
        tb.SetDate("2026-12-18")

        for name in [
            "GND", "+3V3", "+5V_VBUS", "+5V_HDMI", "+5V_ACC", "+1V1", "VREG_LX",
            "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN", "USB_DP", "USB_DM",
            "ACC_CC1", "ACC_CC2", "ACC_DP_CONN", "ACC_DM_CONN", "USB_HOST_DP", "USB_HOST_DM",
            "ACC_VBUS_EN", "ACC_FAULT_N", "EXP_CS_N",
            "LED_6502_DRV", "LED_6502_A", "LED_Z80_DRV", "LED_Z80_A", "LED_ACC_DRV", "LED_ACC_A",
            "BUCK_SW", "BUCK_BST",
            "XIN", "XOUT_R", "XOUT",
            "QSPI_SCLK", "QSPI_SD0", "QSPI_SD1", "QSPI_SD2", "QSPI_SD3",
            "QSPI_SS_N", "BOOTSEL_BTN_N", "PSRAM_CS_N", "RP_RUN",
            *[f"CPU_A{i}" for i in range(16)],
            *[f"CPU_D{i}" for i in range(8)],
            "BUS_RW_N", "CPU_RESB", "CPU_NMIB", "CPU_IRQB",
            "CPU_PHI2_SRC", "CPU_PHI2", "CPU_SYNC",
            "CPU_RDY_6502", "BE_6502", "CPU_SOB", "CPU_VPB",
            "Z80_CLK_SRC", "Z80_CLK", "Z80_BUSRQ_N", "Z80_WAIT_N",
            "Z80_MREQ_N", "Z80_IORQ_N", "Z80_RD_N", "Z80_NO_RW", "Z80_MREQ_QUAL_N",
            "HSTX_D2P", "HSTX_D2N", "HSTX_D1P", "HSTX_D1N",
            "HSTX_D0P", "HSTX_D0N", "HSTX_CKP", "HSTX_CKN",
            "HDMI_D2P", "HDMI_D2N", "HDMI_D1P", "HDMI_D1N",
            "HDMI_D0P", "HDMI_D0N", "HDMI_CKP", "HDMI_CKN",
            "HDMI_HPD", "HDMI_SCL", "HDMI_SDA",
            "IPC_SPI_SCK", "IPC_SPI_MOSI", "IPC_SPI_MISO", "IPC_SPI_CSN",
            "ESP_EN", "ESP_IO0", "ESP_RXD0", "ESP_TXD0",
            "SD_CSN", "SD_SCK", "SD_MOSI", "SD_MISO", "SD_CDN",
            "BT_PAIR_BTN_N", "BT_LED_DRV", "BT_LED_A", "PWR_LED_A",
        ]:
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
            fp.Reference().SetTextSize(pcbnew.VECTOR2I(mm(0.82), mm(0.82)))
            fp.Reference().SetTextThickness(mm(0.12))
            fp.Reference().SetKeepUpright(True)
            if ref_offset is not None:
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

    @staticmethod
    def _attach_seated_dip40_3d(fp: pcbnew.FOOTPRINT):
        chip_3d = pcbnew.FP_3DMODEL()
        chip_3d.m_Filename = "${KICAD10_3DMODEL_DIR}/Package_DIP.3dshapes/DIP-40_W15.24mm.step"
        chip_3d.m_Scale = pcbnew.VECTOR3D(1.0, 1.0, 1.0)
        chip_3d.m_Offset = pcbnew.VECTOR3D(0.0, 0.0, 2.8)
        chip_3d.m_Rotation = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        chip_3d.m_Show = True
        fp.Models().push_back(chip_3d)

    def populate_components(self):
        # 1. Mechanical M3 Mounting Holes (H2 outside ESP32 antenna courtyard)
        self.place_fp("H1", "M3", "MountingHole", "MountingHole_3.2mm_M3_Pad", 36.5, 48.5, dnp=True, hide_ref=True)
        self.bind("H1", {"1": "GND"})

        self.place_fp("H2", "M3", "MountingHole", "MountingHole_3.2mm_M3_Pad", 164.2, 55.5, dnp=True, hide_ref=True)
        self.bind("H2", {"1": "GND"})

        self.place_fp("H3", "M3", "MountingHole", "MountingHole_3.2mm_M3_Pad", 36.5, 125.5, dnp=True, hide_ref=True)
        self.bind("H3", {"1": "GND"})

        self.place_fp("H4", "M3", "MountingHole", "MountingHole_3.2mm_M3_Pad", 164.2, 125.5, dnp=True, hide_ref=True)
        self.bind("H4", {"1": "GND"})

        # 2A. U1A: Socketed WDC W65C02S6TPG-14 (DIP-40 Bay A, DNP for user hand-soldering)
        u1a = self.place_fp(
            "U1A", "W65C02S6TPG-14", "Package_DIP", "DIP-40_W15.24mm_Socket",
            44.5, 72.0, 0.0, dnp=True,
            mfg="Western Design Center", mpn="W65C02S6TPG-14",
            desc="8-Bit CMOS 65C02 Microprocessor PDIP-40 + Turned-Pin Socket (USER SOLDER)",
            ref_offset=(7.62, -2.5),
        )
        self._attach_seated_dip40_3d(u1a)
        self.bind("U1A", {
            "1": "CPU_VPB", "2": "CPU_RDY_6502", "3": "NC", "4": "CPU_IRQB",
            "5": "NC", "6": "CPU_NMIB", "7": "CPU_SYNC", "8": "+3V3",
            "9": "CPU_A0", "10": "CPU_A1", "11": "CPU_A2", "12": "CPU_A3",
            "13": "CPU_A4", "14": "CPU_A5", "15": "CPU_A6", "16": "CPU_A7",
            "17": "CPU_A8", "18": "CPU_A9", "19": "CPU_A10", "20": "CPU_A11",
            "21": "GND",
            "22": "CPU_A12", "23": "CPU_A13", "24": "CPU_A14", "25": "CPU_A15",
            "26": "CPU_D7", "27": "CPU_D6", "28": "CPU_D5", "29": "CPU_D4",
            "30": "CPU_D3", "31": "CPU_D2", "32": "CPU_D1", "33": "CPU_D0",
            "34": "BUS_RW_N", "35": "NC", "36": "BE_6502", "37": "CPU_PHI2",
            "38": "CPU_SOB", "39": "NC", "40": "CPU_RESB",
        })

        # 2B. U1B: Socketed Zilog Z84C0010PEG CMOS Z80 (DIP-40 Bay B, DNP for user hand-soldering)
        u1b = self.place_fp(
            "U1B", "Z84C0010PEG", "Package_DIP", "DIP-40_W15.24mm_Socket",
            71.0, 72.0, 0.0, dnp=True,
            mfg="Zilog", mpn="Z84C0010PEG",
            desc="8-Bit CMOS Z80 Microprocessor 10MHz PDIP-40 + Turned-Pin Socket (USER SOLDER)",
            ref_offset=(7.62, -2.5),
        )
        self._attach_seated_dip40_3d(u1b)
        self.bind("U1B", {
            "1": "CPU_A11", "2": "CPU_A12", "3": "CPU_A13", "4": "CPU_A14", "5": "CPU_A15",
            "6": "Z80_CLK",
            "7": "CPU_D4", "8": "CPU_D3", "9": "CPU_D5", "10": "CPU_D6",
            "11": "+3V3",
            "12": "CPU_D2", "13": "CPU_D7", "14": "CPU_D0", "15": "CPU_D1",
            "16": "CPU_IRQB", "17": "CPU_NMIB", "18": "NC",
            "19": "Z80_MREQ_N", "20": "Z80_IORQ_N", "21": "Z80_RD_N", "22": "BUS_RW_N",
            "23": "NC", "24": "Z80_WAIT_N", "25": "Z80_BUSRQ_N", "26": "CPU_RESB",
            "27": "NC", "28": "NC", "29": "GND",
            "30": "CPU_A0", "31": "CPU_A1", "32": "CPU_A2", "33": "CPU_A3",
            "34": "CPU_A4", "35": "CPU_A5", "36": "CPU_A6", "37": "CPU_A7",
            "38": "CPU_A8", "39": "CPU_A9", "40": "CPU_A10",
        })

        # Optional 1x8 Dual-CPU Logic Analyzer Header left of U1A (DNP)
        self.place_fp(
            "J_DBG", "LOGIC_DBG_1x08", "Connector_PinHeader_2.54mm", "PinHeader_1x08_P2.54mm_Vertical",
            35.4, 77.08, 0.0, dnp=True,
            mfg="Generic", mpn="HDR-1X08-2.54",
            desc="Optional 1x8 2.54mm Dual-CPU Bus Probe Header (USER SOLDER / DNP)",
            ref_offset=(0.0, -3.2),
        )
        self.bind("J_DBG", {
            "1": "GND", "2": "BE_6502", "3": "CPU_PHI2", "4": "CPU_SYNC",
            "5": "Z80_BUSRQ_N", "6": "Z80_CLK", "7": "Z80_MREQ_QUAL_N", "8": "BUS_RW_N",
        })

        # U1A Left-Side Pull-ups & Decoupling (x=39.8, clear of J_DBG at 35.4 and U1A Pin 1..20 at 44.5)
        self.place_fp("R1", "3.3k", "Resistor_SMD", "R_0603_1608Metric", 39.8, 74.54, 0, mfg="Yageo", mpn="RC0603FR-073K3L", desc="RES 3.3K 1% 0603 6502 RDY PU", ref_offset=(0, -1.4))
        self.bind("R1", {"1": "+3V3", "2": "CPU_RDY_6502"})
        self.place_fp("R2", "3.3k", "Resistor_SMD", "R_0603_1608Metric", 39.8, 79.62, 0, mfg="Yageo", mpn="RC0603FR-073K3L", desc="RES 3.3K 1% 0603 SHARED IRQB PU", ref_offset=(0, -1.4))
        self.bind("R2", {"1": "+3V3", "2": "CPU_IRQB"})
        self.place_fp("R3", "3.3k", "Resistor_SMD", "R_0603_1608Metric", 39.8, 84.70, 0, mfg="Yageo", mpn="RC0603FR-073K3L", desc="RES 3.3K 1% 0603 SHARED NMIB PU", ref_offset=(0, -1.4))
        self.bind("R3", {"1": "+3V3", "2": "CPU_NMIB"})
        self.place_fp("C1", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 39.8, 89.78, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -1.4))
        self.bind("C1", {"1": "GND", "2": "+3V3"})
        self.place_fp("C2", "1uF", "Capacitor_SMD", "C_0603_1608Metric", 39.8, 93.50, 0, mfg="Samsung", mpn="CL10B105KO8NNNC", desc="CAP CER 1UF 16V X7R 0603", ref_offset=(0, 1.4))
        self.bind("C2", {"1": "GND", "2": "+3V3"})

        # Central Inter-Bay Channel (x=65.4, between U1A right pins at 59.74 and U1B left pins at 71.00)
        # Note: R4 pulls CPU_RESB LOW at power-on while MCP23S17 is Hi-Z -> both CPUs safely held in reset!
        self.place_fp("R4", "10k", "Resistor_SMD", "R_0603_1608Metric", 65.4, 72.0, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 SHARED RESB PD", ref_offset=(0, -1.4))
        self.bind("R4", {"1": "CPU_RESB", "2": "GND"})
        self.place_fp("R5", "10k", "Resistor_SMD", "R_0603_1608Metric", 65.4, 76.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 6502 SOB PU", ref_offset=(0, -1.4))
        self.bind("R5", {"1": "CPU_SOB", "2": "+3V3"})
        self.place_fp("R6", "33R", "Resistor_SMD", "R_0603_1608Metric", 65.4, 80.4, 0, mfg="Yageo", mpn="RC0603FR-0733RL", desc="RES 33R 1% 0603 6502 PHI2", ref_offset=(0, -1.4))
        self.bind("R6", {"1": "CPU_PHI2", "2": "CPU_PHI2_SRC"})
        self.place_fp("R7", "10k", "Resistor_SMD", "R_0603_1608Metric", 65.4, 84.6, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 6502 BE PD", ref_offset=(0, -1.4))
        self.bind("R7", {"1": "BE_6502", "2": "GND"})
        self.place_fp("R39", "10k", "Resistor_SMD", "R_0603_1608Metric", 65.4, 88.8, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 BUS_RW_N PU", ref_offset=(0, -1.4))
        self.bind("R39", {"1": "BUS_RW_N", "2": "+3V3"})
        self.place_fp("R40", "33R", "Resistor_SMD", "R_0603_1608Metric", 65.4, 93.0, 0, mfg="Yageo", mpn="RC0603FR-0733RL", desc="RES 33R 1% 0603 Z80 CLK", ref_offset=(0, -1.4))
        self.bind("R40", {"1": "Z80_CLK_SRC", "2": "Z80_CLK"})
        self.place_fp("C19", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 65.4, 97.4, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603 Z80 VCC", ref_offset=(0, -1.4))
        self.bind("C19", {"1": "GND", "2": "+3V3"})
        self.place_fp("C20", "1uF", "Capacitor_SMD", "C_0603_1608Metric", 65.4, 101.6, 0, mfg="Samsung", mpn="CL10B105KO8NNNC", desc="CAP CER 1UF 16V X7R 0603 Z80 VCC", ref_offset=(0, 1.4))
        self.bind("C20", {"1": "GND", "2": "+3V3"})

        # Z80 Right-Side Arbitration & Hardware DRAM-Refresh Filter (U8: 74LVC1G08 AND, U9: 74LVC1G32 OR)
        self.place_fp("R41", "10k", "Resistor_SMD", "R_0603_1608Metric", 92.4, 102.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 Z80 BUSRQ PD", ref_offset=(0, -1.4))
        self.bind("R41", {"1": "Z80_BUSRQ_N", "2": "GND"})
        self.place_fp("R42", "3.3k", "Resistor_SMD", "R_0603_1608Metric", 92.4, 106.2, 0, mfg="Yageo", mpn="RC0603FR-073K3L", desc="RES 3.3K 1% 0603 Z80 WAIT PU", ref_offset=(0, -1.4))
        self.bind("R42", {"1": "Z80_WAIT_N", "2": "+3V3"})

        self.place_fp("U8", "SN74LVC1G08", "Package_TO_SOT_SMD", "SOT-23-5", 92.4, 110.8, 0, mfg="Texas Instruments", mpn="SN74LVC1G08DBVR", desc="Single 2-Input Positive-AND Gate SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U8", {"1": "Z80_RD_N", "2": "BUS_RW_N", "3": "GND", "4": "Z80_NO_RW", "5": "+3V3"})
        self.place_fp("C21", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 97.2, 110.8, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(1.5, 0))
        self.bind("C21", {"1": "+3V3", "2": "GND"})

        self.place_fp("U9", "SN74LVC1G32", "Package_TO_SOT_SMD", "SOT-23-5", 92.4, 116.2, 0, mfg="Texas Instruments", mpn="SN74LVC1G32DBVR", desc="Single 2-Input Positive-OR Gate SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U9", {"1": "Z80_MREQ_N", "2": "Z80_NO_RW", "3": "GND", "4": "Z80_MREQ_QUAL_N", "5": "+3V3"})
        self.place_fp("C22", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 97.2, 116.2, 90, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(1.5, 0))
        self.bind("C22", {"1": "+3V3", "2": "GND"})

        self.place_fp("R43", "10k", "Resistor_SMD", "R_0603_1608Metric", 92.4, 120.4, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 Z80 RD PU", ref_offset=(0, -1.3))
        self.bind("R43", {"1": "Z80_RD_N", "2": "+3V3"})
        self.place_fp("R44", "10k", "Resistor_SMD", "R_0603_1608Metric", 92.4, 123.6, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 Z80 IORQ PU", ref_offset=(0, -1.3))
        self.bind("R44", {"1": "Z80_IORQ_N", "2": "+3V3"})
        self.place_fp("R45", "10k", "Resistor_SMD", "R_0603_1608Metric", 92.4, 126.8, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 Z80 MREQ PU", ref_offset=(0, 1.3))
        self.bind("R45", {"1": "Z80_MREQ_N", "2": "+3V3"})

        # 3. U2: Raspberry Pi RP2350B (QFN-80, oriented -90 deg so HSTX faces HDMI at top)
        u2_fp = self.place_fp(
            "U2", "RP2350B", "Package_DFN_QFN", "QFN-80-1EP_10x10mm_P0.4mm_EP3.4x3.4mm",
            115.5, 76.0, -90.0,
            mfg="Raspberry Pi", mpn="SC1632",
            desc="RP2350B Dual Cortex-M33 / Hazard3 150MHz+ 48-GPIO MCU QFN-80",
            ref_offset=(6.5, -5.8),
        )
        u2_fp.Models().clear()
        u2_3d = pcbnew.FP_3DMODEL()
        u2_3d.m_Filename = "${KICAD10_3DMODEL_DIR}/Package_DFN_QFN.3dshapes/ArtInChip_QFN-88-1EP_10x10mm_P0.4mm_EP6.74x6.74mm.step"
        u2_3d.m_Scale = pcbnew.VECTOR3D(1.0, 1.0, 1.0)
        u2_3d.m_Offset = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        u2_3d.m_Rotation = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        u2_3d.m_Show = True
        u2_fp.Models().push_back(u2_3d)

        self.bind("U2", {
            "1": "CPU_D4", "2": "CPU_D5", "3": "CPU_D6", "4": "CPU_D7",
            "5": "+3V3", "6": "PSRAM_CS_N", "7": "CPU_PHI2_SRC", "8": "BUS_RW_N", "9": "CPU_SYNC",
            "10": "+1V1",
            "11": "HSTX_CKN", "12": "HSTX_CKP", "13": "HSTX_D0N", "14": "HSTX_D0P",
            "15": "+3V3",
            "16": "HSTX_D1N", "17": "HSTX_D1P", "18": "HSTX_D2N", "19": "HSTX_D2P",
            "20": "USB_HOST_DP", "21": "USB_HOST_DM", "22": "CPU_IRQB", "23": "CPU_NMIB",
            "24": "+3V3",
            "25": "Z80_CLK_SRC", "26": "EXP_CS_N", "27": "IPC_SPI_SCK", "28": "IPC_SPI_MOSI",
            "29": "+3V3",
            "30": "XIN", "31": "XOUT_R", "32": "+1V1",
            "33": "NC", "34": "NC", "35": "RP_RUN",
            "36": "IPC_SPI_MISO", "37": "IPC_SPI_CSN", "38": "Z80_MREQ_QUAL_N", "39": "Z80_IORQ_N",
            "40": "CPU_A0", "41": "+3V3",
            "42": "CPU_A1", "43": "CPU_A2", "44": "CPU_A3", "45": "CPU_A4",
            "46": "CPU_A5", "47": "CPU_A6", "48": "CPU_A7",
            "49": "CPU_A8", "50": "+3V3", "51": "+1V1",
            "52": "CPU_A9", "53": "CPU_A10", "54": "CPU_A11", "55": "CPU_A12",
            "56": "CPU_A13", "57": "CPU_A14", "58": "CPU_A15",
            "59": "+3V3", "60": "+3V3",
            "61": "+3V3", "62": "GND", "63": "VREG_LX", "64": "+3V3", "65": "+1V1",
            "66": "USB_DM", "67": "USB_DP", "68": "+3V3", "69": "+3V3",
            "70": "QSPI_SD3", "71": "QSPI_SCLK", "72": "QSPI_SD0", "73": "QSPI_SD2",
            "74": "QSPI_SD1", "75": "QSPI_SS_N", "76": "+3V3",
            "77": "CPU_D0", "78": "CPU_D1", "79": "CPU_D2", "80": "CPU_D3",
            "81": "GND",
        })

        # RP2350B 1.1V Core Regulator Inductor + Decoupling
        self.place_fp("L1", "3.3uH", "Inductor_SMD", "L_Cenker_CKCS201610", 106.0, 73.5, 0, mfg="Murata", mpn="LQM2MPN3R3MG0L", desc="IND 3.3UH 1.2A 0806 SHIELDED", ref_offset=(-2.4, 0))
        self.bind("L1", {"1": "+1V1", "2": "VREG_LX"})
        self.place_fp("C3", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 106.0, 70.3, 0, mfg="Murata", mpn="GRM188R61C475KAAJD", desc="CAP CER 4.7UF 16V X5R 0603", ref_offset=(0, -1.4))
        self.bind("C3", {"1": "GND", "2": "+1V1"})
        self.place_fp("C4", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 106.0, 76.5, 0, mfg="Murata", mpn="GRM188R61C475KAAJD", desc="CAP CER 4.7UF 16V X5R 0603", ref_offset=(-2.4, 0))
        self.bind("C4", {"1": "GND", "2": "+3V3"})
        self.place_fp("C5", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 119.5, 68.0, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -1.4))
        self.bind("C5", {"1": "+3V3", "2": "GND"})
        self.place_fp("C6", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 125.5, 69.0, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -1.4))
        self.bind("C6", {"1": "+1V1", "2": "GND"})
        self.place_fp("C7", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 124.5, 83.2, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, 1.4))
        self.bind("C7", {"1": "+3V3", "2": "GND"})

        # 12 MHz Crystal Y1 + load caps
        self.place_fp("Y1", "12MHz", "Crystal", "Crystal_SMD_3225-4Pin_3.2x2.5mm", 128.2, 74.8, 0, mfg="Abracon", mpn="ABM8-272-T3", desc="XTAL 12.000MHZ 10PF SMD 3225 (RP2350 Certified)", ref_offset=(0, -2.4))
        self.bind("Y1", {"1": "XIN", "2": "GND", "3": "XOUT", "4": "GND"})
        self.place_fp("R8", "1k", "Resistor_SMD", "R_0603_1608Metric", 124.4, 76.0, 90, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", ref_offset=(-1.5, 0))
        self.bind("R8", {"1": "XOUT_R", "2": "XOUT"})
        self.place_fp("C8", "15pF", "Capacitor_SMD", "C_0603_1608Metric", 132.8, 73.0, 0, mfg="Murata", mpn="GRM1885C1H150JA01D", desc="CAP CER 15PF 50V C0G 0603", ref_offset=(0, -1.4))
        self.bind("C8", {"1": "XIN", "2": "GND"})
        self.place_fp("C9", "15pF", "Capacitor_SMD", "C_0603_1608Metric", 132.8, 76.6, 0, mfg="Murata", mpn="GRM1885C1H150JA01D", desc="CAP CER 15PF 50V C0G 0603", ref_offset=(0, 1.4))
        self.bind("C9", {"1": "XOUT", "2": "GND"})
        self.place_fp("R9", "10k", "Resistor_SMD", "R_0603_1608Metric", 128.8, 80.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603", ref_offset=(0, 1.4))
        self.bind("R9", {"1": "RP_RUN", "2": "+3V3"})

        # 4. Pick-and-Placed QSPI Memory: U4 (16 MB Flash) & U5 (8 MB QSPI PSRAM)
        self.place_fp(
            "U4", "W25Q128JVSIQ", "Package_SO", "SOIC-8_5.3x5.3mm_P1.27mm",
            100.5, 83.0, 0.0,
            mfg="Winbond", mpn="W25Q128JVSIQ",
            desc="128Mbit (16MB) 3.3V Quad-SPI NOR Flash SOIC-8 208mil",
            ref_offset=(0.0, -3.7),
        )
        self.bind("U4", {
            "1": "QSPI_SS_N", "2": "QSPI_SD1", "3": "QSPI_SD2", "4": "GND",
            "5": "QSPI_SD0", "6": "QSPI_SCLK", "7": "QSPI_SD3", "8": "+3V3",
        })
        self.place_fp("C10", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 100.5, 77.2, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -1.4))
        self.bind("C10", {"1": "GND", "2": "+3V3"})
        self.place_fp("R10", "10k", "Resistor_SMD", "R_0603_1608Metric", 94.2, 82.5, 90, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603", ref_offset=(-1.5, 0))
        self.bind("R10", {"1": "QSPI_SS_N", "2": "+3V3"})

        self.place_fp(
            "U5", "APS6404L-3SQR-SN", "Package_SO", "SOIC-8_3.9x4.9mm_P1.27mm",
            100.5, 92.5, 0.0,
            mfg="AP Memory", mpn="APS6404L-3SQR-SN",
            desc="64Mbit (8MB) 3.3V Quad-SPI PSRAM 133MHz SOIC-8 150mil",
            ref_offset=(0.0, -3.5),
        )
        self.bind("U5", {
            "1": "PSRAM_CS_N", "2": "QSPI_SD1", "3": "QSPI_SD2", "4": "GND",
            "5": "QSPI_SD0", "6": "QSPI_SCLK", "7": "QSPI_SD3", "8": "+3V3",
        })
        self.place_fp("C11", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 100.5, 97.2, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, 1.4))
        self.bind("C11", {"1": "GND", "2": "+3V3"})
        self.place_fp("R11", "10k", "Resistor_SMD", "R_0603_1608Metric", 95.2, 92.5, 90, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603", ref_offset=(-1.5, 0))
        self.bind("R11", {"1": "PSRAM_CS_N", "2": "+3V3"})

        # 5. HDMI Type-A Output + 8x 270R HSTX Series Resistors (Zero-Via Straight-Up Differential!)
        self.place_fp(
            "J_HDMI", "HDMI_Type_A", "Connector_Video", "HDMI_A_Molex_208658-1001_Horizontal",
            114.0, 49.715, 90.0,
            mfg="Molex", mpn="208658-1001",
            desc="HDMI Type-A Receptacle Right-Angle Top-Mount SMD",
            ref_offset=(11.2, -1.8),
        )
        self.bind("J_HDMI", {
            "1": "HDMI_D2P", "2": "GND", "3": "HDMI_D2N",
            "4": "HDMI_D1P", "5": "GND", "6": "HDMI_D1N",
            "7": "HDMI_D0P", "8": "GND", "9": "HDMI_D0N",
            "10": "HDMI_CKP", "11": "GND", "12": "HDMI_CKN",
            "13": "NC", "14": "NC", "15": "HDMI_SCL", "16": "HDMI_SDA",
            "17": "GND", "18": "+5V_HDMI", "19": "HDMI_HPD", "SH": "GND",
        })

        hstx_pairs = [
            ("R12", 109.6, "HSTX_D2P", "HDMI_D2P"),
            ("R13", 110.8, "HSTX_D2N", "HDMI_D2N"),
            ("R14", 112.0, "HSTX_D1P", "HDMI_D1P"),
            ("R15", 113.2, "HSTX_D1N", "HDMI_D1N"),
            ("R16", 114.4, "HSTX_D0P", "HDMI_D0P"),
            ("R17", 115.6, "HSTX_D0N", "HDMI_D0N"),
            ("R18", 116.8, "HSTX_CKP", "HDMI_CKP"),
            ("R19", 118.0, "HSTX_CKN", "HDMI_CKN"),
        ]
        for r_ref, rx, src_net, dst_net in hstx_pairs:
            fp = self.place_fp(
                r_ref, "270R", "Resistor_SMD", "R_0402_1005Metric",
                rx, 61.5, -90.0,
                mfg="Yageo", mpn="RC0402FR-07270RL",
                desc="RES 270R 1% 0402 HSTX TMDS",
                hide_ref=True,
            )
            p1_y = to_mm(fp.FindPadByNumber("1").GetPosition().y)
            p2_y = to_mm(fp.FindPadByNumber("2").GetPosition().y)
            if p1_y < p2_y:
                self.bind(r_ref, {"1": dst_net, "2": src_net})
            else:
                self.bind(r_ref, {"1": src_net, "2": dst_net})

        self.place_fp("R20", "100mA PTC", "Resistor_SMD", "R_0603_1608Metric", 105.6, 57.8, 0, mfg="Bourns", mpn="MF-FSMF010X-2", desc="PTC Resettable Fuse 100mA 0603 HDMI 5V", ref_offset=(0, 1.4))
        self.bind("R20", {"1": "+5V_VBUS", "2": "+5V_HDMI"})
        self.place_fp("R21", "47k", "Resistor_SMD", "R_0603_1608Metric", 123.0, 55.8, 0, mfg="Yageo", mpn="RC0603FR-0747KL", desc="RES 47K 1% 0603", ref_offset=(2.6, 0))
        self.bind("R21", {"1": "HDMI_HPD", "2": "GND"})
        self.place_fp("R22", "47k", "Resistor_SMD", "R_0603_1608Metric", 123.0, 58.6, 0, mfg="Yageo", mpn="RC0603FR-0747KL", desc="RES 47K 1% 0603", ref_offset=(2.6, 0))
        self.bind("R22", {"1": "HDMI_SCL", "2": "+5V_HDMI"})
        self.place_fp("R23", "47k", "Resistor_SMD", "R_0603_1608Metric", 123.0, 61.4, 0, mfg="Yageo", mpn="RC0603FR-0747KL", desc="RES 47K 1% 0603", ref_offset=(2.6, 0))
        self.bind("R23", {"1": "HDMI_SDA", "2": "+5V_HDMI"})

        # 6A. J_USB: Power & Flashing USB-C Receptacle (GCT USB4105-GF-A 16-pin)
        self.place_fp(
            "J_USB", "USB_C_PWR", "Connector_USB", "USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal",
            54.5, 47.6, 180.0,
            mfg="GCT", mpn="USB4105-GF-A",
            desc="USB Type-C 16-Pin USB 2.0 Top-Mount SMD Receptacle (Power & Flash)",
            ref_offset=(-8.2, 1.2),
        )
        self.bind("J_USB", {
            "A1": "GND", "B1": "GND", "A12": "GND", "B12": "GND", "SH": "GND",
            "A4": "+5V_VBUS", "B4": "+5V_VBUS", "A9": "+5V_VBUS", "B9": "+5V_VBUS",
            "A5": "USB_CC1", "B5": "USB_CC2",
            "A6": "USB_DP_CONN", "B6": "USB_DP_CONN",
            "A7": "USB_DM_CONN", "B7": "USB_DM_CONN",
            "A8": "NC", "B8": "NC",
        })
        self.place_fp("R24", "5.1k", "Resistor_SMD", "R_0603_1608Metric", 47.2, 52.0, 0, mfg="Yageo", mpn="RC0603FR-075K1L", desc="RES 5.1K 1% 0603 USB-C CC1", ref_offset=(0, 1.4))
        self.bind("R24", {"1": "GND", "2": "USB_CC1"})
        self.place_fp("R25", "5.1k", "Resistor_SMD", "R_0603_1608Metric", 61.8, 52.0, 0, mfg="Yageo", mpn="RC0603FR-075K1L", desc="RES 5.1K 1% 0603 USB-C CC2", ref_offset=(0, 1.4))
        self.bind("R25", {"1": "USB_CC2", "2": "GND"})

        self.place_fp("U7", "USBLC6-2SC6", "Package_TO_SOT_SMD", "SOT-23-6", 54.5, 56.2, 0, mfg="STMicroelectronics", mpn="USBLC6-2SC6", desc="USB 2.0 Low-Cap ESD Protection SOT-23-6", ref_offset=(-3.3, 0))
        self.bind("U7", {
            "1": "USB_DM_CONN", "2": "GND", "3": "USB_DP_CONN",
            "4": "USB_DP_CONN", "5": "+5V_VBUS", "6": "USB_DM_CONN",
        })
        self.place_fp("R26", "27R", "Resistor_SMD", "R_0603_1608Metric", 52.5, 60.4, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB DM", ref_offset=(-1.5, 0))
        self.bind("R26", {"1": "USB_DM_CONN", "2": "USB_DM"})
        self.place_fp("R27", "27R", "Resistor_SMD", "R_0603_1608Metric", 56.5, 60.4, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB DP", ref_offset=(1.5, 0))
        self.bind("R27", {"1": "USB_DP_CONN", "2": "USB_DP"})

        # 6B. J_ACC: Dedicated USB-C 2.0 Host Accessories Bus (PIO-USB Gamepads, Keyboards, NES/SMS Cart Dock!)
        self.place_fp(
            "J_ACC", "USB_C_HOST", "Connector_USB", "USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal",
            76.5, 47.6, 180.0,
            mfg="GCT", mpn="USB4105-GF-A",
            desc="USB Type-C 16-Pin USB 2.0 Host Accessories Receptacle (PIO-USB)",
            ref_offset=(-8.2, 1.2),
        )
        self.bind("J_ACC", {
            "A1": "GND", "B1": "GND", "A12": "GND", "B12": "GND", "SH": "GND",
            "A4": "+5V_ACC", "B4": "+5V_ACC", "A9": "+5V_ACC", "B9": "+5V_ACC",
            "A5": "ACC_CC1", "B5": "ACC_CC2",
            "A6": "ACC_DP_CONN", "B6": "ACC_DP_CONN",
            "A7": "ACC_DM_CONN", "B7": "ACC_DM_CONN",
            "A8": "NC", "B8": "NC",
        })
        self.place_fp("R52", "56k", "Resistor_SMD", "R_0603_1608Metric", 69.2, 52.0, 0, mfg="Yageo", mpn="RC0603FR-0756KL", desc="RES 56K 1% 0603 USB-C Host CC1 Rp", ref_offset=(0, 1.4))
        self.bind("R52", {"1": "+5V_ACC", "2": "ACC_CC1"})
        self.place_fp("R53", "56k", "Resistor_SMD", "R_0603_1608Metric", 83.8, 52.0, 0, mfg="Yageo", mpn="RC0603FR-0756KL", desc="RES 56K 1% 0603 USB-C Host CC2 Rp", ref_offset=(0, 1.4))
        self.bind("R53", {"1": "ACC_CC2", "2": "+5V_ACC"})

        self.place_fp("U12", "USBLC6-2SC6", "Package_TO_SOT_SMD", "SOT-23-6", 76.5, 56.2, 0, mfg="STMicroelectronics", mpn="USBLC6-2SC6", desc="USB 2.0 Low-Cap ESD Protection SOT-23-6 (ACC Host)", ref_offset=(-3.3, 0))
        self.bind("U12", {
            "1": "ACC_DM_CONN", "2": "GND", "3": "ACC_DP_CONN",
            "4": "ACC_DP_CONN", "5": "+5V_ACC", "6": "ACC_DM_CONN",
        })
        self.place_fp("R54", "27R", "Resistor_SMD", "R_0603_1608Metric", 74.5, 60.4, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB Host DM", ref_offset=(-1.6, 0))
        self.bind("R54", {"1": "ACC_DM_CONN", "2": "USB_HOST_DM"})
        self.place_fp("R55", "27R", "Resistor_SMD", "R_0603_1608Metric", 78.5, 60.4, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB Host DP", ref_offset=(1.6, 0))
        self.bind("R55", {"1": "ACC_DP_CONN", "2": "USB_HOST_DP"})
        # USB 2.0 Host (DFP) spec-required 15k pull-downs on D-/D+ for reliable PIO-USB attach detection
        self.place_fp("R56", "15k", "Resistor_SMD", "R_0603_1608Metric", 71.2, 56.2, 90, mfg="Yageo", mpn="RC0603FR-0715KL", desc="RES 15K 1% 0603 USB Host DM PD", ref_offset=(-1.6, 0))
        self.bind("R56", {"1": "ACC_DM_CONN", "2": "GND"})
        self.place_fp("R57", "15k", "Resistor_SMD", "R_0603_1608Metric", 80.8, 56.2, 90, mfg="Yageo", mpn="RC0603FR-0715KL", desc="RES 15K 1% 0603 USB Host DP PD", ref_offset=(1.6, 0))
        self.bind("R57", {"1": "ACC_DP_CONN", "2": "GND"})

        # U11: AP2171WG-7 Current-Limited 5V 1A USB Host Power Switch (SOT-23-5) + Bulk Caps
        self.place_fp("U11", "AP2171WG-7", "Package_TO_SOT_SMD", "SOT-23-5", 88.4, 53.6, 0, mfg="Diodes Incorporated", mpn="AP2171WG-7", desc="5V 1A Current-Limited USB Host Power Switch SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U11", {"1": "+5V_ACC", "2": "GND", "3": "ACC_FAULT_N", "4": "ACC_VBUS_EN", "5": "+5V_VBUS"})
        self.place_fp("C24", "22uF", "Capacitor_SMD", "C_0805_2012Metric", 88.4, 48.2, 0, mfg="Murata", mpn="GRM21BR61C226ME44L", desc="CAP CER 22UF 16V X5R 0805 USB Host VBUS", ref_offset=(0, -1.7))
        self.bind("C24", {"1": "+5V_ACC", "2": "GND"})
        self.place_fp("C25", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 83.6, 56.2, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, 1.4))
        self.bind("C25", {"1": "+5V_ACC", "2": "GND"})
        self.place_fp("C26", "10uF", "Capacitor_SMD", "C_0805_2012Metric", 88.4, 58.4, 0, mfg="Samsung", mpn="CL21A106KAYNNNE", desc="CAP CER 10UF 25V X5R 0805 AP2171 IN", ref_offset=(0, 1.7))
        self.bind("C26", {"1": "+5V_VBUS", "2": "GND"})
        self.place_fp("R47", "10k", "Resistor_SMD", "R_0603_1608Metric", 84.0, 62.4, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 ACC_VBUS_EN PD", ref_offset=(0, 1.4))
        self.bind("R47", {"1": "ACC_VBUS_EN", "2": "GND"})
        self.place_fp("R51", "10k", "Resistor_SMD", "R_0603_1608Metric", 89.2, 62.4, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 ACC_FAULT_N PU", ref_offset=(0, 1.4))
        self.bind("R51", {"1": "ACC_FAULT_N", "2": "+3V3"})

        # Accessory Host VBUS Active LED (Green) between J_USB and J_ACC
        self.place_fp("D5", "ACC_GRN", "LED_SMD", "LED_0603_1608Metric", 65.6, 56.2, 0, mfg="Lite-On", mpn="LTST-C191KGKT", desc="LED GREEN 0603 USB HOST ACTIVE", ref_offset=(0, -1.4))
        self.bind("D5", {"1": "GND", "2": "LED_ACC_A"})
        self.place_fp("R50", "1k", "Resistor_SMD", "R_0603_1608Metric", 65.6, 59.6, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", ref_offset=(0, 1.4))
        self.bind("R50", {"1": "LED_ACC_A", "2": "LED_ACC_DRV"})

        # 3.3V Synchronous Buck Converter (U6: AP63203WU-7 fixed 3.3V 2A TSOT-23-6)
        # Verified pinout (Diodes Inc. datasheet & KiCad Regulator_Switching:AP63203WU):
        #   1=FB (+3V3), 2=EN (+5V_VBUS), 3=IN (+5V_VBUS), 4=GND, 5=SW (BUCK_SW), 6=BST (BUCK_BST)
        self.place_fp("U6", "AP63203WU-7", "Package_TO_SOT_SMD", "TSOT-23-6", 97.6, 55.8, 0, mfg="Diodes Incorporated", mpn="AP63203WU-7", desc="3.3V 2A Synchronous Buck Converter TSOT-23-6", ref_offset=(0, -2.5))
        self.bind("U6", {
            "1": "+3V3", "2": "+5V_VBUS", "3": "+5V_VBUS",
            "4": "GND", "5": "BUCK_SW", "6": "BUCK_BST",
        })
        self.place_fp("C12", "10uF", "Capacitor_SMD", "C_0805_2012Metric", 93.2, 55.8, 90, mfg="Samsung", mpn="CL21A106KAYNNNE", desc="CAP CER 10UF 25V X5R 0805", ref_offset=(-1.8, 0))
        self.bind("C12", {"1": "+5V_VBUS", "2": "GND"})
        self.place_fp("C13", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 101.8, 54.6, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -1.4))
        self.bind("C13", {"1": "BUCK_BST", "2": "BUCK_SW"})
        self.place_fp("L2", "4.7uH", "Inductor_SMD", "L_Bourns-SRN4018", 96.8, 62.2, 0, mfg="Bourns", mpn="SRN4018-4R7M", desc="IND 4.7UH 2.2A SHIELDED 4018", ref_offset=(-3.7, 0))
        self.bind("L2", {"1": "BUCK_SW", "2": "+3V3"})
        self.place_fp("C14", "22uF", "Capacitor_SMD", "C_0805_2012Metric", 102.4, 62.2, 90, mfg="Murata", mpn="GRM21BR61C226ME44L", desc="CAP CER 22UF 16V X5R 0805", ref_offset=(1.7, 0))
        self.bind("C14", {"1": "+3V3", "2": "GND"})

        # Power Status LED (Green)
        self.place_fp("D1", "PWR_GRN", "LED_SMD", "LED_0603_1608Metric", 42.5, 55.2, 0, mfg="Lite-On", mpn="LTST-C191KGKT", desc="LED GREEN 0603 POWER", ref_offset=(0, -1.4))
        self.bind("D1", {"1": "GND", "2": "PWR_LED_A"})
        self.place_fp("R28", "1k", "Resistor_SMD", "R_0603_1608Metric", 42.5, 58.6, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", ref_offset=(0, 1.4))
        self.bind("R28", {"1": "PWR_LED_A", "2": "+3V3"})

        # 6C. U10: MCP23S17-E/SS 16-Bit SPI I/O Control Expander (POR Hi-Z Safe Bus Control + LEDs + Fault!)
        self.place_fp(
            "U10", "MCP23S17-E/SS", "Package_SO", "SSOP-28_5.3x10.2mm_P0.65mm",
            142.0, 88.5, 0.0,
            mfg="Microchip Technology", mpn="MCP23S17-E/SS",
            desc="16-Bit 10MHz SPI GPIO Expander SSOP-28 (POR Hi-Z Control & Fault Sensing)",
            ref_offset=(0.0, -6.5),
        )
        self.bind("U10", {
            "1": "NC", "2": "NC", "3": "NC", "4": "NC", "5": "NC", "6": "NC", "7": "NC", "8": "NC",
            "9": "+3V3", "10": "GND",
            "11": "EXP_CS_N", "12": "IPC_SPI_SCK", "13": "IPC_SPI_MOSI", "14": "IPC_SPI_MISO",
            "15": "GND", "16": "GND", "17": "GND", "18": "RP_RUN",
            "19": "NC", "20": "NC",
            "21": "CPU_RESB", "22": "BE_6502", "23": "Z80_BUSRQ_N", "24": "ACC_VBUS_EN",
            "25": "LED_6502_DRV", "26": "LED_Z80_DRV", "27": "LED_ACC_DRV", "28": "ACC_FAULT_N",
        })
        self.place_fp("C23", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 142.0, 95.8, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603 MCP23S17", ref_offset=(0, 1.4))
        self.bind("C23", {"1": "+3V3", "2": "GND"})
        self.place_fp("R46", "10k", "Resistor_SMD", "R_0603_1608Metric", 135.2, 88.5, 90, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 EXP_CS_N PU", ref_offset=(-1.6, 0))
        self.bind("R46", {"1": "EXP_CS_N", "2": "+3V3"})

        # Live Twin-CPU Activity LEDs right below U1A (Amber 65C02) & U1B (Cyan Z80)!
        self.place_fp("D3", "6502_AMB", "LED_SMD", "LED_0603_1608Metric", 55.2, 126.8, 0, mfg="Lite-On", mpn="LTST-C191KFKT", desc="LED AMBER 0603 W65C02S ACTIVE", ref_offset=(2.4, 0))
        self.bind("D3", {"1": "GND", "2": "LED_6502_A"})
        self.place_fp("R48", "1k", "Resistor_SMD", "R_0603_1608Metric", 49.4, 126.8, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", ref_offset=(-2.4, 0))
        self.bind("R48", {"1": "LED_6502_A", "2": "LED_6502_DRV"})

        self.place_fp("D4", "Z80_CYN", "LED_SMD", "LED_0603_1608Metric", 81.8, 126.8, 0, mfg="Lite-On", mpn="LTST-C191TBKT", desc="LED CYAN/BLUE 0603 Z80 ACTIVE", ref_offset=(2.4, 0))
        self.bind("D4", {"1": "GND", "2": "LED_Z80_A"})
        self.place_fp("R49", "1k", "Resistor_SMD", "R_0603_1608Metric", 76.0, 126.8, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", ref_offset=(-2.4, 0))
        self.bind("R49", {"1": "LED_Z80_A", "2": "LED_Z80_DRV"})

        # 7. U3: ESP32-WROOM-32E + J_ESP 1x4 UART Flash Header (DNP)
        self.place_fp(
            "U3", "ESP32-WROOM-32E", "RF_Module", "ESP32-WROOM-32E",
            150.0, 56.75, 0.0,
            mfg="Espressif Systems", mpn="ESP32-WROOM-32E-N8",
            desc="ESP32-WROOM-32E Dual-Core BT Classic + BLE + Wi-Fi 8MB Module",
            ref_offset=(0.0, 15.0),
        )
        self.bind("U3", {
            "1": "GND", "2": "+3V3", "3": "ESP_EN",
            "4": "NC", "5": "NC", "6": "NC", "7": "NC",
            "8": "SD_MISO", "9": "SD_CDN", "10": "SD_CSN", "11": "SD_SCK", "12": "SD_MOSI",
            "13": "NC", "14": "NC", "15": "GND", "16": "NC",
            "23": "NC", "24": "NC", "25": "ESP_IO0", "26": "BT_LED_DRV",
            "27": "NC", "28": "NC", "29": "IPC_SPI_CSN", "30": "IPC_SPI_SCK", "31": "IPC_SPI_MISO",
            "33": "BT_PAIR_BTN_N", "34": "ESP_RXD0", "35": "ESP_TXD0",
            "36": "NC", "37": "IPC_SPI_MOSI", "38": "GND", "39": "GND",
        })

        self.place_fp(
            "J_ESP", "ESP_UART_1x04", "Connector_PinHeader_2.54mm", "PinHeader_1x04_P2.54mm_Vertical",
            162.8, 78.5, 0.0, dnp=True,
            mfg="Generic", mpn="HDR-1X04-2.54",
            desc="Optional 1x4 2.54mm ESP32 UART Flash Header (USER SOLDER / DNP)",
            ref_offset=(0.0, -2.8),
        )
        self.bind("J_ESP", {"1": "GND", "2": "ESP_IO0", "3": "ESP_RXD0", "4": "ESP_TXD0"})

        self.place_fp("C15", "22uF", "Capacitor_SMD", "C_0805_2012Metric", 136.8, 52.8, 0, mfg="Murata", mpn="GRM21BR61C226ME44L", desc="CAP CER 22UF 16V X5R 0805", ref_offset=(-2.8, 0))
        self.bind("C15", {"1": "GND", "2": "+3V3"})
        self.place_fp("C16", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 136.8, 55.8, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(-2.6, 0))
        self.bind("C16", {"1": "GND", "2": "+3V3"})
        self.place_fp("R29", "10k", "Resistor_SMD", "R_0603_1608Metric", 136.8, 58.6, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 ESP EN", ref_offset=(-2.6, 0))
        self.bind("R29", {"1": "+3V3", "2": "ESP_EN"})
        self.place_fp("C17", "1uF", "Capacitor_SMD", "C_0603_1608Metric", 136.8, 61.4, 0, mfg="Samsung", mpn="CL10B105KO8NNNC", desc="CAP CER 1UF 16V X7R 0603 ESP EN RC", ref_offset=(-2.6, 0))
        self.bind("C17", {"1": "GND", "2": "ESP_EN"})
        self.place_fp("R30", "10k", "Resistor_SMD", "R_0603_1608Metric", 145.0, 74.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 ESP IO0", ref_offset=(0, 1.4))
        self.bind("R30", {"1": "ESP_IO0", "2": "+3V3"})
        self.place_fp("R31", "10k", "Resistor_SMD", "R_0603_1608Metric", 155.0, 74.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 IPC CS", ref_offset=(0, 1.4))
        self.bind("R31", {"1": "IPC_SPI_CSN", "2": "+3V3"})

        # 8. Front-Right Push-Push microSD Card Slot (J_SD)
        self.place_fp(
            "J_SD", "microSD_PushPush", "Connector_Card", "microSD_HC_Hirose_DM3AT-SF-PEJM5",
            150.0, 121.15, 0.0,
            mfg="Hirose", mpn="DM3AT-SF-PEJM5",
            desc="microSD Push-Push SMD Card Connector",
            ref_offset=(-9.8, -1.5),
        )
        self.bind("J_SD", {
            "1": "NC", "2": "SD_CSN", "3": "SD_MOSI", "4": "+3V3",
            "5": "SD_SCK", "6": "GND", "7": "SD_MISO", "8": "NC",
            "9": "SD_CDN", "10": "GND", "SH": "GND",
        })
        self.place_fp("C18", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 149.0, 109.2, 0, mfg="Murata", mpn="GRM188R71H104KA93D", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -1.4))
        self.bind("C18", {"1": "+3V3", "2": "GND"})
        self.place_fp("R32", "10k", "Resistor_SMD", "R_0603_1608Metric", 154.0, 109.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 SD CS", ref_offset=(0, -1.4))
        self.bind("R32", {"1": "SD_CSN", "2": "+3V3"})
        self.place_fp("R33", "10k", "Resistor_SMD", "R_0603_1608Metric", 158.8, 109.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 SD MOSI", ref_offset=(0, -1.4))
        self.bind("R33", {"1": "SD_MOSI", "2": "+3V3"})
        self.place_fp("R34", "10k", "Resistor_SMD", "R_0603_1608Metric", 144.0, 109.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 SD MISO", ref_offset=(0, -1.4))
        self.bind("R34", {"1": "SD_MISO", "2": "+3V3"})
        self.place_fp("R35", "10k", "Resistor_SMD", "R_0603_1608Metric", 139.2, 109.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 SD CD", ref_offset=(0, -1.4))
        self.bind("R35", {"1": "SD_CDN", "2": "+3V3"})

        # 9. Front-Edge Tactile Buttons (RESET, BT PAIR, BOOTSEL) + Bluetooth LED
        self.place_fp("SW1", "RESET", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 103.0, 123.8, 0, mfg="C&K", mpn="KSC621J LFS", desc="Tactile Switch SPST-NO SMD 6.2x6.2mm RESET", ref_offset=(0, -4.6))
        self.bind("SW1", {"1": "RP_RUN", "2": "GND"})

        self.place_fp("SW2", "BT_PAIR", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 114.0, 123.8, 0, mfg="C&K", mpn="KSC621J LFS", desc="Tactile Switch SPST-NO SMD 6.2x6.2mm BT PAIR", ref_offset=(0, -4.6))
        self.bind("SW2", {"1": "BT_PAIR_BTN_N", "2": "GND"})
        self.place_fp("R36", "10k", "Resistor_SMD", "R_0603_1608Metric", 114.0, 116.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603", ref_offset=(0, -1.4))
        self.bind("R36", {"1": "BT_PAIR_BTN_N", "2": "+3V3"})

        self.place_fp("D2", "BT_BLUE", "LED_SMD", "LED_0603_1608Metric", 121.0, 124.2, -90, mfg="Lite-On", mpn="LTST-C191TBKT", desc="LED BLUE 0603 BT STATUS", ref_offset=(0, 2.2))
        self.bind("D2", {"1": "GND", "2": "BT_LED_A"})
        self.place_fp("R37", "1k", "Resistor_SMD", "R_0603_1608Metric", 121.0, 118.5, 90, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", ref_offset=(-1.7, 0))
        self.bind("R37", {"1": "BT_LED_A", "2": "BT_LED_DRV"})

        self.place_fp("SW3", "BOOTSEL", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 128.5, 123.8, 0, mfg="C&K", mpn="KSC621J LFS", desc="Tactile Switch SPST-NO SMD 6.2x6.2mm BOOTSEL", ref_offset=(0, -4.6))
        self.bind("SW3", {"1": "BOOTSEL_BTN_N", "2": "GND"})
        self.place_fp("R38", "1k", "Resistor_SMD", "R_0603_1608Metric", 128.5, 116.5, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 BOOTSEL", ref_offset=(0, -1.4))
        self.bind("R38", {"1": "QSPI_SS_N", "2": "BOOTSEL_BTN_N"})

    def add_silkscreen_artwork(self):
        b = self.board

        def add_text(txt, x, y, size=1.2, thick=0.18, bold=False):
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

        add_text("JOKI ENTERTAINMENT SYSTEM", 121.0, 100.8, size=1.45, thick=0.23, bold=True)
        add_text("65C02 + Z80 + RP2350B + USB-C HOST", 121.0, 103.6, size=0.90, thick=0.14)
        add_text("tinycomputers.io  ·  REV 0.5", 121.0, 106.0, size=0.85, thick=0.14)

        # Twin Framed CPU Bays (no "(HAND-SOLDER)" text per user preference)
        for x0, x1, label in [
            (42.1, 62.3, "W65C02S CPU"),
            (68.6, 88.8, "Z84C00 Z80 CPU"),
        ]:
            box = [(x0, 67.6), (x1, 67.6), (x1, 121.8), (x0, 121.8)]
            for i in range(4):
                s = pcbnew.PCB_SHAPE(b)
                s.SetShape(pcbnew.SHAPE_T_SEGMENT)
                s.SetLayer(pcbnew.F_SilkS)
                s.SetWidth(mm(0.18))
                s.SetStart(pt(*box[i]))
                s.SetEnd(pt(*box[(i + 1) % 4]))
                b.Add(s)
            add_text(label, 0.5 * (x0 + x1), 124.0, size=0.85, thick=0.14, bold=True)

        add_text("USB-C PWR/DBG", 54.5, 64.2, size=0.80, thick=0.13)
        add_text("USB-C ACC HOST", 76.5, 64.2, size=0.80, thick=0.13, bold=True)
        add_text("HDMI A/V", 101.8, 46.8, size=0.85, thick=0.14, bold=True)
        add_text("BT / WI-FI", 135.5, 48.2, size=0.8, thick=0.13)
        add_text("RESET", 103.0, 128.4, size=0.8, thick=0.13, bold=True)
        add_text("PAIR", 114.0, 128.4, size=0.8, thick=0.13, bold=True)
        add_text("BOOT", 128.5, 128.4, size=0.8, thick=0.13, bold=True)
        add_text("microSD", 138.2, 125.0, size=0.85, thick=0.14, bold=True)

    def add_track(self, x1, y1, x2, y2, layer, net_name, width=0.18, locked=False):
        if abs(x1 - x2) < 1e-4 and abs(y1 - y2) < 1e-4:
            return
        t = pcbnew.PCB_TRACK(self.board)
        t.SetStart(pt(x1, y1))
        t.SetEnd(pt(x2, y2))
        t.SetLayer(layer)
        t.SetWidth(mm(width))
        t.SetNet(self.nets[net_name])
        if locked:
            t.SetLocked(True)
        self.board.Add(t)

    def preroute_hstx_hdmi(self):
        """Lock straight-line zero-via HSTX differential pairs on F.Cu before Freerouting."""
        hstx_spec = [
            ("U2", "19", "R12", "J_HDMI", "1", "HSTX_D2P", "HDMI_D2P"),
            ("U2", "18", "R13", "J_HDMI", "3", "HSTX_D2N", "HDMI_D2N"),
            ("U2", "17", "R14", "J_HDMI", "4", "HSTX_D1P", "HDMI_D1P"),
            ("U2", "16", "R15", "J_HDMI", "6", "HSTX_D1N", "HDMI_D1N"),
            ("U2", "14", "R16", "J_HDMI", "7", "HSTX_D0P", "HDMI_D0P"),
            ("U2", "13", "R17", "J_HDMI", "9", "HSTX_D0N", "HDMI_D0N"),
            ("U2", "12", "R18", "J_HDMI", "10", "HSTX_CKP", "HDMI_CKP"),
            ("U2", "11", "R19", "J_HDMI", "12", "HSTX_CKN", "HDMI_CKN"),
        ]
        fan_steps = [0, 1, 2, 3, 3, 2, 1, 0]
        for idx, (u2_ref, u2_pin, r_ref, h_ref, h_pin, s_net, d_net) in enumerate(hstx_spec):
            p_src = self.footprints[u2_ref].FindPadByNumber(u2_pin).GetPosition()
            fp_r = self.footprints[r_ref]
            rp1 = fp_r.FindPadByNumber("1")
            rp2 = fp_r.FindPadByNumber("2")
            p_r_src = rp1.GetPosition() if rp1.GetNetname() == s_net else rp2.GetPosition()
            p_r_dst = rp1.GetPosition() if rp1.GetNetname() == d_net else rp2.GetPosition()
            p_dst = self.footprints[h_ref].FindPadByNumber(h_pin).GetPosition()

            sx, sy = to_mm(p_src.x), to_mm(p_src.y)
            rsx, rsy = to_mm(p_r_src.x), to_mm(p_r_src.y)
            rdx, rdy = to_mm(p_r_dst.x), to_mm(p_r_dst.y)
            dx, dy = to_mm(p_dst.x), to_mm(p_dst.y)

            ymid1 = sy - 1.15 - fan_steps[idx] * 0.55
            self.add_track(sx, sy, sx, ymid1, pcbnew.F_Cu, s_net, 0.16, locked=True)
            self.add_track(sx, ymid1, rsx, rsy, pcbnew.F_Cu, s_net, 0.16, locked=True)

            ymid2 = dy + 1.45 + fan_steps[idx] * 0.55
            self.add_track(rdx, rdy, dx, ymid2, pcbnew.F_Cu, d_net, 0.16, locked=True)
            self.add_track(dx, ymid2, dx, dy, pcbnew.F_Cu, d_net, 0.16, locked=True)

    def add_inner_power_planes(self, fill: bool = False):
        # Chamfered zone polygon 0.65mm inside Edge.Cuts + notched around ESP32 antenna keepout!
        m = 0.65
        c = CORNER_R
        poly_pts = [
            (BX0 + c, BY0 + m),
            (125.5, BY0 + m),
            (125.5, 51.0),
            (BX1 - m, 51.0),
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
        pro_path = os.path.join(OUT_DIR, "jes_phase0.kicad_pro")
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
            "meta": {"filename": "jes_phase0.kicad_pro", "version": 1},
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

        bom_csv = os.path.join(FAB_DIR, "jes_phase0_pcbway_bom.csv")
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

        cpl_csv = os.path.join(FAB_DIR, "jes_phase0_pcbway_centroid_pos.csv")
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
    ap.add_argument("--dsn", default=os.path.join(OUT_DIR, "jes_phase0.dsn"))
    ap.add_argument("--ses", default=os.path.join(OUT_DIR, "jes_phase0.ses"))
    args = ap.parse_args()

    pcb_path = os.path.join(OUT_DIR, "jes_phase0.kicad_pcb")

    if args.stage == "prepare":
        builder = JESBoardBuilder()
        builder.add_outline()
        builder.populate_components()
        builder.add_silkscreen_artwork()
        builder.preroute_hstx_hdmi()
        builder.add_inner_power_planes(fill=False)
        builder.write_project_and_fab_csvs()
        pcbnew.SaveBoard(pcb_path, builder.board)
        ok = pcbnew.ExportSpecctraDSN(builder.board, args.dsn)
        print(f"Prepared unrouted PCB & exported DSN ({ok}): {args.dsn}")
    elif args.stage == "finalize":
        board = pcbnew.LoadBoard(pcb_path)
        board.GetDesignSettings().m_HoleClearance = mm(0.18)
        ok = pcbnew.ImportSpecctraSES(board, args.ses)
        print(f"Imported Freerouting SES ({ok}): {args.ses}")

        # Pull any bottom-edge-hugging BT_PAIR_BTN_N F.Cu trace (which Freerouting
        # squeezed under J_SD.SH at y=129.72 mm, 0.20 mm from BY1=130.0 mm) onto
        # open B.Cu at y=128.0 mm (2.0 mm inside the board edge) via two vias.
        bt_edge_segs = [
            t for t in board.GetTracks()
            if type(t).__name__ == "PCB_TRACK"
            and t.GetNetname() == "BT_PAIR_BTN_N"
            and t.GetLayer() == pcbnew.F_Cu
            and (to_mm(t.GetStart().y) > BY1 - 0.45 or to_mm(t.GetEnd().y) > BY1 - 0.45)
        ]
        if bt_edge_segs:
            bt_net = bt_edge_segs[0].GetNet()
            # Identify the two outer endpoints (the ones that appear only once).
            counts = defaultdict(int)
            for seg in bt_edge_segs:
                counts[(seg.GetStart().x, seg.GetStart().y)] += 1
                counts[(seg.GetEnd().x, seg.GetEnd().y)] += 1
            endpoints = [pt for pt, c in counts.items() if c == 1]
            if len(endpoints) == 2:
                endpoints.sort(key=lambda pt: pt[0])
                (x1, y1), (x2, y2) = endpoints
                for seg in bt_edge_segs:
                    board.Remove(seg)
                y_run = mm(BY1 - 2.00)  # y = 128.00 mm (well inside 0.30 mm edge rule & below SW2.2)
                # Drop on F.Cu from (x1, y1) down to (x1, y_run) to stay well clear of SW2.2 pad,
                # then drop via to B.Cu and run horizontally underneath J_SD to (x2, y2).
                f_drop = pcbnew.PCB_TRACK(board)
                f_drop.SetStart(pcbnew.VECTOR2I(x1, y1))
                f_drop.SetEnd(pcbnew.VECTOR2I(x1, y_run))
                f_drop.SetLayer(pcbnew.F_Cu)
                f_drop.SetWidth(mm(0.16))
                f_drop.SetNet(bt_net)
                board.Add(f_drop)
                for vx, vy in [(x1, y_run), (x2, y2)]:
                    via = pcbnew.PCB_VIA(board)
                    via.SetPosition(pcbnew.VECTOR2I(vx, vy))
                    via.SetWidth(mm(0.50))
                    via.SetDrill(mm(0.25))
                    via.SetViaType(pcbnew.VIATYPE_THROUGH)
                    via.SetNet(bt_net)
                    board.Add(via)
                pts = [
                    (x1, y_run),
                    (x2 - (y_run - y2), y_run),
                    (x2, y2),
                ]
                for (ax, ay), (bx, by) in zip(pts, pts[1:]):
                    if ax == bx and ay == by:
                        continue
                    trk = pcbnew.PCB_TRACK(board)
                    trk.SetStart(pcbnew.VECTOR2I(ax, ay))
                    trk.SetEnd(pcbnew.VECTOR2I(bx, by))
                    trk.SetLayer(pcbnew.B_Cu)
                    trk.SetWidth(mm(0.16))
                    trk.SetNet(bt_net)
                    board.Add(trk)
                print("Rerouted bottom-edge BT_PAIR_BTN_N segment onto B.Cu at y=128.00mm (2.0mm edge clearance).")

        # Pull any +3V3 F.Cu junction passing under L2 (Bourns SRN4018 taller 3.60mm pads)
        # from y~64.17mm down to y=64.50mm and x~96.55mm so clearance to L2.1 (BUCK_SW) is >0.40mm.
        l2_v33_segs = [
            t for t in board.GetTracks()
            if type(t).__name__ == "PCB_TRACK"
            and t.GetNetname() == "+3V3"
            and t.GetLayer() == pcbnew.F_Cu
            and (
                (91.5 < to_mm(t.GetStart().x) < 96.3 and 64.0 < to_mm(t.GetStart().y) < 64.3)
                or (91.5 < to_mm(t.GetEnd().x) < 96.3 and 64.0 < to_mm(t.GetEnd().y) < 64.3)
            )
        ]
        if l2_v33_segs:
            y_new = mm(64.50)
            x_tee_new = mm(96.55)
            v33_net = l2_v33_segs[0].GetNet()
            for t in l2_v33_segs:
                s, e = t.GetStart(), t.GetEnd()
                sx, sy, ex, ey = to_mm(s.x), to_mm(s.y), to_mm(e.x), to_mm(e.y)
                # Horizontal segment (91.79, 64.17) -> (96.11, 64.17)
                if 64.0 < sy < 64.3 and 64.0 < ey < 64.3:
                    t.SetStart(pcbnew.VECTOR2I(s.x, y_new))
                    t.SetEnd(pcbnew.VECTOR2I(x_tee_new, y_new))
                elif 64.0 < sy < 64.3:
                    if sx > 95.0 and ey > 65.0:
                        # Vertical drop downward from tee: add tiny horizontal jog to keep x=96.1124 lower trace intact
                        t.SetStart(pcbnew.VECTOR2I(s.x, y_new))
                    elif sx > 95.0:
                        # Diagonal up-right into L2.2 (+3V3)
                        t.SetStart(pcbnew.VECTOR2I(x_tee_new, y_new))
                        t.SetEnd(pcbnew.VECTOR2I(mm(98.325), mm(62.725)))
                    else:
                        t.SetStart(pcbnew.VECTOR2I(s.x, y_new))
                elif 64.0 < ey < 64.3:
                    if ex > 95.0 and sy > 65.0:
                        t.SetEnd(pcbnew.VECTOR2I(e.x, y_new))
                    elif ex > 95.0:
                        t.SetEnd(pcbnew.VECTOR2I(x_tee_new, y_new))
                        t.SetStart(pcbnew.VECTOR2I(mm(98.325), mm(62.725)))
                    else:
                        t.SetEnd(pcbnew.VECTOR2I(e.x, y_new))
            print("Shifted +3V3 junction below L2 (SRN4018) to y=64.50mm for >0.40mm clearance.")

        for z in board.Zones():
            z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
        pcbnew.SaveBoard(pcb_path, board)
        print(f"Saved finalized 4-layer routed PCB: {pcb_path}")


if __name__ == "__main__":
    main()
