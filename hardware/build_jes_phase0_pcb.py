#!/usr/bin/env python3
"""
Programmatic KiCad 10 PCB Generator + Specctra DSN/SES Freerouting Pipeline
for the Joki Entertainment System (`JES-01` Rev 0.9) Dual-CPU (W65C02S + Z84C00 Z80) Motherboard.

Modes:
  --stage prepare   Build clean placed board + locked HSTX/ESD HDMI, SMPS, 12MHz crystal + sanitized .dsn
  --stage finalize  Import Freerouting .ses, insert 3x3 RP2350B EP Pad 81 vias, pour solid 4-layer planes
"""

import argparse
import csv
import json
import math
import os
import re
import pcbnew
import wx

from bom_helper import alternates, one_line_per_part

# Handling notes on the parts list, from the makers' data sheets
CONSOLE_NOTES = {
    "W25Q128JVSIQ": " - Approved alternate: W25Q64JVSSIQ. Never a type that ends in SNIQ: its body is too narrow for these pads",
    "T520B157M006ATE035": " - POLARIZED: the stripe on the part is plus (+) and goes to pad 1 (+5V_ACC), at the bar printed on the board",
    "DM3AT-SF-PEJM5": " - Do not wash after soldering, 250 C peak at most",
    "ESP32-WROOM-32E-N8": " - One reflow only, no washing, no ultrasonic bath",
    "RC0603FR-073K3L": " - R77 to R84 stand inside the outline of U1B: FIT THEM",
    "GRM31CR61A476KE15L": " - No +/-20% substitutes: it has to keep at least 16 uF at 5 V",
    "WSL1206R2000FEA": " - Approved alternate: WSL1206R2000FEA18 or Vishay RCWE1206R200FKEA (both 0.2 ohm, 1%, 0.5 W). Never a 0 ohm link",
}
from rp2350_core import RP2350Core, L1_NOTE, pour as pour_rp2350_core, skip_centre_pad, trim_loose_ends

wx.DisableAsserts()
_WX_APP = wx.App(False)

FP_DIR = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints"
OUT_DIR = os.path.dirname(os.path.abspath(__file__))
CUSTOM_PRETTY_DIR = os.path.join(OUT_DIR, "JES_Custom.pretty")
FAB_DIR = os.path.join(OUT_DIR, "fab", "pcbway")

# Board envelope: 136 mm x 86 mm centered on A4 sheet (twin DIP-40 bays on left, media/RF/storage on right)
BX0, BY0 = 32.0, 44.0
BW, BH = 136.0, 86.0
BX1, BY1 = BX0 + BW, BY0 + BH
CORNER_R = 3.0

POWER_NETS = [
    "GND", "+3V3", "VBUS_RAW", "+5V_VBUS", "+5V_ACC", "+5V_HDMI",
    "BUCK_SW", "+1V1", "VREG_LX", "VREG_AVDD",
]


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

        # Configure default netclass for 0.40mm-pitch QFN-80 + PCBWay standard 4-layer rules (6 mil / 0.15mm)
        nc = ds.m_NetSettings.GetDefaultNetclass()
        nc.SetClearance(mm(0.15))
        nc.SetTrackWidth(mm(0.16))
        nc.SetViaDiameter(mm(0.50))
        nc.SetViaDrill(mm(0.25))

        tb = b.GetTitleBlock()
        tb.SetTitle("Joki Entertainment System (JES-01) - Dual-CPU + USB-C Host Console")
        tb.SetCompany("Joki Entertainment Systems / https://tinycomputers.io/")
        tb.SetRevision("v0.9")
        tb.SetDate("2026-12-24")
        tb.SetComment(1, "STACKUP: 4 layers, one 2116 prepreg (0.11 mm) L1-L2 and L3-L4, 1.6 mm total. HDMI pairs come out near 100 ohm over In1.Cu GND")

        for name in [
            "GND", "+3V3", "VBUS_RAW", "+5V_VBUS", "+5V_HDMI", "+5V_ACC",
            "+1V1", "VREG_LX", "VREG_AVDD",
            "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN", "USB_DP", "USB_DM",
            "ACC_CC1", "ACC_CC2", "ACC_CC1_SENSE", "ACC_CC2_SENSE",
            "ACC_DP_CONN", "ACC_DM_CONN", "USB_HOST_DP", "USB_HOST_DM",
            "ACC_VBUS_EN", "ACC_FAULT_N", "EXP_CS_N",
            "LED_6502_DRV", "LED_6502_A",
            "LED_Z80_DRV", "LED_Z80_K", "LED_Z80_A",
            "LED_ACC_DRV", "LED_ACC_A",
            "BUCK_SW", "BUCK_BST", "BUCK_FB",
            "XIN", "XOUT_R", "XOUT",
            "QSPI_SCLK", "QSPI_SD0", "QSPI_SD1", "QSPI_SD2", "QSPI_SD3",
            "QSPI_SS_N", "BOOTSEL_BTN_N", "PSRAM_CS_N", "RP_RUN", "SWCLK", "SWDIO",
            *[f"CPU_A{i}" for i in range(16)],
            *[f"CPU_D{i}" for i in range(8)],
            "BUS_RW_N", "CPU_RESB", "Z80_RESB", "CPU_NMIB", "Z80_NMI_N", "CPU_IRQB",
            "CPU_PHI2_SRC", "CPU_PHI2", "CPU_SYNC",
            "CPU_RDY_6502", "BE_6502", "CPU_SOB", "CPU_VPB",
            "Z80_CLK_SRC", "Z80_CLK", "Z80_BUSRQ_N", "Z80_BUSAK_N", "Z80_M1_N", "Z80_WAIT_N",
            "Z80_MREQ_N", "Z80_IORQ_N", "Z80_RD_N", "Z80_NO_RW", "Z80_MREQ_QUAL_N",
            # 5 V side of the Z80's level shifters U17..U20 and its clock driver U21
            *[f"Z5_A{i}" for i in range(16)],
            *[f"Z5_D{i}" for i in range(8)],
            "Z5_MREQ_N", "Z5_IORQ_N", "Z5_RD_N", "Z5_WR_N", "Z5_M1_N", "Z5_BUSAK_N",
            "Z80_CLK_DRV", "VBUS_DAMP",
            "HSTX_D2P", "HSTX_D2N", "HSTX_D1P", "HSTX_D1N",
            "HSTX_D0P", "HSTX_D0N", "HSTX_CKP", "HSTX_CKN",
            "HDMI_D2P", "HDMI_D2N", "HDMI_D1P", "HDMI_D1N",
            "HDMI_D0P", "HDMI_D0N", "HDMI_CKP", "HDMI_CKN",
            "HDMI_HPD", "HDMI_SCL", "HDMI_SDA",
            "IPC_SPI_SCK", "IPC_SPI_MOSI", "IPC_SPI_MISO", "IPC_SPI_CSN", "ESP_SPI_MISO",
            "ESP_EN_DRV", "ESP_EN", "ESP_IO0",
            "ESP_RXD0", "ESP_TXD0", "J_ESP_RXD0", "J_ESP_TXD0",
            "SD_CSN", "SD_SCK", "SD_MOSI", "SD_MISO", "SD_CDN", "SD_DAT1", "SD_DAT2",
            "BT_PAIR_BTN_N", "BT_LED_DRV", "BT_LED_K", "BT_LED_A", "PWR_LED_A",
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
            elif sy > ymax or ey > ymax:
                if abs(ex - sx) < 1e-4:
                    gi.SetStart(pt(sx, min(sy, ymax)))
                    gi.SetEnd(pt(ex, min(ey, ymax)))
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
            fp.Reference().SetTextSize(pcbnew.VECTOR2I(mm(0.82), mm(0.82)))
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

    def _open_socket_window(self, fp):
        """
        The Z80's socket is an open frame: its two side rails cover 2.9 mm from the pin rows inwards, and the middle is free.
        An inner outline tells KiCad so, which lets it check the parts in there against the rails.
        """
        xs = [to_mm(pad.GetPosition().x) for pad in fp.Pads()]
        ys = [to_mm(pad.GetPosition().y) for pad in fp.Pads()]
        x0, x1, y0, y1 = min(xs) + 2.9, max(xs) - 2.9, min(ys) + 1.0, max(ys) - 1.0
        for a, b in (((x0, y0), (x1, y0)), ((x1, y0), (x1, y1)), ((x1, y1), (x0, y1)), ((x0, y1), (x0, y0))):
            line = pcbnew.PCB_SHAPE(fp)
            line.SetShape(pcbnew.SHAPE_T_SEGMENT)
            line.SetLayer(pcbnew.F_CrtYd)
            line.SetWidth(mm(0.05))
            line.SetStart(pt(*a))
            line.SetEnd(pt(*b))
            fp.Add(line)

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
    def _attach_seated_dip40_3d_and_widen_drills(fp: pcbnew.FOOTPRINT):
        # Widen DIP-40 socket drills from 0.80 -> 0.95 mm (1.65 mm pad) for universal stamped & machined sockets
        for pad in fp.Pads():
            pad.SetDrillSize(pcbnew.VECTOR2I(mm(0.95), mm(0.95)))
            pad.SetSize(pcbnew.VECTOR2I(mm(1.65), mm(1.65)))
        chip_3d = pcbnew.FP_3DMODEL()
        chip_3d.m_Filename = "${KICAD10_3DMODEL_DIR}/Package_DIP.3dshapes/DIP-40_W15.24mm.step"
        chip_3d.m_Scale = pcbnew.VECTOR3D(1.0, 1.0, 1.0)
        chip_3d.m_Offset = pcbnew.VECTOR3D(0.0, 0.0, 2.8)
        chip_3d.m_Rotation = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        chip_3d.m_Show = True
        fp.Models().push_back(chip_3d)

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
        # 1. Mechanical M3 Mounting Holes (H2 outside ESP32 antenna courtyard)
        self.place_fp("H1", "M3", "MountingHole", "MountingHole_3.2mm_M3_Pad", 36.5, 48.5, dnp=True, hide_ref=True)
        self.bind("H1", {"1": "GND"})

        self.place_fp("H2", "M3", "MountingHole", "MountingHole_3.2mm_M3_Pad", 164.2, 55.5, dnp=True, hide_ref=True)
        self.bind("H2", {"1": "GND"})

        self.place_fp("H3", "M3", "MountingHole", "MountingHole_3.2mm_M3_Pad", 36.5, 125.5, dnp=True, hide_ref=True)
        self.bind("H3", {"1": "GND"})

        self.place_fp("H4", "M3", "MountingHole", "MountingHole_3.2mm_M3_Pad", 164.2, 125.5, dnp=True, hide_ref=True)
        self.bind("H4", {"1": "GND"})

        # 2A. U1A: Socketed WDC W65C02S6TPG-14 (DIP-40 Bay A, 0.95mm drills, CPU_RESB dedicated to U1A.40 ONLY!)
        u1a = self.place_fp(
            "U1A", "W65C02S6TPG-14", "Package_DIP", "DIP-40_W15.24mm_Socket",
            44.5, 72.0, 0.0, dnp=True,
            mfg="Western Design Center", mpn="W65C02S6TPG-14",
            desc="8-Bit CMOS 65C02 Microprocessor PDIP-40 + Socket Assmann A 40-LC-TT (0.95mm PTH, USER SOLDER)",
            ref_offset=(7.62, -2.5),
        )
        self._attach_seated_dip40_3d_and_widen_drills(u1a)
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

        # 2B. U1B: Socketed Zilog Z84C0010PEG CMOS Z80 (DIP-40 Bay B, 0.95mm drills, split Z80_RESB + ~BUSACK + ~M1!)
        u1b = self.place_fp(
            "U1B", "Z84C0010PEG", "Package_DIP", "DIP-40_W15.24mm_Socket",
            71.0, 72.0, 0.0, dnp=True,
            mfg="Zilog", mpn="Z84C0010PEG",
            desc="8-Bit CMOS Z80 Microprocessor 10MHz PDIP-40 + Socket Assmann A 40-LC-TT (0.95mm PTH, USER SOLDER)",
            ref_offset=(7.62, -2.5),
        )
        self._attach_seated_dip40_3d_and_widen_drills(u1b)
        self._open_socket_window(u1b)
        # The Z80 runs at 5 V, as Zilog specifies. What it drives reaches the 3.3 V bus through U17..U20. Its other inputs
        # (IRQ, NMI, WAIT, BUSRQ, RESET) count as high from 2.2 V, so 3.3 V drives them directly. The clock needs a 5 V swing.
        # The data lines also run towards the Z80, and there U19 lets a high through only up to about 2.0 to 2.2 V.
        # R77..R84 pull it the rest of the way (TI SCDA008C, 4.11).
        self.bind("U1B", {
            "1": "Z5_A11", "2": "Z5_A12", "3": "Z5_A13", "4": "Z5_A14", "5": "Z5_A15",
            "6": "Z80_CLK",
            "7": "Z5_D4", "8": "Z5_D3", "9": "Z5_D5", "10": "Z5_D6",
            "11": "+5V_VBUS",
            "12": "Z5_D2", "13": "Z5_D7", "14": "Z5_D0", "15": "Z5_D1",
            "16": "CPU_IRQB", "17": "Z80_NMI_N", "18": "NC",
            "19": "Z5_MREQ_N", "20": "Z5_IORQ_N", "21": "Z5_RD_N", "22": "Z5_WR_N",
            "23": "Z5_BUSAK_N", "24": "Z80_WAIT_N", "25": "Z80_BUSRQ_N", "26": "Z80_RESB",
            "27": "Z5_M1_N", "28": "NC", "29": "GND",
            "30": "Z5_A0", "31": "Z5_A1", "32": "Z5_A2", "33": "Z5_A3",
            "34": "Z5_A4", "35": "Z5_A5", "36": "Z5_A6", "37": "Z5_A7",
            "38": "Z5_A8", "39": "Z5_A9", "40": "Z5_A10",
        })
        for ref, pin, x, y in Z80_DATA_PULLUPS:
            net = self.footprints["U1B"].FindPadByNumber(pin).GetNetname()
            self.place_fp(ref, "3.3k", "Resistor_SMD", "R_0603_1608Metric", x, y, 0, mfg="Yageo", mpn="RC0603FR-073K3L", desc="RES 3.3K 1% 0603 (Z80 DATA PU)", ref_offset=(4.4, 0))
            self.bind(ref, {"1": net, "2": "+3V3"})

        # Optional 1x8 Dual-CPU Logic Analyzer Header left of U1A (DNP)
        self.place_fp(
            "J_DBG", "LOGIC_DBG_1x08", "Connector_PinHeader_2.54mm", "PinHeader_1x08_P2.54mm_Vertical",
            35.4, 77.08, 0.0, dnp=True,
            mfg="Harwin", mpn="M20-9990846",
            desc="Optional 1x8 2.54mm Dual-CPU Bus Probe Header (USER SOLDER / DNP)",
            ref_offset=(0.0, -3.2),
        )
        self.bind("J_DBG", {
            "1": "GND", "2": "BE_6502", "3": "CPU_PHI2", "4": "CPU_SYNC",
            "5": "Z80_BUSRQ_N", "6": "Z80_CLK_SRC", "7": "Z80_MREQ_QUAL_N", "8": "BUS_RW_N",
        })

        # U1A Left-Side Pull-ups & Decoupling
        self.place_fp("R1", "3.3k", "Resistor_SMD", "R_0603_1608Metric", 39.8, 74.54, 0, mfg="Yageo", mpn="RC0603FR-073K3L", desc="RES 3.3K 1% 0603 6502 RDY PU", ref_offset=(0, -1.4))
        self.bind("R1", {"1": "+3V3", "2": "CPU_RDY_6502"})
        self.place_fp("R2", "3.3k", "Resistor_SMD", "R_0603_1608Metric", 39.8, 79.62, 0, mfg="Yageo", mpn="RC0603FR-073K3L", desc="RES 3.3K 1% 0603 SHARED IRQB PU", ref_offset=(0, -1.4))
        self.bind("R2", {"1": "+3V3", "2": "CPU_IRQB"})
        self.place_fp("R3", "3.3k", "Resistor_SMD", "R_0603_1608Metric", 39.8, 84.70, 0, mfg="Yageo", mpn="RC0603FR-073K3L", desc="RES 3.3K 1% 0603 W65C02S NMIB PU", ref_offset=(0, -1.4))
        self.bind("R3", {"1": "+3V3", "2": "CPU_NMIB"})
        self.place_fp("C1", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 39.8, 89.78, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -1.4))
        self.bind("C1", {"1": "GND", "2": "+3V3"})
        self.place_fp("C2", "1uF", "Capacitor_SMD", "C_0603_1608Metric", 39.8, 93.50, 0, mfg="Samsung", mpn="CL10B105KO8NNNC", desc="CAP CER 1UF 16V X7R 0603", ref_offset=(0, 1.4))
        self.bind("C2", {"1": "GND", "2": "+3V3"})

        # Level shifters of the 5 V Z80 (SN74CB3T3245: a bus switch that passes both ways and holds its 3.3 V side to 3.3 V).
        # Port A (pins 2..9) is always the 3.3 V bus and port B (pins 18..11) the Z80. The switches stay on.
        def z80_shifter(ref, x, y, rot, pairs, ref_offset):
            self.place_fp(ref, "SN74CB3T3245PW", "Package_SO", "TSSOP-20_4.4x6.5mm_P0.65mm", x, y, rot, mfg="Texas Instruments", mpn="SN74CB3T3245PWR", desc="8-Bit 2.5V/3.3V FET Bus Switch, 5V-Tolerant Level Shifter TSSOP-20 (Z80 BUS)", ref_offset=ref_offset)
            pads = {"1": "NC", "10": "GND", "19": "GND", "20": "+3V3"}
            for i, pair in enumerate(pairs):
                a, b_ = pair if pair else ("NC", "NC")
                pads[str(2 + i)], pads[str(18 - i)] = a, b_
            self.bind(ref, pads)

        z80_shifter("U17", 65.36, 76.7, 0, [(f"CPU_A{i}", f"Z5_A{i}") for i in (10, 11, 9, 12, 8, 13, 14, 15)], (0, -4.35))
        z80_shifter("U19", 65.36, 97.6, 0, [(f"CPU_D{i}", f"Z5_D{i}") for i in (4, 3, 5, 6, 2, 7, 0, 1)], (-2.1, 4.25))
        # The library's pin-1 arrow of these two would sit on the 65C02 socket's outline, so they get a dot above pin 1 instead
        for ref in ("U17", "U19"):
            fp = self.footprints[ref]
            for item in [g for g in fp.GraphicalItems() if isinstance(g, pcbnew.PCB_SHAPE) and g.GetLayer() == pcbnew.F_SilkS and g.GetShape() == pcbnew.SHAPE_T_POLY]:
                fp.Delete(item)
            x1, y1 = self.pad_xy(ref, "1")
            dot = pcbnew.PCB_SHAPE(self.board)
            dot.SetShape(pcbnew.SHAPE_T_CIRCLE)
            dot.SetLayer(pcbnew.F_SilkS)
            dot.SetFilled(True)
            dot.SetWidth(mm(0.05))
            dot.SetCenter(pt(x1 - 0.25, y1 - 0.55))
            dot.SetEnd(pt(x1 - 0.05, y1 - 0.55))
            self.board.Add(dot)
        z80_shifter("U18", 93.3, 84.0, 180, [(f"CPU_A{i}", f"Z5_A{i}") for i in range(8)], (0, -4.25))
        z80_shifter("U20", 93.3, 112.8, 180, [
            None, None, ("Z80_RD_N", "Z5_RD_N"), ("Z80_IORQ_N", "Z5_IORQ_N"),
            ("BUS_RW_N", "Z5_WR_N"), ("Z80_MREQ_N", "Z5_MREQ_N"), ("Z80_BUSAK_N", "Z5_BUSAK_N"), ("Z80_M1_N", "Z5_M1_N"),
        ], (0, -4.25))
        # 100 nF at pin 20 of each shifter
        for ref, x, y, hot, off in [("C42", 67.3, 70.8, "2", (0, -1.4)), ("C43", 91.2, 88.9, "1", (2.6, 0)), ("C44", 63.4, 92.3, "2", (0, -1.3)), ("C45", 91.2, 117.8, "1", (2.6, 0))]:
            self.place_fp(ref, "100nF", "Capacitor_SMD", "C_0603_1608Metric", x, y, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603 (Z80 SHIFTER)", ref_offset=off)
            self.bind(ref, {hot: "+3V3", "1" if hot == "2" else "2": "GND"})

        # Z80 clock at a full 5 V swing: Zilog wants at least VCC - 0.6 V on this pin
        self.place_fp("U21", "SN74AHCT1G125", "Package_TO_SOT_SMD", "SOT-23-5", 63.9, 83.6, 0, mfg="Texas Instruments", mpn="SN74AHCT1G125DBVR", desc="Single Bus Buffer, TTL Inputs, 5V Supply SOT-23-5 (Z80 CLOCK)", ref_offset=(-0.2, -2.3))
        self.bind("U21", {"1": "GND", "2": "Z80_CLK_SRC", "3": "GND", "4": "Z80_CLK_DRV", "5": "+5V_VBUS"})
        self.place_fp("C46", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 67.7, 81.95, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603 (Z80 CLOCK DRIVER)", hide_ref=True)
        self.bind("C46", {"1": "+5V_VBUS", "2": "GND"})

        # Small parts in the channel between the CPU sockets
        self.place_fp("R4", "10k", "Resistor_SMD", "R_0603_1608Metric", 63.5, 70.8, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 W65C02S RESB PD", ref_offset=(0, -1.4))
        self.bind("R4", {"1": "CPU_RESB", "2": "GND"})
        self.place_fp("R5", "10k", "Resistor_SMD", "R_0603_1608Metric", 63.4, 89.75, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 6502 SOB PU", ref_offset=(0, -1.3))
        self.bind("R5", {"1": "CPU_SOB", "2": "+3V3"})
        self.place_fp("R6", "33R", "Resistor_SMD", "R_0603_1608Metric", 63.4, 87.2, 0, mfg="Yageo", mpn="RC0603FR-0733RL", desc="RES 33R 1% 0603 6502 PHI2", ref_offset=(0, -1.3))
        self.bind("R6", {"1": "CPU_PHI2", "2": "CPU_PHI2_SRC"})
        self.place_fp("R7", "10k", "Resistor_SMD", "R_0603_1608Metric", 67.1, 87.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 6502 BE PD", ref_offset=(0, -1.3))
        self.bind("R7", {"1": "BE_6502", "2": "GND"})
        self.place_fp("R39", "10k", "Resistor_SMD", "R_0603_1608Metric", 67.1, 89.75, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 BUS_RW_N PU", ref_offset=(0, -1.3))
        self.bind("R39", {"1": "BUS_RW_N", "2": "+3V3"})
        self.place_fp("R40", "33R", "Resistor_SMD", "R_0603_1608Metric", 67.7, 84.7, 0, mfg="Yageo", mpn="RC0603FR-0733RL", desc="RES 33R 1% 0603 Z80 CLK", ref_offset=(0, -1.4))
        self.bind("R40", {"1": "Z80_CLK_DRV", "2": "Z80_CLK"})
        self.place_fp("C19", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 67.5, 92.3, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603 Z80 VCC", ref_offset=(0, -1.3))
        self.bind("C19", {"1": "GND", "2": "+5V_VBUS"})
        self.place_fp("C20", "1uF", "Capacitor_SMD", "C_0603_1608Metric", 67.5, 102.6, 0, mfg="Samsung", mpn="CL10B105KO8NNNC", desc="CAP CER 1UF 16V X7R 0603 Z80 VCC", ref_offset=(0, 1.4))
        self.bind("C20", {"1": "GND", "2": "+5V_VBUS"})

        # Z80 Right-Side Arbitration, Dedicated Reset/BUSACK/M1 Pulls & DRAM-Refresh Filter (U8, U9)
        self.place_fp("R62", "10k", "Resistor_SMD", "R_0603_1608Metric", 91.2, 92.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 Z80 M1_N PU", ref_offset=(0, -1.3))
        self.bind("R62", {"1": "Z80_M1_N", "2": "+3V3"})
        self.place_fp("R60", "10k", "Resistor_SMD", "R_0603_1608Metric", 91.2, 95.6, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 Z80_RESB PD", ref_offset=(0, -1.3))
        self.bind("R60", {"1": "Z80_RESB", "2": "GND"})
        self.place_fp("R61", "10k", "Resistor_SMD", "R_0603_1608Metric", 91.2, 99.0, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 Z80_BUSAK_N PU", ref_offset=(0, -1.3))
        self.bind("R61", {"1": "Z80_BUSAK_N", "2": "+3V3"})
        self.place_fp("R41", "10k", "Resistor_SMD", "R_0603_1608Metric", 92.4, 102.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 Z80 BUSRQ PD", ref_offset=(0, -1.3))
        self.bind("R41", {"1": "Z80_BUSRQ_N", "2": "GND"})
        self.place_fp("R42", "3.3k", "Resistor_SMD", "R_0603_1608Metric", 92.4, 106.2, 0, mfg="Yageo", mpn="RC0603FR-073K3L", desc="RES 3.3K 1% 0603 Z80 WAIT PU", ref_offset=(0, -1.3))
        self.bind("R42", {"1": "Z80_WAIT_N", "2": "+3V3"})

        self.place_fp("U8", "SN74LVC1G08", "Package_TO_SOT_SMD", "SOT-23-5", 101.2, 110.4, 0, mfg="Texas Instruments", mpn="SN74LVC1G08DBVR", desc="Single 2-Input Positive-AND Gate SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U8", {"1": "Z80_RD_N", "2": "BUS_RW_N", "3": "GND", "4": "Z80_NO_RW", "5": "+3V3"})
        self.place_fp("C21", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 105.2, 110.4, 90, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(2.2, 0))
        self.bind("C21", {"1": "+3V3", "2": "GND"})

        self.place_fp("U9", "SN74LVC1G32", "Package_TO_SOT_SMD", "SOT-23-5", 101.2, 115.6, 0, mfg="Texas Instruments", mpn="SN74LVC1G32DBVR", desc="Single 2-Input Positive-OR Gate SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U9", {"1": "Z80_MREQ_N", "2": "Z80_NO_RW", "3": "GND", "4": "Z80_MREQ_QUAL_N", "5": "+3V3"})
        self.place_fp("C22", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 105.2, 115.6, 90, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(2.2, 0))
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
            mfg="Raspberry Pi", mpn="SC1510-A4",
            desc="RP2350B Dual Cortex-M33 / Hazard3 48-GPIO MCU QFN-80",
            ref_offset=(6.5, -6.0),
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
            "33": "SWCLK", "34": "SWDIO", "35": "RP_RUN",
            "36": "IPC_SPI_MISO", "37": "IPC_SPI_CSN", "38": "Z80_MREQ_QUAL_N", "39": "Z80_IORQ_N",
            "40": "CPU_A0", "41": "+3V3",
            "42": "CPU_A1", "43": "CPU_A2", "44": "CPU_A3", "45": "CPU_A4",
            "46": "CPU_A5", "47": "CPU_A6", "48": "CPU_A7",
            "49": "CPU_A8", "50": "+3V3", "51": "+1V1",
            "52": "CPU_A9", "53": "CPU_A10", "54": "CPU_A11", "55": "CPU_A12",
            "56": "CPU_A13", "57": "CPU_A14", "58": "CPU_A15",
            "59": "+3V3", "60": "+3V3",
            "61": "VREG_AVDD", "62": "GND", "63": "VREG_LX", "64": "+3V3", "65": "+1V1",
            "66": "USB_DM", "67": "USB_DP", "68": "+3V3", "69": "+3V3",
            "70": "QSPI_SD3", "71": "QSPI_SCLK", "72": "QSPI_SD0", "73": "QSPI_SD2",
            "74": "QSPI_SD1", "75": "QSPI_SS_N", "76": "+3V3",
            "77": "CPU_D0", "78": "CPU_D1", "79": "CPU_D2", "80": "CPU_D3",
            "81": "GND",
        })

        # Regulator, supply-pin capacitors and crystal: shared layout in rp2350_core.py. Three capacitors on the
        # HDMI side sit away from the standard spot to stay clear of the HSTX pairs. The one for pin 15 stands in
        # the gap between the D1 and D0 pairs, turned 10 degrees to follow it.
        self.core = RP2350Core(self, "U2", {
            "L": "L1", "COUT": "C3", "CIN": "C4", "CFILT": "C27", "RFILT": "R64",
            "C5": "C5", "C10": "C6", "C15": "C29", "C24": "C30", "C29": "C31", "C32": "C32",
            "C41": "C7", "C50": "C33", "C51": "C34", "C60": "C35", "C69": "C36", "C76": "C37",
            "Y": "Y1", "RX": "R8", "CXI": "C8", "CXO": "C9",
        }, moves={
            "C5": (-6.75, -2.50, 180), "C10": (-6.75, -1.10, 180), "C15": (-10.50, 2.37, 190),
        }, drops={
            "C5": (-7.95, -2.50), "C10": (-7.95, -1.10), "C15": (-11.75, 2.63),
        }, copper=[
            ("C5", "+3V3", 0.20, [5, (-5.50, -2.20), (-5.80, -2.50), (-6.27, -2.50)]),
            ("C10", "+1V1", 0.20, [10, (-5.50, -0.20), (-6.27, -0.97), (-6.27, -1.10)]),
            ("C15", "+3V3", 0.20, [15, (-7.40, 1.80), (-10.027, 2.286)]),
        ])
        self.core.place(ref_text={"L": (3.0, -10.9), "Y": (1.7, 11.65)})
        # Debug port for the RP2350B: matches the 3-pin 0.1 inch cable of a Raspberry Pi Debug Probe (user-soldered, optional)
        self.place_fp(
            "J_SWD", "SWD_1x03", "Connector_PinHeader_2.54mm", "PinHeader_1x03_P2.54mm_Vertical",
            130.0, 82.96, 0.0, dnp=True,
            mfg="Harwin", mpn="M20-9990346",
            desc="Optional 1x3 2.54mm RP2350B SWD Debug Header (USER SOLDER / DNP)",
            ref_offset=(0.0, -2.5),
        )
        self.bind("J_SWD", {"1": "SWCLK", "2": "GND", "3": "SWDIO"})
        self.place_fp("R9", "1.8k", "Resistor_SMD", "R_0603_1608Metric", 107.2, 83.2, 0, mfg="Yageo", mpn="RC0603FR-071K8L", desc="RES 1.8K 1% 0603 (RP_RUN PU)", ref_offset=(0, 1.4))
        self.bind("R9", {"1": "RP_RUN", "2": "+3V3"})

        # 4. Pick-and-Placed QSPI Memory: U4 (16 MB Flash) & U5 (8 MB QSPI PSRAM)
        self.place_fp(
            "U4", "W25Q128JVSIQ", "Package_SO", "SOIC-8_5.3x5.3mm_P1.27mm",
            131.6, 69.5, 0.0,
            mfg="Winbond", mpn="W25Q128JVSIQ",
            desc="128Mbit (16MB) 3.3V Quad-SPI NOR Flash SOIC-8 208mil",
            ref_offset=(0.0, -3.7),
        )
        self.bind("U4", {
            "1": "QSPI_SS_N", "2": "QSPI_SD1", "3": "QSPI_SD2", "4": "GND",
            "5": "QSPI_SD0", "6": "QSPI_SCLK", "7": "QSPI_SD3", "8": "+3V3",
        })
        self.place_fp("C10", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 137.3, 68.3, 90, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(-0.1, -2.1))
        self.bind("C10", {"1": "GND", "2": "+3V3"})
        self.place_fp("R10", "10k", "Resistor_SMD", "R_0603_1608Metric", 125.0, 66.0, 180, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603", ref_offset=(0, -1.4))
        self.bind("R10", {"1": "QSPI_SS_N", "2": "+3V3"})

        self.place_fp(
            "U5", "APS6404L-3SQR-SN", "Package_SO", "SOIC-8_3.9x4.9mm_P1.27mm",
            131.2, 76.2, 0.0,
            mfg="AP Memory", mpn="APS6404L-3SQR-SN",
            desc="64Mbit (8MB) 3.3V Quad-SPI PSRAM 133MHz SOIC-8 150mil",
            ref_offset=(0.6, -3.25),
        )
        self.bind("U5", {
            "1": "PSRAM_CS_N", "2": "QSPI_SD1", "3": "QSPI_SD2", "4": "GND",
            "5": "QSPI_SD0", "6": "QSPI_SCLK", "7": "QSPI_SD3", "8": "+3V3",
        })
        self.place_fp("C11", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 136.2, 75.0, 90, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -2.1))
        self.bind("C11", {"1": "GND", "2": "+3V3"})
        self.place_fp("C47", "1uF", "Capacitor_SMD", "C_0603_1608Metric", 136.2, 78.4, 90, mfg="Samsung", mpn="CL10B105KO8NNNC", desc="CAP CER 1UF 16V X7R 0603 (PSRAM)", ref_offset=(0, 2.1))
        self.bind("C47", {"1": "GND", "2": "+3V3"})
        self.place_fp("R11", "1.8k", "Resistor_SMD", "R_0603_1608Metric", 121.4, 67.4, 0, mfg="Yageo", mpn="RC0603FR-071K8L", desc="RES 1.8K 1% 0603 (PSRAM_CS_N PU)", ref_offset=(0, -1.4))
        self.bind("R11", {"1": "PSRAM_CS_N", "2": "+3V3"})

        # 5. HDMI Type-A Output + 8x 270R HSTX + 2x TPD4E05U06DQAR Flow-Through ESD + AP2331SA-7 Reverse-Blocking Switch!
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

        # 2x TI TPD4E05U06DQAR Flow-Through Zero-Backfeed ESD Arrays (USON-10 2.5x1.0mm P0.5mm)
        self.place_fp(
            "U14", "TPD4E05U06DQAR", "Package_SON", "USON-10_2.5x1.0mm_P0.5mm",
            110.50, 57.80, 90.0,
            mfg="Texas Instruments", mpn="TPD4E05U06DQAR",
            desc="4-Ch Ultra-Low-Cap 0.5pF Flow-Through HDMI TMDS ESD Array USON-10 (D2/D1)",
            ref_offset=(-3.2, 0.0),
        )
        self.bind("U14", {
            "1": "HDMI_D2P", "2": "HDMI_D2N", "3": "GND", "4": "HDMI_D1P", "5": "HDMI_D1N",
            "10": "HDMI_D2P", "9": "HDMI_D2N", "8": "GND", "7": "HDMI_D1P", "6": "HDMI_D1N",
        })

        self.place_fp(
            "U15", "TPD4E05U06DQAR", "Package_SON", "USON-10_2.5x1.0mm_P0.5mm",
            114.00, 57.80, 90.0,
            mfg="Texas Instruments", mpn="TPD4E05U06DQAR",
            desc="4-Ch Ultra-Low-Cap 0.5pF Flow-Through HDMI TMDS ESD Array USON-10 (D0/CK)",
            ref_offset=(3.2, 0.0),
        )
        self.bind("U15", {
            "1": "HDMI_D0P", "2": "HDMI_D0N", "3": "GND", "4": "HDMI_CKP", "5": "HDMI_CKN",
            "10": "HDMI_D0P", "9": "HDMI_D0N", "8": "GND", "7": "HDMI_CKP", "6": "HDMI_CKN",
        })

        # Pair-grouped 8x 270R 0402 HSTX resistors (intra-pair 1.05mm, inter-pair 1.55mm -> inter-pair > intra-pair & 0 CrtYd overlap!)
        hstx_pairs = [
            ("R12", 108.425, "HSTX_D2P", "HDMI_D2P", (-1.85, 0.0)),
            ("R13", 109.475, "HSTX_D2N", "HDMI_D2N", (0.0, -1.45)),
            ("R14", 111.025, "HSTX_D1P", "HDMI_D1P", (0.0, 1.45)),
            ("R15", 112.075, "HSTX_D1N", "HDMI_D1N", (0.0, -1.45)),
            ("R16", 113.625, "HSTX_D0P", "HDMI_D0P", (0.0, -2.65)),
            ("R17", 114.675, "HSTX_D0N", "HDMI_D0N", (0.0, -1.45)),
            ("R18", 116.225, "HSTX_CKP", "HDMI_CKP", (0.0, 1.45)),
            ("R19", 117.275, "HSTX_CKN", "HDMI_CKN", (1.85, 0.0)),
        ]
        for r_ref, rx, src_net, dst_net, roff in hstx_pairs:
            fp = self.place_fp(
                r_ref, "270R", "Resistor_SMD", "R_0402_1005Metric",
                rx, 63.4, -90.0,
                mfg="Yageo", mpn="RC0402FR-07270RL",
                desc="RES 270R 1% 0402 HSTX TMDS",
                ref_offset=roff,
            )
            p1_y = to_mm(fp.FindPadByNumber("1").GetPosition().y)
            p2_y = to_mm(fp.FindPadByNumber("2").GetPosition().y)
            if p1_y < p2_y:
                self.bind(r_ref, {"1": dst_net, "2": src_net})
            else:
                self.bind(r_ref, {"1": src_net, "2": dst_net})

        # U13: Diodes Inc. AP2331SA-7 Reverse-Blocking Current-Limited Load Switch (SOT-23: 1=GND, 2=OUT, 3=IN) + C28 1uF (right side by J_HDMI.18!)
        self.place_fp("U13", "AP2331SA-7", "Package_TO_SOT_SMD", "SOT-23", 129.5, 58.6, 0, mfg="Diodes Incorporated", mpn="AP2331SA-7", desc="0.2A Current-Limited Reverse-Blocking HDMI 5V Switch SOT-23", ref_offset=(0.0, 2.2))
        self.bind("U13", {"1": "GND", "2": "+5V_HDMI", "3": "+5V_VBUS"})
        self.place_fp("C39", "100nF", "Capacitor_SMD", "C_0402_1005Metric", 132.4, 58.6, 0, mfg="Murata", mpn="GRM155R71E104KE14D", desc="CAP CER 100NF 25V X7R 0402", hide_ref=True)
        self.bind("C39", {"1": "+5V_VBUS", "2": "GND"})
        self.place_fp("C28", "1uF", "Capacitor_SMD", "C_0603_1608Metric", 129.5, 55.2, 0, mfg="Samsung", mpn="CL10B105KO8NNNC", desc="CAP CER 1UF 16V X7R 0603 +5V_HDMI OUT", ref_offset=(0, -1.4))
        self.bind("C28", {"1": "+5V_HDMI", "2": "GND"})

        self.place_fp("R21", "47k", "Resistor_SMD", "R_0603_1608Metric", 123.0, 55.6, 0, mfg="Yageo", mpn="RC0603FR-0747KL", desc="RES 47K 1% 0603 HDMI_HPD PD", ref_offset=(2.6, 0))
        self.bind("R21", {"1": "HDMI_HPD", "2": "GND"})
        self.place_fp("R22", "1.8k", "Resistor_SMD", "R_0603_1608Metric", 123.0, 58.6, 0, mfg="Yageo", mpn="RC0603FR-071K8L", desc="RES 1.8K 1% 0603 HDMI DDC SCL PU", ref_offset=(2.6, 0))
        self.bind("R22", {"1": "HDMI_SCL", "2": "+5V_HDMI"})
        self.place_fp("R23", "1.8k", "Resistor_SMD", "R_0603_1608Metric", 123.0, 61.6, 0, mfg="Yageo", mpn="RC0603FR-071K8L", desc="RES 1.8K 1% 0603 HDMI DDC SDA PU", ref_offset=(2.6, 0))
        self.bind("R23", {"1": "HDMI_SDA", "2": "+5V_HDMI"})

        # 6A. J_USB: Power & Flashing USB-C Receptacle (shifted +0.50mm rearward to 3.10mm PCB edge Y=47.1) + F1 2.5A PTC
        self.place_fp(
            "J_USB", "USB_C_PWR", "Connector_USB", "USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal",
            54.5, 47.1, 180.0,
            mfg="GCT", mpn="USB4105-GF-A",
            desc="USB Type-C 16-Pin USB 2.0 Top-Mount SMD Receptacle (Power & Flash)",
            ref_offset=(-8.2, 1.4),
        )
        self.bind("J_USB", {
            "A1": "GND", "B1": "GND", "A12": "GND", "B12": "GND", "SH": "GND",
            "A4": "VBUS_RAW", "B4": "VBUS_RAW", "A9": "VBUS_RAW", "B9": "VBUS_RAW",
            "A5": "USB_CC1", "B5": "USB_CC2",
            "A6": "USB_DP_CONN", "B6": "USB_DP_CONN",
            "A7": "USB_DM_CONN", "B7": "USB_DM_CONN",
            "A8": "NC", "B8": "NC",
        })
        f1_fp = self.place_fp(
            "F1", "2.5A PTC", "Fuse", "Fuse_1812_4532Metric",
            61.6, 56.2, 90.0,
            mfg="Bourns", mpn="MF-MSMF250/16X-2",
            desc="PTC Resettable Fuse 2.5A Hold / 5.0A Trip 16V 1812 VBUS Input",
            ref_offset=(0, -3.5),
        )
        f1_fp.Models().clear()
        f1_3d = pcbnew.FP_3DMODEL()
        f1_3d.m_Filename = "${KICAD10_3DMODEL_DIR}/Resistor_SMD.3dshapes/R_1812_4532Metric.step"
        f1_3d.m_Scale = pcbnew.VECTOR3D(1.0, 1.0, 1.0)
        f1_3d.m_Offset = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        f1_3d.m_Rotation = pcbnew.VECTOR3D(0.0, 0.0, 0.0)
        f1_3d.m_Show = True
        f1_fp.Models().push_back(f1_3d)
        self.bind("F1", {"1": "VBUS_RAW", "2": "+5V_VBUS"})

        self.place_fp("R24", "5.1k", "Resistor_SMD", "R_0603_1608Metric", 47.2, 51.6, 0, mfg="Yageo", mpn="RC0603FR-075K1L", desc="RES 5.1K 1% 0603 USB-C CC1", ref_offset=(0, 1.4))
        self.bind("R24", {"1": "GND", "2": "USB_CC1"})
        self.place_fp("R25", "5.1k", "Resistor_SMD", "R_0603_1608Metric", 61.6, 51.3, 0, mfg="Yageo", mpn="RC0603FR-075K1L", desc="RES 5.1K 1% 0603 USB-C CC2", ref_offset=(0, -1.4))
        self.bind("R25", {"1": "USB_CC2", "2": "GND"})

        # Plugging in a live USB cable makes 5 V ring towards 10 V: cable inductance against the small input capacitors. R75 and C41
        # soak that up, so U6 and U11 stay inside their limits. R75 must stay a 1206 metal strip: it takes up to 19 A for microseconds.
        self.place_fp("R75", "0.2R", "Resistor_SMD", "R_1206_3216Metric", 66.0, 49.6, 90, mfg="Vishay Dale", mpn="WSL1206R2000FEA", desc="RES 0.2R 1% 0.25W 1206 METAL STRIP, USB SURGE", ref_offset=(0.4, -2.9))
        self.bind("R75", {"1": "+5V_VBUS", "2": "VBUS_DAMP"})
        self.place_fp("C41", "47uF", "Capacitor_SMD", "C_1206_3216Metric", 62.4, 47.9, 180, mfg="Murata", mpn="GRM31CR61A476KE15L", desc="CAP CER 47UF 10V X5R 1206 USB SURGE", ref_offset=(1.45, -1.75))
        self.bind("C41", {"1": "VBUS_DAMP", "2": "GND"})

        self.place_fp("U7", "USBLC6-2SC6", "Package_TO_SOT_SMD", "SOT-23-6", 54.5, 56.2, 0, mfg="STMicroelectronics", mpn="USBLC6-2SC6", desc="USB 2.0 Low-Cap ESD Protection SOT-23-6", ref_offset=(-3.3, 0))
        self.bind("U7", {
            "1": "USB_DM_CONN", "2": "GND", "3": "USB_DP_CONN",
            "4": "USB_DP_CONN", "5": "VBUS_RAW", "6": "USB_DM_CONN",
        })
        self.place_fp("C48", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 58.1, 57.5, 270, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603 (USB ESD)", hide_ref=True)
        self.bind("C48", {"1": "VBUS_RAW", "2": "GND"})
        self.place_fp("R26", "27R", "Resistor_SMD", "R_0603_1608Metric", 52.5, 60.4, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB DM", ref_offset=(-2.2, 0))
        self.bind("R26", {"1": "USB_DM_CONN", "2": "USB_DM"})
        self.place_fp("R27", "27R", "Resistor_SMD", "R_0603_1608Metric", 56.5, 60.4, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB DP", ref_offset=(2.2, 0))
        self.bind("R27", {"1": "USB_DP_CONN", "2": "USB_DP"})

        # 6B. J_ACC: Dedicated USB-C 2.0 Host Port (shifted +0.50mm rearward to Y=47.1 + Cold-Socket 36k Rp to +3V3 & CC Sense!)
        self.place_fp(
            "J_ACC", "USB_C_HOST", "Connector_USB", "USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal",
            76.5, 47.1, 180.0,
            mfg="GCT", mpn="USB4105-GF-A",
            desc="USB Type-C 16-Pin USB 2.0 Host Accessories Receptacle (PIO-USB)",
            ref_offset=(-7.3, 0.8),
        )
        self.bind("J_ACC", {
            "A1": "GND", "B1": "GND", "A12": "GND", "B12": "GND", "SH": "GND",
            "A4": "+5V_ACC", "B4": "+5V_ACC", "A9": "+5V_ACC", "B9": "+5V_ACC",
            "A5": "ACC_CC1", "B5": "ACC_CC2",
            "A6": "ACC_DP_CONN", "B6": "ACC_DP_CONN",
            "A7": "ACC_DM_CONN", "B7": "ACC_DM_CONN",
            "A8": "NC", "B8": "NC",
        })
        # USB Type-C Table 4-25 Default USB Power Rp = 36k to +3V3 + 10k sense to U10 GPB4/5 for true cold-socket VBUS!
        self.place_fp("R52", "36k", "Resistor_SMD", "R_0603_1608Metric", 69.0, 50.8, 0, mfg="Yageo", mpn="RC0603FR-0736KL", desc="RES 36K 1% 0603 USB-C Host CC1 Rp (+3V3)", ref_offset=(0, -1.4))
        self.bind("R52", {"1": "+3V3", "2": "ACC_CC1"})
        self.place_fp("R58", "10k", "Resistor_SMD", "R_0603_1608Metric", 69.0, 53.6, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 ACC_CC1_SENSE", ref_offset=(-2.5, 0))
        self.bind("R58", {"1": "ACC_CC1", "2": "ACC_CC1_SENSE"})

        self.place_fp("R53", "36k", "Resistor_SMD", "R_0603_1608Metric", 83.4, 50.8, 0, mfg="Yageo", mpn="RC0603FR-0736KL", desc="RES 36K 1% 0603 USB-C Host CC2 Rp (+3V3)", ref_offset=(2.5, 0))
        self.bind("R53", {"1": "ACC_CC2", "2": "+3V3"})
        self.place_fp("R59", "10k", "Resistor_SMD", "R_0603_1608Metric", 83.4, 53.6, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 ACC_CC2_SENSE", ref_offset=(2.5, 0))
        self.bind("R59", {"1": "ACC_CC2", "2": "ACC_CC2_SENSE"})

        self.place_fp("U12", "USBLC6-2SC6", "Package_TO_SOT_SMD", "SOT-23-6", 76.5, 56.2, 0, mfg="STMicroelectronics", mpn="USBLC6-2SC6", desc="USB 2.0 Low-Cap ESD Protection SOT-23-6 (ACC Host)", ref_offset=(-3.3, 0))
        self.bind("U12", {
            "1": "ACC_DM_CONN", "2": "GND", "3": "ACC_DP_CONN",
            "4": "ACC_DP_CONN", "5": "+5V_ACC", "6": "ACC_DM_CONN",
        })
        self.place_fp("R54", "27R", "Resistor_SMD", "R_0603_1608Metric", 74.5, 60.4, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB Host DM", ref_offset=(-2.2, 0))
        self.bind("R54", {"1": "ACC_DM_CONN", "2": "USB_HOST_DM"})
        self.place_fp("R55", "27R", "Resistor_SMD", "R_0603_1608Metric", 78.5, 60.4, 90, mfg="Yageo", mpn="RC0603FR-0727RL", desc="RES 27R 1% 0603 USB Host DP", ref_offset=(-2.0, 0))
        self.bind("R55", {"1": "ACC_DP_CONN", "2": "USB_HOST_DP"})
        self.place_fp("R56", "15k", "Resistor_SMD", "R_0603_1608Metric", 71.2, 57.2, 90, mfg="Yageo", mpn="RC0603FR-0715KL", desc="RES 15K 1% 0603 USB Host DM PD", ref_offset=(-2.2, 0))
        self.bind("R56", {"1": "ACC_DM_CONN", "2": "GND"})
        self.place_fp("R57", "15k", "Resistor_SMD", "R_0603_1608Metric", 80.8, 57.2, 90, mfg="Yageo", mpn="RC0603FR-0715KL", desc="RES 15K 1% 0603 USB Host DP PD", ref_offset=(0, -2.0))
        self.bind("R57", {"1": "ACC_DP_CONN", "2": "GND"})

        # U11: AP2171WG-7 Current-Limited 5V 1A USB Host Power Switch + C24 150uF 10V Polymer Tantalum Bulk Cap!
        self.place_fp("U11", "AP2171WG-7", "Package_TO_SOT_SMD", "SOT-23-5", 89.2, 54.0, 0, mfg="Diodes Incorporated", mpn="AP2171WG-7", desc="5V 1A Current-Limited USB Host Power Switch SOT-23-5", ref_offset=(0, -2.3))
        self.bind("U11", {"1": "+5V_ACC", "2": "GND", "3": "ACC_FAULT_N", "4": "ACC_VBUS_EN", "5": "+5V_VBUS"})
        self.place_fp("C24", "150uF", "Capacitor_Tantalum_SMD", "CP_EIA-3528-21_Kemet-B", 89.4, 48.0, 0, mfg="KEMET", mpn="T520B157M006ATE035", desc="CAP TANT POLY 150UF 6.3V 35MOHM LOW-ESR 3528-21 USB Host Bulk", ref_offset=(0, -2.3))
        self.bind("C24", {"1": "+5V_ACC", "2": "GND"})
        self.place_fp("C25", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 85.0, 58.8, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603 +5V_ACC", ref_offset=(0, 1.45))
        self.bind("C25", {"1": "+5V_ACC", "2": "GND"})
        # U11 leaves its output floating when it is off. R76 empties C24, so the port is dead soon after ACC_VBUS_EN goes low.
        self.place_fp("R76", "1k", "Resistor_SMD", "R_0603_1608Metric", 82.0, 60.35, 90, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 +5V_ACC DISCHARGE", ref_offset=(-0.4, 2.1))
        self.bind("R76", {"1": "+5V_ACC", "2": "GND"})
        self.place_fp("C26", "4.7uF", "Capacitor_SMD", "C_0603_1608Metric", 89.8, 58.8, 0, mfg="Murata", mpn="GRM188R61C475KE11D", desc="CAP CER 4.7UF 16V X5R 0603 AP2171 IN", ref_offset=(0, -1.4))
        self.bind("C26", {"1": "+5V_VBUS", "2": "GND"})
        self.place_fp("R47", "10k", "Resistor_SMD", "R_0603_1608Metric", 84.5, 62.6, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 ACC_VBUS_EN PD", ref_offset=(0, 1.4))
        self.bind("R47", {"1": "ACC_VBUS_EN", "2": "GND"})
        self.place_fp("R51", "10k", "Resistor_SMD", "R_0603_1608Metric", 89.8, 62.6, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 ACC_FAULT_N PU", ref_offset=(0, 1.4))
        self.bind("R51", {"1": "ACC_FAULT_N", "2": "+3V3"})

        # Accessory Host VBUS Active LED (Green, unchanged enclosure position 65.6, 56.2)
        self.place_fp("D5", "ACC_GRN", "LED_SMD", "LED_0603_1608Metric", 65.6, 56.2, 0, mfg="Lite-On", mpn="LTST-C191KGKT", desc="LED GREEN 0603 USB HOST ACTIVE", ref_offset=(2.2, 0))
        self.bind("D5", {"1": "GND", "2": "LED_ACC_A"})
        self.place_fp("R50", "1k", "Resistor_SMD", "R_0603_1608Metric", 65.6, 60.0, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", ref_offset=(0, 1.4))
        self.bind("R50", {"1": "LED_ACC_A", "2": "LED_ACC_DRV"})

        # 3.3V Synchronous Buck Converter (U6: AP63200WU-7) + Upgraded L2 (Bourns SRN5040-4R7M 3.5A Isat!)
        self.place_fp("U6", "AP63200WU-7", "Package_TO_SOT_SMD", "TSOT-23-6", 97.6, 55.2, 0, mfg="Diodes Incorporated", mpn="AP63200WU-7", desc="2A Synchronous Buck Converter, output set by R73/R74, TSOT-23-6", ref_offset=(-1.2, 2.5))
        self.bind("U6", {
            "1": "BUCK_FB", "2": "+5V_VBUS", "3": "+5V_VBUS",
            "4": "GND", "5": "BUCK_SW", "6": "BUCK_BST",
        })
        # Output voltage 0.8 V * (1 + 196k / 62k) = 3.33 V, with the feed-forward capacitor of the data sheet's table 1.
        # The fixed 3.3 V AP63203WU-7 also works here, but only with R73 = 0 ohm and R74 and C40 left out.
        self.place_fp("R73", "196k", "Resistor_SMD", "R_0603_1608Metric", 96.45, 51.9, 90, mfg="Yageo", mpn="RC0603FR-07196KL", desc="RES 196K 1% 0603 BUCK FB TOP", ref_offset=(0, -2.85))
        self.bind("R73", {"1": "BUCK_FB", "2": "+3V3"})
        self.place_fp("R74", "62k", "Resistor_SMD", "R_0603_1608Metric", 98.05, 51.9, 90, mfg="Yageo", mpn="RC0603FR-0762KL", desc="RES 62K 1% 0603 BUCK FB BOTTOM", ref_offset=(1.1, -2.85))
        self.bind("R74", {"1": "BUCK_FB", "2": "GND"})
        self.place_fp("C40", "100pF", "Capacitor_SMD", "C_0603_1608Metric", 94.85, 51.9, 90, mfg="Samsung", mpn="CL10C101JB8NNNC", desc="CAP CER 100PF 50V C0G 0603 BUCK FB", ref_offset=(-1.1, -2.85))
        self.bind("C40", {"1": "BUCK_FB", "2": "+3V3"})
        self.place_fp("C12", "10uF", "Capacitor_SMD", "C_0603_1608Metric", 93.8, 55.2, 90, mfg="Murata", mpn="GRM188R61C106MA73D", desc="CAP CER 10UF 16V X5R 0603 BUCK VIN", ref_offset=(0, 2.5))
        self.bind("C12", {"1": "+5V_VBUS", "2": "GND"})
        self.place_fp("C13", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 101.4, 53.8, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603 BUCK BST", ref_offset=(0, -1.4))
        self.bind("C13", {"1": "BUCK_BST", "2": "BUCK_SW"})
        self.place_fp("L2", "4.7uH", "Inductor_SMD", "L_Chilisin_BWVS00505040", 97.0, 62.0, 0, mfg="Bourns", mpn="SRN5040-4R7M", desc="IND 4.7UH 3.3A ISAT SEMI-SHIELDED 5040", ref_offset=(-4.1, 0))
        self.bind("L2", {"1": "BUCK_SW", "2": "+3V3"})
        self.place_fp("C14", "22uF", "Capacitor_SMD", "C_0805_2012Metric", 103.0, 62.2, 90, mfg="Murata", mpn="GRM21BR61C226ME44L", desc="CAP CER 22UF 16V X5R 0805 BUCK VOUT", ref_offset=(2.4, 0))
        self.bind("C14", {"1": "+3V3", "2": "GND"})

        # Power Status LED (Green, unchanged enclosure position 42.5, 55.2)
        self.place_fp("D1", "PWR_GRN", "LED_SMD", "LED_0603_1608Metric", 42.5, 55.2, 0, mfg="Lite-On", mpn="LTST-C191KGKT", desc="LED GREEN 0603 POWER", ref_offset=(0, -1.4))
        self.bind("D1", {"1": "GND", "2": "PWR_LED_A"})
        self.place_fp("R28", "1k", "Resistor_SMD", "R_0603_1608Metric", 42.5, 58.6, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", ref_offset=(0, 1.4))
        self.bind("R28", {"1": "PWR_LED_A", "2": "+3V3"})

        # 6C. U10: MCP23S17-E/SS 16-Bit SPI I/O Control Expander — LOCKED REV 0.6 PIN CONTRACT!
        self.place_fp(
            "U10", "MCP23S17-E/SS", "Package_SO", "SSOP-28_5.3x10.2mm_P0.65mm",
            142.0, 88.5, 0.0,
            mfg="Microchip Technology", mpn="MCP23S17-E/SS",
            desc="16-Bit 10MHz SPI GPIO Expander SSOP-28 (Rev 0.9 Dual-CPU Arbitration & CC Sense)",
            ref_offset=(0.0, -6.5),
        )
        self.bind("U10", {
            "1": "Z80_RESB", "2": "Z80_BUSAK_N", "3": "Z80_M1_N", "4": "ESP_EN_DRV",
            "5": "ACC_CC1_SENSE", "6": "ACC_CC2_SENSE", "7": "Z80_NMI_N", "8": "NC",
            "9": "+3V3", "10": "GND",
            "11": "EXP_CS_N", "12": "IPC_SPI_SCK", "13": "IPC_SPI_MOSI", "14": "IPC_SPI_MISO",
            "15": "GND", "16": "GND", "17": "GND", "18": "RP_RUN",
            "19": "NC", "20": "NC",
            "21": "CPU_RESB", "22": "BE_6502", "23": "Z80_BUSRQ_N", "24": "ACC_VBUS_EN",
            "25": "LED_6502_DRV", "26": "LED_Z80_DRV", "27": "LED_ACC_DRV", "28": "ACC_FAULT_N",
        })
        self.place_fp("C23", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 142.0, 95.8, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603 MCP23S17", ref_offset=(0, 1.4))
        self.bind("C23", {"1": "+3V3", "2": "GND"})
        self.place_fp("R46", "3.3k", "Resistor_SMD", "R_0603_1608Metric", 135.2, 88.5, 90, mfg="Yageo", mpn="RC0603FR-073K3L", desc="RES 3.3K 1% 0603 (EXP_CS_N PU)", ref_offset=(0, -2.2))
        self.bind("R46", {"1": "EXP_CS_N", "2": "+3V3"})
        # The Z80 latches an NMI edge even while it is parked with its clock stopped. On a shared line it would catch every
        # NMI meant for the 65C02, so it has its own from U10 (GPB6). R72 keeps it high until the firmware drives it.
        self.place_fp("R72", "10k", "Resistor_SMD", "R_0603_1608Metric", 136.0, 96.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 Z80 NMI PU", ref_offset=(0, -1.35))
        self.bind("R72", {"1": "+3V3", "2": "Z80_NMI_N"})

        # Live Twin-CPU Activity LEDs (exact enclosure lightpipe coords: D3 @ 55.2, 126.8; D4 @ 81.8, 126.8 via Q2 BSS138!)
        self.place_fp("D3", "6502_AMB", "LED_SMD", "LED_0603_1608Metric", 55.2, 126.8, 0, mfg="Lite-On", mpn="LTST-C191KFKT", desc="LED ORANGE 0603 605NM W65C02S ACTIVE", ref_offset=(2.4, 0))
        self.bind("D3", {"1": "GND", "2": "LED_6502_A"})
        self.place_fp("R48", "1k", "Resistor_SMD", "R_0603_1608Metric", 49.4, 126.8, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603", ref_offset=(-2.55, 0))
        self.bind("R48", {"1": "LED_6502_A", "2": "LED_6502_DRV"})

        self.place_fp("D4", "Z80_BLUE", "LED_SMD", "LED_0603_1608Metric", 81.8, 126.8, 0, mfg="Lite-On", mpn="LTST-C191TBKT", desc="LED BLUE 0603 Z80 ACTIVE (5V MOSFET DRIVEN)", ref_offset=(2.4, 0))
        self.bind("D4", {"1": "LED_Z80_K", "2": "LED_Z80_A"})
        self.place_fp("R49", "1k", "Resistor_SMD", "R_0603_1608Metric", 76.0, 126.8, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 Z80 BLUE LED +5V", ref_offset=(-2.55, 0))
        self.bind("R49", {"1": "LED_Z80_A", "2": "+5V_VBUS"})
        self.place_fp("Q2", "BSS138", "Package_TO_SOT_SMD", "SOT-23", 65.2, 124.2, 0, mfg="onsemi", mpn="BSS138", desc="MOSFET N-CH 50V 220MA SOT-23 Z80 BLUE LED DRIVER", ref_offset=(0, 2.2))
        self.bind("Q2", {"1": "LED_Z80_DRV", "2": "GND", "3": "LED_Z80_K"})
        self.place_fp("R67", "100k", "Resistor_SMD", "R_0603_1608Metric", 65.2, 119.8, 0, mfg="Yageo", mpn="RC0603FR-07100KL", desc="RES 100K 1% 0603 Q2 GATE PD", ref_offset=(0, -1.4))
        self.bind("R67", {"1": "LED_Z80_DRV", "2": "GND"})

        # 7. U3: ESP32-WROOM-32E + J_ESP 1x4 UART Flash Header (DNP) with 470R series protection & U10 GPB3 100R warm reset!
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
            "27": "NC", "28": "NC", "29": "IPC_SPI_CSN", "30": "IPC_SPI_SCK", "31": "ESP_SPI_MISO",
            "33": "BT_PAIR_BTN_N", "34": "ESP_RXD0", "35": "ESP_TXD0",
            "36": "NC", "37": "IPC_SPI_MOSI", "38": "GND", "39": "GND",
        })

        self.place_fp(
            "J_ESP", "ESP_UART_1x04", "Connector_PinHeader_2.54mm", "PinHeader_1x04_P2.54mm_Vertical",
            163.4, 78.5, 0.0, dnp=True,
            mfg="Harwin", mpn="M20-9990446",
            desc="1x4 2.54mm ESP32 UART Flash Header (USER SOLDER / DNP, needed to program the ESP32)",
            ref_offset=(0.0, -2.8),
        )
        self.bind("J_ESP", {"1": "GND", "2": "ESP_IO0", "3": "J_ESP_RXD0", "4": "J_ESP_TXD0"})
        self.place_fp("R65", "470R", "Resistor_SMD", "R_0603_1608Metric", 157.8, 82.5, 0, mfg="Yageo", mpn="RC0603FR-07470RL", desc="RES 470R 1% 0603 J_ESP RXD0 PROTECT", ref_offset=(0, -1.4))
        self.bind("R65", {"1": "ESP_RXD0", "2": "J_ESP_RXD0"})
        self.place_fp("R66", "470R", "Resistor_SMD", "R_0603_1608Metric", 157.8, 86.0, 0, mfg="Yageo", mpn="RC0603FR-07470RL", desc="RES 470R 1% 0603 J_ESP TXD0 PROTECT", ref_offset=(0, 1.4))
        self.bind("R66", {"1": "ESP_TXD0", "2": "J_ESP_TXD0"})

        self.place_fp("C15", "22uF", "Capacitor_SMD", "C_0805_2012Metric", 136.8, 52.8, 0, mfg="Murata", mpn="GRM21BR61C226ME44L", desc="CAP CER 22UF 16V X5R 0805 ESP32 RF BULK", ref_offset=(-2.8, 0))
        self.bind("C15", {"1": "GND", "2": "+3V3"})
        self.place_fp("C16", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 136.8, 55.8, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603 ESP32 RF HF", ref_offset=(-2.6, 0))
        self.bind("C16", {"1": "GND", "2": "+3V3"})
        self.place_fp("R29", "10k", "Resistor_SMD", "R_0603_1608Metric", 136.8, 58.6, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 ESP EN PU", ref_offset=(0, -1.4))
        self.bind("R29", {"1": "+3V3", "2": "ESP_EN"})
        self.place_fp("C17", "1uF", "Capacitor_SMD", "C_0603_1608Metric", 136.8, 61.4, 0, mfg="Samsung", mpn="CL10B105KO8NNNC", desc="CAP CER 1UF 16V X7R 0603 ESP EN RC", ref_offset=(-2.6, 0))
        self.bind("C17", {"1": "GND", "2": "ESP_EN"})
        self.place_fp("R63", "470R", "Resistor_SMD", "R_0603_1608Metric", 136.8, 64.2, 0, mfg="Yageo", mpn="RC0603FR-07470RL", desc="RES 470R 1% 0603 ESP_EN WARM RESET", ref_offset=(-2.6, 0))
        self.bind("R63", {"1": "ESP_EN_DRV", "2": "ESP_EN"})
        self.place_fp("R30", "10k", "Resistor_SMD", "R_0603_1608Metric", 145.0, 74.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 ESP IO0", ref_offset=(0, -1.4))
        self.bind("R30", {"1": "ESP_IO0", "2": "+3V3"})
        self.place_fp("R31", "10k", "Resistor_SMD", "R_0603_1608Metric", 155.0, 74.5, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 IPC CS", ref_offset=(0, 1.4))
        self.bind("R31", {"1": "IPC_SPI_CSN", "2": "+3V3"})

        # The ESP32 keeps driving its SPI output when it is not selected, and U10 shares that line (Espressif, SPI slave
        # driver: "Restrictions and Known Issues"). U16 passes it on only while IPC_SPI_CSN is low. R71 holds U16's input
        # when the ESP32 is in reset or not programmed yet.
        self.place_fp("U16", "SN74LVC1G125DBV", "Package_TO_SOT_SMD", "SOT-23-5", 143.8, 77.55, 180, mfg="Texas Instruments", mpn="SN74LVC1G125DBVR", desc="Single 3-State Buffer SOT-23-5 (ESP32 SPI MISO)", ref_offset=(-3.4, 1.2))
        self.bind("U16", {"1": "IPC_SPI_CSN", "2": "ESP_SPI_MISO", "3": "GND", "4": "IPC_SPI_MISO", "5": "+3V3"})
        self.place_fp("C38", "100nF", "Capacitor_SMD", "C_0402_1005Metric", 143.8, 79.75, 0, mfg="Murata", mpn="GRM155R71E104KE14D", desc="CAP CER 100NF 25V X7R 0402", hide_ref=True)
        self.bind("C38", {"1": "+3V3", "2": "GND"})
        self.place_fp("R71", "10k", "Resistor_SMD", "R_0603_1608Metric", 147.9, 76.425, 90, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 ESP SPI MISO PU", ref_offset=(1.9, 0))
        self.bind("R71", {"1": "+3V3", "2": "ESP_SPI_MISO"})

        # 8. Front-Right Push-Push microSD Card Slot (J_SD, unchanged enclosure position 150.0, 121.15)
        self.place_fp(
            "J_SD", "microSD_PushPush", "Connector_Card", "microSD_HC_Hirose_DM3AT-SF-PEJM5",
            150.0, 121.15, 0.0,
            mfg="Hirose", mpn="DM3AT-SF-PEJM5",
            desc="microSD Push-Push SMD Card Connector",
            ref_offset=(-9.8, -1.5),
        )
        self.bind("J_SD", {
            "1": "SD_DAT2", "2": "SD_CSN", "3": "SD_MOSI", "4": "+3V3",
            "5": "SD_SCK", "6": "GND", "7": "SD_MISO", "8": "SD_DAT1",
            "9": "SD_CDN", "10": "GND", "SH": "GND",
        })
        self.place_fp("C18", "100nF", "Capacitor_SMD", "C_0603_1608Metric", 149.0, 109.2, 0, mfg="Samsung", mpn="CL10B104KB8NNNC", desc="CAP CER 100NF 50V X7R 0603", ref_offset=(0, -1.4))
        self.bind("C18", {"1": "+3V3", "2": "GND"})
        self.place_fp("R32", "10k", "Resistor_SMD", "R_0603_1608Metric", 154.0, 109.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 SD CS", ref_offset=(0, -1.4))
        self.bind("R32", {"1": "SD_CSN", "2": "+3V3"})
        self.place_fp("R33", "10k", "Resistor_SMD", "R_0603_1608Metric", 158.8, 109.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 SD MOSI", ref_offset=(0, -1.4))
        self.bind("R33", {"1": "SD_MOSI", "2": "+3V3"})
        self.place_fp("R34", "10k", "Resistor_SMD", "R_0603_1608Metric", 144.0, 109.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 SD MISO", ref_offset=(0, -1.4))
        self.bind("R34", {"1": "SD_MISO", "2": "+3V3"})
        self.place_fp("R35", "10k", "Resistor_SMD", "R_0603_1608Metric", 139.2, 109.2, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 SD CD", ref_offset=(0, -1.4))
        self.bind("R35", {"1": "SD_CDN", "2": "+3V3"})
        self.place_fp("R69", "10k", "Resistor_SMD", "R_0603_1608Metric", 141.7, 107.9, 90, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 SD DAT1", ref_offset=(0, -2.2))
        self.bind("R69", {"1": "SD_DAT1", "2": "+3V3"})
        self.place_fp("R70", "10k", "Resistor_SMD", "R_0603_1608Metric", 154.3, 111.25, 0, mfg="Yageo", mpn="RC0603FR-0710KL", desc="RES 10K 1% 0603 SD DAT2", ref_offset=(2.9, 0))
        self.bind("R70", {"1": "SD_DAT2", "2": "+3V3"})

        # 9. Front-Edge Tactile Buttons (RESET, BT PAIR, BOOTSEL — unchanged coords!) + Bluetooth Blue LED via Q1 BSS138!
        self.place_fp("SW1", "RESET", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 103.0, 123.8, 0, mfg="C&K", mpn="KSC621J LFS", desc="Tactile Switch SPST-NO SMD 6.2x6.2mm RESET", ref_offset=(0, -4.6))
        self.bind("SW1", {"1": "RP_RUN", "2": "GND"})

        self.place_fp("SW2", "BT_PAIR", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 114.0, 123.8, 0, mfg="C&K", mpn="KSC621J LFS", desc="Tactile Switch SPST-NO SMD 6.2x6.2mm BT PAIR", ref_offset=(0, -4.6))
        self.bind("SW2", {"1": "BT_PAIR_BTN_N", "2": "GND"})
        self.place_fp("R36", "1.8k", "Resistor_SMD", "R_0603_1608Metric", 114.0, 116.5, 0, mfg="Yageo", mpn="RC0603FR-071K8L", desc="RES 1.8K 1% 0603 (BT PAIR PU)", ref_offset=(0, -1.4))
        self.bind("R36", {"1": "BT_PAIR_BTN_N", "2": "+3V3"})

        self.place_fp("D2", "BT_BLUE", "LED_SMD", "LED_0603_1608Metric", 121.0, 124.2, -90, mfg="Lite-On", mpn="LTST-C191TBKT", desc="LED BLUE 0603 BT STATUS (5V MOSFET DRIVEN)", ref_offset=(0, 2.2))
        self.bind("D2", {"1": "BT_LED_K", "2": "BT_LED_A"})
        self.place_fp("R37", "1k", "Resistor_SMD", "R_0603_1608Metric", 121.0, 118.8, 90, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 BT BLUE LED +5V", ref_offset=(-1.8, 0))
        self.bind("R37", {"1": "BT_LED_A", "2": "+5V_VBUS"})
        self.place_fp("Q1", "BSS138", "Package_TO_SOT_SMD", "SOT-23", 121.2, 113.2, 0, mfg="onsemi", mpn="BSS138", desc="MOSFET N-CH 50V 220MA SOT-23 BT BLUE LED DRIVER", ref_offset=(0, -2.2))
        self.bind("Q1", {"1": "BT_LED_DRV", "2": "GND", "3": "BT_LED_K"})
        self.place_fp("R68", "100k", "Resistor_SMD", "R_0603_1608Metric", 114.0, 112.5, 0, mfg="Yageo", mpn="RC0603FR-07100KL", desc="RES 100K 1% 0603 Q1 GATE PD", ref_offset=(0, -1.4))
        self.bind("R68", {"1": "BT_LED_DRV", "2": "GND"})

        self.place_fp("SW3", "BOOTSEL", "Button_Switch_SMD", "SW_Push_1P1T_NO_CK_KSC6xxJ", 128.5, 123.8, 0, mfg="C&K", mpn="KSC621J LFS", desc="Tactile Switch SPST-NO SMD 6.2x6.2mm BOOTSEL", ref_offset=(0, -4.6))
        self.bind("SW3", {"1": "BOOTSEL_BTN_N", "2": "GND"})
        self.place_fp("R38", "1k", "Resistor_SMD", "R_0603_1608Metric", 128.5, 116.5, 0, mfg="Yageo", mpn="RC0603FR-071KL", desc="RES 1K 1% 0603 BOOTSEL", ref_offset=(0, -1.4))
        self.bind("R38", {"1": "QSPI_SS_N", "2": "BOOTSEL_BTN_N"})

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

        def add_text(txt, x, y, size=1.2, thick=0.18, bold=False, layer=pcbnew.F_SilkS):
            t = pcbnew.PCB_TEXT(b)
            t.SetLayer(layer)
            t.SetText(txt)
            t.SetPosition(pt(x, y))
            t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
            t.SetTextThickness(mm(thick))
            if bold:
                t.SetBold(True)
            t.SetHorizJustify(pcbnew.GR_TEXT_H_ALIGN_CENTER)
            b.Add(t)

        add_text("JOKI ENTERTAINMENT SYSTEM", 121.0, 100.8, size=1.45, thick=0.23, bold=True)
        add_text("65C02 + Z80 + RP2350B + USB-C HOST", 121.0, 103.6, size=0.90, thick=0.15)
        add_text("https://tinycomputers.io/  ·  REV 0.9", 121.0, 106.0, size=0.85, thick=0.15)

        # Stackup note on the F.Fab drawing
        add_text(
            "FAB NOTE: 4 layers, one 2116 prepreg (0.11 mm) L1-L2 and L3-L4, 1.6 mm total. No impedance test needed.",
            92.0, 134.5, size=1.05, thick=0.15, layer=pcbnew.F_Fab,
        )

        # Twin Framed CPU Bays
        for x0, x1, label in [
            (42.1, 61.45, "W65C02S CPU"),
            (69.28, 88.8, "Z84C00 Z80 CPU (5V)"),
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
            add_text(label, 0.5 * (x0 + x1), 124.0, size=0.85, thick=0.15, bold=True)

        add_text("USB-C PWR/DBG", 54.5, 64.2, size=0.80, thick=0.15)
        add_text("USB-C ACC HOST", 76.5, 64.2, size=0.80, thick=0.15, bold=True)
        add_text("HDMI A/V", 100.2, 46.8, size=0.85, thick=0.15, bold=True)
        add_text("BT / WI-FI", 135.5, 48.2, size=0.80, thick=0.15)
        add_text("CLK", 132.60, 82.96, size=0.80, thick=0.15)
        add_text("GND", 132.60, 85.50, size=0.80, thick=0.15)
        add_text("DIO", 132.60, 88.04, size=0.80, thick=0.15)
        add_text("RESET", 103.0, 128.4, size=0.80, thick=0.15, bold=True)
        add_text("PAIR", 114.0, 128.4, size=0.80, thick=0.15, bold=True)
        add_text("BOOT", 128.5, 128.4, size=0.80, thick=0.15, bold=True)
        add_text("microSD", 138.2, 125.0, size=0.85, thick=0.15, bold=True)

    def preroute_critical_nets(self):
        """
        Lock zero-via F.Cu HSTX->270R->TPD4E05U06DQAR->J_HDMI differential pairs (keeping inter-pair > intra-pair!),
        the RP2350B regulator, supply-pin and crystal copper from rp2350_core.py,
        U6 (AP63200) + L2 (SRN5040) wide BUCK_SW/+3V3/GND loops, and U3 (ESP32) RF +3V3/GND multi-via stitching!
        """
        # 1. Coupled Zero-Via F.Cu HSTX -> R12..R19 -> U14/U15 (TPD4E05U06DQAR Flow-Through ESD) -> J_HDMI!
        hstx_spec = [
            ("U2", "19", "R12", "U14", "1", "10", "J_HDMI", "1",  "HSTX_D2P", "HDMI_D2P"),
            ("U2", "18", "R13", "U14", "2", "9",  "J_HDMI", "3",  "HSTX_D2N", "HDMI_D2N"),
            ("U2", "17", "R14", "U14", "4", "7",  "J_HDMI", "4",  "HSTX_D1P", "HDMI_D1P"),
            ("U2", "16", "R15", "U14", "5", "6",  "J_HDMI", "6",  "HSTX_D1N", "HDMI_D1N"),
            ("U2", "14", "R16", "U15", "1", "10", "J_HDMI", "7",  "HSTX_D0P", "HDMI_D0P"),
            ("U2", "13", "R17", "U15", "2", "9",  "J_HDMI", "9",  "HSTX_D0N", "HDMI_D0N"),
            ("U2", "12", "R18", "U15", "4", "7",  "J_HDMI", "10", "HSTX_CKP", "HDMI_CKP"),
            ("U2", "11", "R19", "U15", "5", "6",  "J_HDMI", "12", "HSTX_CKN", "HDMI_CKN"),
        ]
        fan_steps = [0, 1, 2, 3, 4, 2, 1, 0]
        for idx, (u2_ref, u2_pin, r_ref, esd_ref, ep_in, ep_out, h_ref, h_pin, s_net, d_net) in enumerate(hstx_spec):
            sx, sy = self.pad_xy(u2_ref, u2_pin)
            fp_r = self.footprints[r_ref]
            rp1, rp2 = fp_r.FindPadByNumber("1"), fp_r.FindPadByNumber("2")
            p_r_src = rp1.GetPosition() if rp1.GetNetname() == s_net else rp2.GetPosition()
            p_r_dst = rp1.GetPosition() if rp1.GetNetname() == d_net else rp2.GetPosition()
            rsx, rsy = to_mm(p_r_src.x), to_mm(p_r_src.y)
            rdx, rdy = to_mm(p_r_dst.x), to_mm(p_r_dst.y)
            eix, eiy = self.pad_xy(esd_ref, ep_in)
            eox, eoy = self.pad_xy(esd_ref, ep_out)
            dx, dy = self.pad_xy(h_ref, h_pin)

            # U2 -> 270R series resistor (tightly coupled pair routing with perpendicular entry)
            ymid1 = sy - 0.90 - fan_steps[idx] * 0.44
            self.add_chain([(sx, sy), (sx, ymid1), (rsx, rsy + 0.55), (rsx, rsy)], pcbnew.F_Cu, s_net, width=0.16, locked=True)

            # 270R -> TPD4E05U06DQAR flow-through input -> straight through NC pad -> J_HDMI!
            # Keep 0.50mm intra-pair pitch & >=1.00-1.50mm inter-pair pitch, jogging below J_HDMI pads at y=55.6->55.0!
            self.add_chain(
                [(rdx, rdy), (rdx, 62.0), (eix, 59.1), (eix, eiy), (eox, eoy), (eox, 55.6), (dx, 55.0), (dx, dy)],
                pcbnew.F_Cu, d_net, width=0.16, locked=True,
            )

        # Flow-through GND pins (3 & 8) on U14 and U15 -> immediate local GND vias!
        for eref in ("U14", "U15"):
            g3x, g3y = self.pad_xy(eref, "3")
            g8x, g8y = self.pad_xy(eref, "8")
            self.add_chain([(g3x, g3y), (g8x, g8y), (g8x, g8y - 0.965)], pcbnew.F_Cu, "GND", width=0.22, locked=True)
            self.add_via(g8x, g8y - 0.965, "GND", size=0.45, drill=0.20, locked=True)

        # 2. RP2350B (U2) regulator, supply pins and crystal
        self.core.route()

        # 3. Buck Converter U6 (AP63200) + L2 (SRN5040) Wide Hot-Loop Straps & Multi-Via GND/+3V3 Arrays!
        u6_4x, u6_4y = self.pad_xy("U6", "4")
        u6_5x, u6_5y = self.pad_xy("U6", "5")
        c12_2x, c12_2y = self.pad_xy("C12", "2")
        l2_1x, l2_1y = self.pad_xy("L2", "1")
        l2_2x, l2_2y = self.pad_xy("L2", "2")
        c14_1x, c14_1y = self.pad_xy("C14", "1")
        c14_2x, c14_2y = self.pad_xy("C14", "2")

        # Feedback node of U6: short, and on the side away from BUCK_SW and BUCK_BST
        u6_1x, u6_1y = self.pad_xy("U6", "1")
        self.add_track(94.85, 52.70, 98.05, 52.70, pcbnew.F_Cu, "BUCK_FB", width=0.25, locked=True)
        self.add_track(u6_1x, 52.70, u6_1x, u6_1y, pcbnew.F_Cu, "BUCK_FB", width=0.25, locked=True)
        for ref, net in (("C40", "+3V3"), ("R73", "+3V3"), ("R74", "GND")):
            x, y = self.pad_xy(ref, "2")
            self.add_track(x, y, x, 50.10, pcbnew.F_Cu, net, width=0.40, locked=True)
            self.add_via(x, 50.10, net, size=0.50, drill=0.25, locked=True)
        # Wide 0.80mm F.Cu BUCK_SW strap (0 vias! Steps right clear of U6.4 GND pins/vias, then down to L2.1)
        self.add_chain([(u6_5x, u6_5y), (100.35, u6_5y), (100.35, 58.65), (l2_1x, 58.65), (l2_1x, l2_1y)], pcbnew.F_Cu, "BUCK_SW", width=0.80, locked=True)
        # Wide 0.90mm F.Cu +3V3 output strap + 4-via array into solid In2.Cu (+3V3) plane!
        self.add_chain([(l2_2x, l2_2y), (c14_1x, c14_1y)], pcbnew.F_Cu, "+3V3", width=0.90, locked=True)
        for vx, vy in [(l2_2x + 1.8, l2_2y + 1.3), (l2_2x + 1.8, l2_2y + 2.2), (c14_1x, c14_1y + 1.25), (c14_1x + 0.85, c14_1y + 1.25)]:
            self.add_track(c14_1x, c14_1y, vx, vy, pcbnew.F_Cu, "+3V3", width=0.70, locked=True)
            self.add_via(vx, vy, "+3V3", size=0.60, drill=0.30, locked=True)
        # Local multi-via GND stitching right next to U6.4 (bottom-right pin -> downward!), C12.2, and C14.2!
        self.add_track(u6_4x, u6_4y, u6_4x, u6_4y + 1.15, pcbnew.F_Cu, "GND", width=0.55, locked=True)
        self.add_via(u6_4x - 0.35, u6_4y + 1.15, "GND", size=0.50, drill=0.25, locked=True)
        self.add_via(u6_4x + 0.35, u6_4y + 1.15, "GND", size=0.50, drill=0.25, locked=True)
        self.add_track(c12_2x, c12_2y, c12_2x, c12_2y - 1.05, pcbnew.F_Cu, "GND", width=0.60, locked=True)
        self.add_via(c12_2x, c12_2y - 1.05, "GND", size=0.50, drill=0.25, locked=True)
        self.add_track(c14_2x, c14_2y, c14_2x, c14_2y - 1.15, pcbnew.F_Cu, "GND", width=0.70, locked=True)
        self.add_via(c14_2x - 0.35, c14_2y - 1.15, "GND", size=0.50, drill=0.25, locked=True)
        self.add_via(c14_2x + 0.35, c14_2y - 1.15, "GND", size=0.50, drill=0.25, locked=True)

        # 3A. +3V3 side of the Z80's data pull-ups, and the USB protection chip's capacitor
        for net, layer, width, pts in Z80_DATA_COPPER:
            self.add_chain(pts, layer, net, width=width, locked=True)
        for net, x, y in Z80_DATA_VIAS:
            self.add_via(x, y, net, locked=True)
        x, y = self.pad_xy("C48", "1")
        self.add_track(x, y, x, 56.35, pcbnew.F_Cu, "VBUS_RAW", width=0.50, locked=True)
        x, y = self.pad_xy("C48", "2")
        self.add_track(x, y, x, y + 1.05, pcbnew.F_Cu, "GND", width=0.50, locked=True)
        self.add_via(x, y + 1.05, "GND", size=0.60, drill=0.30, locked=True)

        # 3B. USB 5 V: fuse F1 -> surge filter R75/C41, and on the bottom layer to U11, C12 and U6
        fx, fy = self.pad_xy("F1", "2")
        rx, ry = self.pad_xy("R75", "1")
        self.add_chain([(fx, fy), (rx, fy), (rx, ry)], pcbnew.F_Cu, "+5V_VBUS", width=1.50, locked=True)
        for vx in (64.2, 65.4):
            for vy in (fy - 0.40, fy + 0.40):
                self.add_via(vx, vy, "+5V_VBUS", size=0.60, drill=0.30, locked=True)
        self.add_chain([(64.2, fy), (86.5, fy), (89.3, 56.90), (92.2, 56.90)], pcbnew.B_Cu, "+5V_VBUS", width=1.50, locked=True)
        for vx in (90.2, 91.2, 92.2):
            self.add_via(vx, 56.90, "+5V_VBUS", size=0.60, drill=0.30, locked=True)
        cx, cy = self.pad_xy("C12", "1")
        self.add_chain([(89.2, 56.90), (cx, 56.90), (cx, cy)], pcbnew.F_Cu, "+5V_VBUS", width=1.20, locked=True)
        x, y = self.pad_xy("C26", "1")
        self.add_track(x, y, x, 56.90, pcbnew.F_Cu, "+5V_VBUS", width=0.90, locked=True)
        x, y = self.pad_xy("U11", "5")
        self.add_chain([(x, y), (92.1, y), (92.1, 56.90)], pcbnew.F_Cu, "+5V_VBUS", width=0.60, locked=True)
        x, y = self.pad_xy("U6", "3")
        self.add_track(cx, cy, x, y, pcbnew.F_Cu, "+5V_VBUS", width=0.60, locked=True)
        (x1, y1), (x2, y2) = self.pad_xy("R75", "2"), self.pad_xy("C41", "1")
        self.add_chain([(x1, y1), (x1, y2), (x2, y2)], pcbnew.F_Cu, "VBUS_DAMP", width=1.10, locked=True)
        x, y = self.pad_xy("C41", "2")
        for dx in (-0.75, 0.0, 0.75):
            self.add_chain([(x + dx * 0.6, y), (x + dx, y - 1.75)], pcbnew.F_Cu, "GND", width=0.60, locked=True)
            self.add_via(x + dx, y - 1.75, "GND", size=0.60, drill=0.30, locked=True)


        # 5 V to the Z80 and its clock driver, HDMI and the two blue LEDs
        for layer, width, pts in [
            (pcbnew.B_Cu, 0.6, [(65.4, 54.46), (65.4, 81.65), (65.72, 81.97), (67.61, 83.86), (67.61, 91.63), (67.66, 91.68)]),
            (pcbnew.F_Cu, 0.6, [(65.72, 81.97), (65.0375, 82.65)]),
            (pcbnew.F_Cu, 0.6, [(66.925, 81.95), (65.74, 81.95), (65.72, 81.97)]),
            (pcbnew.F_Cu, 0.6, [(67.66, 91.68), (68.275, 92.3)]),
            (pcbnew.F_Cu, 0.5, [(68.275, 92.3), (69.0, 92.3), (70.29, 93.59), (71.5, 93.59), (73.3, 95.39), (73.3, 96.6), (72.5, 97.4), (71.0, 97.4)]),
            (pcbnew.B_Cu, 0.6, [(92.2, 56.9), (94.04, 58.74), (128.66, 58.74), (128.8, 58.6)]),
            (pcbnew.F_Cu, 0.6, [(128.8, 58.6), (130.4375, 58.6), (131.925, 58.6)]),
            (pcbnew.F_Cu, 0.5, [(76.825, 126.8), (78.34, 125.28), (97.87, 125.28), (99.85, 123.31), (117.83, 123.31), (119.14, 122.0), (119.14, 120.05), (120.61, 118.58), (121.0, 117.975)]),
            (pcbnew.B_Cu, 0.5, [(67.63, 102.0), (67.63, 119.6), (75.61, 127.58), (76.7, 127.58)]),
            (pcbnew.F_Cu, 0.5, [(67.63, 102.0), (68.275, 102.6)]),
            (pcbnew.F_Cu, 0.5, [(76.7, 127.58), (76.825, 126.8)]),
        ]:
            self.add_chain(pts, layer, "+5V_VBUS", width=width, locked=True)
        for x, y in [(65.72, 81.97), (67.66, 91.68), (128.8, 58.6), (67.63, 102.0), (76.7, 127.58)]:
            self.add_via(x, y, "+5V_VBUS", size=0.60, drill=0.30, locked=True)

        # 4. ESP32-WROOM-32E (U3) RF Peak TX Current Feed (0.90mm F.Cu + 3x +3V3 vias) & Local C15/C16/C17 GND Vias!
        u3_1x, u3_1y = self.pad_xy("U3", "1")
        u3_2x, u3_2y = self.pad_xy("U3", "2")
        c15_1x, c15_1y = self.pad_xy("C15", "1")
        c15_2x, c15_2y = self.pad_xy("C15", "2")
        c16_1x, c16_1y = self.pad_xy("C16", "1")
        c16_2x, c16_2y = self.pad_xy("C16", "2")
        c17_1x, c17_1y = self.pad_xy("C17", "1")

        self.add_chain([(c15_2x, c15_2y), (c16_2x, c16_2y), (139.2, u3_2y), (u3_2x, u3_2y)], pcbnew.F_Cu, "+3V3", width=0.85, locked=True)
        for vy in (52.5, 53.6, 54.7):
            self.add_track(c15_2x, c15_2y, 139.2, vy, pcbnew.F_Cu, "+3V3", width=0.70, locked=True)
            self.add_via(139.2, vy, "+3V3", size=0.60, drill=0.30, locked=True)
        for gx, gy in [(c15_1x, c15_1y), (c16_1x, c16_1y), (c17_1x, c17_1y)]:
            self.add_track(gx, gy, gx - 1.05, gy, pcbnew.F_Cu, "GND", width=0.60, locked=True)
            self.add_via(gx - 1.05, gy, "GND", size=0.50, drill=0.25, locked=True)
        self.add_track(u3_1x, u3_1y, u3_1x - 1.40, u3_1y, pcbnew.F_Cu, "GND", width=0.75, locked=True)
        self.add_via(u3_1x - 1.40, u3_1y, "GND", size=0.50, drill=0.25, locked=True)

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
        with open(os.path.join(OUT_DIR, "fp-lib-table"), "w") as f:
            f.write(
                "(fp_lib_table\n"
                "  (version 7)\n"
                '  (lib (name "JES_Custom")(type "KiCad")(uri "${KIPRJMOD}/JES_Custom.pretty")(options "")(descr "JES custom footprints"))\n'
                ")\n"
            )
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

        bom_csv = os.path.join(FAB_DIR, "jes_phase0_pcbway_bom.csv")
        with open(bom_csv, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow([
                "Item #", "Designator", "Quantity", "Manufacturer",
                "Mfg Part #", "Description / Value", "Package/Footprint",
                "Your Instructions / Notes",
            ])
            for idx, (dnp, refs, mfg, mpn, desc, fp_str) in enumerate(rows, 1):
                note = "DNP - DO NOT POPULATE (User Hand-Solder Through-Hole)" if dnp else "Populate SMT (Top Side)" + CONSOLE_NOTES.get(mpn, alternates(mpn))
                if "L1" in refs:
                    note += L1_NOTE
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


# Pull-ups on the Z80's data lines: part, socket pin, position. D0 to D7, inside the open window of the socket
Z80_DATA_PULLUPS = [
    ("R77", "14", 75.39, 102.35), ("R78", "15", 75.39, 106.955), ("R79", "12", 75.39, 99.39), ("R80", "8", 75.39, 96.06),
    ("R81", "7", 75.39, 94.58), ("R82", "9", 75.39, 93.10), ("R83", "10", 75.39, 97.54), ("R84", "13", 75.39, 100.87),
]
# Their tracks. Pins 7, 8 and 10 are fenced in by other tracks and get there by way of the bottom layer
Z80_DATA_COPPER = [
    ("Z5_D5", pcbnew.F_Cu, 0.16, [(71.0, 92.32), (71.32, 92.64), (74.105, 92.64), (74.565, 93.10)]),
    ("Z5_D4", pcbnew.B_Cu, 0.16, [(71.0, 87.24), (72.92, 89.16), (72.92, 93.15)]),
    ("Z5_D4", pcbnew.F_Cu, 0.16, [(72.92, 93.15), (74.35, 94.58), (74.565, 94.58)]),
    ("Z5_D3", pcbnew.F_Cu, 0.16, [(72.07, 93.15), (73.86, 94.94), (73.86, 95.755), (74.165, 96.06), (74.565, 96.06)]),
    ("Z5_D6", pcbnew.F_Cu, 0.16, [(71.0, 94.86), (72.14, 96.0), (72.55, 96.0)]),
    ("Z5_D6", pcbnew.B_Cu, 0.16, [(72.55, 96.0), (72.55, 96.49), (73.60, 97.54)]),
    ("Z5_D6", pcbnew.F_Cu, 0.16, [(73.60, 97.54), (74.565, 97.54)]),
    ("Z5_D2", pcbnew.F_Cu, 0.16, [(71.0, 99.94), (71.55, 99.39), (74.565, 99.39)]),
    ("Z5_D7", pcbnew.F_Cu, 0.16, [(71.0, 102.48), (72.20, 102.48), (73.81, 100.87), (74.565, 100.87)]),
    ("Z5_D0", pcbnew.F_Cu, 0.16, [(71.0, 105.02), (71.895, 105.02), (74.565, 102.35)]),
    ("Z5_D1", pcbnew.F_Cu, 0.16, [(71.0, 107.56), (71.605, 106.955), (74.565, 106.955)]),
    ("+3V3", pcbnew.F_Cu, 0.40, [(76.215, 93.10), (76.215, 97.54)]),
    ("+3V3", pcbnew.F_Cu, 0.40, [(76.215, 93.84), (77.30, 93.84)]),
    ("+3V3", pcbnew.F_Cu, 0.40, [(76.215, 95.32), (77.30, 95.32)]),
    ("+3V3", pcbnew.F_Cu, 0.40, [(76.215, 96.80), (77.30, 96.80)]),
    ("+3V3", pcbnew.F_Cu, 0.40, [(76.215, 99.39), (76.215, 102.35)]),
    ("+3V3", pcbnew.F_Cu, 0.40, [(76.215, 99.39), (77.20, 99.39)]),
    ("+3V3", pcbnew.F_Cu, 0.40, [(76.215, 100.87), (77.20, 100.87)]),
    ("+3V3", pcbnew.F_Cu, 0.40, [(76.215, 106.955), (77.26, 105.91)]),
]
Z80_DATA_VIAS = [
    ("Z5_D4", 72.92, 93.15), ("Z5_D3", 72.07, 93.15), ("Z5_D6", 72.55, 96.0), ("Z5_D6", 73.60, 97.54),
    ("+3V3", 77.30, 93.84), ("+3V3", 77.30, 95.32), ("+3V3", 77.30, 96.80), ("+3V3", 77.20, 99.39), ("+3V3", 77.20, 100.87), ("+3V3", 77.26, 105.91),
]

# The 65C02 takes these three as they are, with no filter: they keep a wider gap to every other track
QUIET_NETS = ("CPU_NMIB", "CPU_RESB", "CPU_IRQB")
QUIET_GAP_UM = 230


def sanitize_and_harden_dsn(dsn_path: str):
    """
    1. Strip any private absolute file path in `(pcb "..."` header.
    2. Enforce `(type power)` on `In1.Cu` and `In2.Cu` so inner planes stay 100% solid unbroken copper.
    3. Add B.Cu keepout under U2 EP Pad 81 (115.5, 76.0 +-1.60mm) and `(via_at_smd off)`.
    4. Split `Power` nets into an explicit `600 um` (`0.60 mm`) Specctra netclass (`600:300 um` vias),
       with `+5V_HDMI` at `400 um` (`0.40 mm`, max inline width for 0.50mm-pitch J_HDMI Pin 18!).
    5. Put `QUIET_NETS` in a class of their own that keeps `QUIET_GAP_UM` from every other track.
    """
    txt = open(dsn_path, "r").read()
    base = os.path.basename(dsn_path)
    txt = re.sub(r'^\(pcb\s+"[^"]+"', f'(pcb "{base}"', txt, count=1)

    for lyr in ("In1.Cu", "In2.Cu"):
        txt = re.sub(
            rf'(\(layer\s+{re.escape(lyr)}\s+\(type\s+)signal(\))',
            r'\1power\2',
            txt,
        )

    x0, x1 = int((115.5 - 1.60) * 1000), int((115.5 + 1.60) * 1000)
    y0, y1 = int(-(76.0 - 1.60) * 1000), int(-(76.0 + 1.60) * 1000)
    ep_keepout = f'    (keepout "ep81_bcu" (polygon B.Cu 0  {x0} {y0}  {x1} {y0}  {x1} {y1}  {x0} {y1}  {x0} {y0}))\n'
    if "(via_at_smd" not in txt:
        txt = txt.replace(
            '(via "Via[0-3]_500:250_um")',
            ep_keepout + '    (via "Via[0-3]_500:250_um" "Via[0-3]_600:300_um")\n    (via_at_smd off)',
            1,
        )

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

    m = re.search(r'(\(class\s+kicad_default\s+)(.*?)(\s*\(circuit)', txt, re.S)
    if m and "(class Power " not in txt:
        tokens = m.group(2).split()
        pset = set(POWER_NETS) - {"+5V_HDMI"}
        sig_tokens = [t for t in tokens if t not in pset and t != "+5V_HDMI" and t not in QUIET_NETS]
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
            "\n    (class PowerHDMI +5V_HDMI\n"
            "      (circuit\n"
            '        (use_via "Via[0-3]_500:250_um")\n'
            "      )\n"
            "      (rule\n"
            "        (width 400)\n"
            "        (clearance 150)\n"
            "      )\n"
            "    )"
        )
        power_cls += (
            "\n    (class Quiet " + " ".join(QUIET_NETS) + "\n"
            "      (clearance_class quiet)\n"
            "      (circuit\n"
            '        (use_via "Via[0-3]_500:250_um")\n'
            "      )\n"
            "      (rule\n"
            "        (width 160)\n"
            "      )\n"
            "    )"
        )
        gap = "      (clearance 37.5 (type smd_smd))\n"
        assert txt.count(gap) == 1, "rule for the quiet nets not placed"
        txt = txt.replace(gap, gap + f"      (clearance {QUIET_GAP_UM} (type quiet_wire))\n")
        net_end = txt.rfind("\n  )\n  (wiring")
        if net_end != -1:
            txt = txt[:net_end] + power_cls + txt[net_end:]

    txt = skip_centre_pad(txt, "U2")

    with open(dsn_path, "w") as f:
        f.write(txt)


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
        builder.add_fiducials([(41.62, 49.12), (37.12, 120.62), (162.62, 120.62)])
        builder.preroute_critical_nets()
        builder.add_inner_power_planes(fill=False)
        builder.write_project_and_fab_csvs()
        pcbnew.SaveBoard(pcb_path, builder.board)
        ok = pcbnew.ExportSpecctraDSN(builder.board, args.dsn)
        sanitize_and_harden_dsn(args.dsn)
        print(f"Prepared unrouted JES-01 Rev 0.9 PCB & sanitized DSN ({ok}): {args.dsn}")
    elif args.stage == "finalize":
        board = pcbnew.LoadBoard(pcb_path)
        board.GetDesignSettings().SetAuxOrigin(pt(BX0, BY1))
        board.GetDesignSettings().SetGridOrigin(pt(BX0, BY1))
        board.GetDesignSettings().m_HoleClearance = mm(0.18)
        ok = pcbnew.ImportSpecctraSES(board, args.ses)
        print(f"Imported Freerouting SES ({ok}): {args.ses}")

        trim_loose_ends(board, ("USB_DM", "USB_DP"))
        from power_widen_helper import widen_power_tracks
        widen_power_tracks(board, POWER_NETS)
        pour_rp2350_core(board, "U2")

        # Insert 3x3 thermal/ground via grid cleanly inside RP2350B (U2) EP Pad 81 -> solid In1.Cu GND
        gnd_net = board.FindNet("GND")
        for dx in (-1.10, 0.0, 1.10):
            for dy in (-1.10, 0.0, 1.10):
                v = pcbnew.PCB_VIA(board)
                v.SetPosition(pt(115.5 + dx, 76.0 + dy))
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
        print(f"Saved finalized 4-layer routed JES-01 Rev 0.9 PCB: {pcb_path}")


if __name__ == "__main__":
    main()
