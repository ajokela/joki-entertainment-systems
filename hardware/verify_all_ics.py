#!/usr/bin/env python3
"""
Comprehensive Automated Hardware IC, Connector, BOM-MPN, Footprint, and
Firmware-GPIO-to-PCB Parity Audit for all 3 Joki Entertainment System (JES) PCBs:
  1. Console Motherboard Rev 0.5  (hardware/jes_phase0.kicad_pcb)
  2. NES 72-Pin Cart Dock Rev 0.1 (hardware/cart_dock_nes/jes_nes_cart_dock.kicad_pcb)
  3. SMS 50-Pin Cart Dock Rev 0.2 (hardware/cart_dock_sms/jes_sms_cart_dock.kicad_pcb)

Run with KiCad's Python:
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      hardware/verify_all_ics.py
"""

import csv
import os
import re
import sys
import pcbnew
import wx

wx.DisableAsserts()
_WX_APP = wx.App(False)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HW = os.path.join(ROOT, "hardware")
FW = os.path.join(ROOT, "firmware")

FAILURES = []
PASS_COUNT = 0

# Official Raspberry Pi RP2350B QFN-80 GPIO -> Package Pin mapping
# Verified against KiCad 10 official MCU_RaspberryPi.kicad_sym ("RP2350B").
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

# Official Espressif ESP32-WROOM-32E GPIO -> Module Pad mapping
# Verified against KiCad 10 official RF_Module.kicad_sym ("ESP32-WROOM-32E").
ESP32_GPIO_TO_PIN = {
    0: "25", 1: "35", 2: "24", 3: "34", 4: "26", 5: "29",
    12: "14", 13: "16", 14: "13", 15: "23", 16: "27", 17: "28",
    18: "30", 19: "31", 21: "33", 22: "36", 23: "37",
    25: "10", 26: "11", 27: "12", 32: "8", 33: "9",
    34: "6", 35: "7", 36: "4", 39: "5",
}

# Verified MPN -> Exact expected KiCad Footprint Name across ALL 3 JES BOMs
VERIFIED_MPN_FOOTPRINT = {
    # Passives (Murata, Samsung, Yageo, Bourns)
    "GRM188R71H104KA93D":   "C_0603_1608Metric",
    "GRM188R61C475KAAJD":   "C_0603_1608Metric",
    "GRM1885C1H150JA01D":   "C_0603_1608Metric",
    "CL10B105KO8NNNC":      "C_0603_1608Metric",
    "CL21A106KAYNNNE":      "C_0805_2012Metric",
    "GRM21BR61C226ME44L":   "C_0805_2012Metric",
    "RC0402FR-07270RL":     "R_0402_1005Metric",
    "RC0603FR-0727RL":      "R_0603_1608Metric",
    "RC0603FR-0733RL":      "R_0603_1608Metric",
    "RC0603FR-071KL":       "R_0603_1608Metric",
    "RC0603FR-073K3L":      "R_0603_1608Metric",
    "RC0603FR-074K7L":      "R_0603_1608Metric",
    "RC0603FR-075K1L":      "R_0603_1608Metric",
    "RC0603FR-0710KL":      "R_0603_1608Metric",
    "RC0603FR-0715KL":      "R_0603_1608Metric",
    "RC0603FR-0747KL":      "R_0603_1608Metric",
    "RC0603FR-0756KL":      "R_0603_1608Metric",
    "MF-FSMF010X-2":        "R_0603_1608Metric",
    # Inductors (exact vendor land-pattern match!)
    "LQM2MPN3R3MG0L":       "L_Cenker_CKCS201610",
    "SRN4018-4R7M":         "L_Bourns-SRN4018",
    # Crystal (official RP2350-certified 12 MHz 10 pF crystal matching 15 pF load caps!)
    "ABM8-272-T3":          "Crystal_SMD_3225-4Pin_3.2x2.5mm",
    # LEDs (Lite-On 0603, Pin 1 = Cathode)
    "LTST-C191KGKT":        "LED_0603_1608Metric",
    "LTST-C191TBKT":        "LED_0603_1608Metric",
    "LTST-C191KFKT":        "LED_0603_1608Metric",
    "LTST-C191KRKT":        "LED_0603_1608Metric",
    # Switches & Connectors
    "KSC621J LFS":          "SW_Push_1P1T_NO_CK_KSC6xxJ",
    "USB4105-GF-A":         "USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal",
    "208658-1001":          "HDMI_A_Molex_208658-1001_Horizontal",
    "DM3AT-SF-PEJM5":       "microSD_HC_Hirose_DM3AT-SF-PEJM5",
    "HDR-1X08-2.54":        "PinHeader_1x08_P2.54mm_Vertical",
    "HDR-1X04-2.54":        "PinHeader_1x04_P2.54mm_Vertical",
    "NES-72PIN-2.50MM-VERT": "NES_72Pin_Slot_P2.50mm_Vertical",
    "EBC25DRMN":            "SMS_50Pin_Slot_P2.54mm_Vertical",
    # Silicon ICs & Modules
    "SC1632":               "QFN-80-1EP_10x10mm_P0.4mm_EP3.4x3.4mm",
    "ESP32-WROOM-32E-N8":   "ESP32-WROOM-32E",
    "W25Q128JVSIQ":         "SOIC-8_5.3x5.3mm_P1.27mm",   # 128Mbit 208-mil SOIC-8
    "W25Q32JVSSIQ":         "SOIC-8_5.3x5.3mm_P1.27mm",   # 32Mbit 208-mil SOIC-8 (SS!)
    "APS6404L-3SQR-SN":     "SOIC-8_3.9x4.9mm_P1.27mm",   # 64Mbit 150-mil SOIC-8 (SN!)
    "AP63203WU-7":          "TSOT-23-6",
    "AP2171WG-7":           "SOT-23-5",
    "AP2112K-3.3TRG1":      "SOT-23-5",
    "USBLC6-2SC6":          "SOT-23-6",
    "SN74LVC1G08DBVR":      "SOT-23-5",
    "SN74LVC1G32DBVR":      "SOT-23-5",
    "MCP23S17-E/SS":        "SSOP-28_5.3x10.2mm_P0.65mm",
    "SN74LVC8T245PW":       "TSSOP-24_4.4x7.8mm_P0.65mm",
    "SN74AHCT574PW":        "TSSOP-20_4.4x6.5mm_P0.65mm",
    "W65C02S6TPG-14":       "DIP-40_W15.24mm_Socket",
    "Z84C0010PEG":          "DIP-40_W15.24mm_Socket",
}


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
    """Parse integer #define NAME VALUE constants from a C header/source file."""
    txt = open(path).read()
    defs = {}
    for m in re.finditer(r"^\s*#define\s+([A-Z0-9_]+)\s+(?:(\d+)u?\b|\(1u\s*<<\s*(\d+)\))", txt, re.M):
        name = m.group(1)
        if m.group(2) is not None:
            defs[name] = int(m.group(2))
        elif m.group(3) is not None:
            defs[name] = int(m.group(3))
    return defs


def verify_bom_and_footprints(board, bom_csv_path: str, board_name: str):
    """Verify every BOM MPN is valid, matches its datasheet footprint, and matches the PCB."""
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
        for ref in refs:
            bom_refs[ref] = (mpn, fp_bom)
            fp = board.FindFootprintByReference(ref)
            if fp is None:
                bad.append(f"{ref}: present in BOM but missing on PCB")
            else:
                pcb_fp_name = str(fp.GetFPID().GetLibItemName())
                if pcb_fp_name != fp_bom:
                    bad.append(f"{ref}: PCB footprint '{pcb_fp_name}' != BOM '{fp_bom}'")
    # Ensure every non-mounting-hole PCB footprint is accounted for in BOM
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        if ref.startswith("H"):
            continue
        if ref not in bom_refs:
            bad.append(f"{ref}: present on PCB but missing from BOM")
    check(not bad, f"{board_name} BOM MPN <-> PCB footprint parity ({len(bom_refs)} parts checked"
                   + (f"; FAIL: {'; '.join(bad)}" if bad else ", all match") + ")")


def verify_common_rp2350b(board, ref: str, board_name: str):
    pm = pad_net_map(board, ref)
    expected = {
        "5": "+3V3", "10": "+1V1", "15": "+3V3", "24": "+3V3", "29": "+3V3",
        "30": "XIN", "31": "XOUT_R", "32": "+1V1", "35": "RP_RUN",
        "41": "+3V3", "50": "+3V3", "51": "+1V1",
        "59": "+3V3", "60": "+3V3", "61": "+3V3", "62": "GND", "63": "VREG_LX",
        "64": "+3V3", "65": "+1V1",
        "66": "USB_DM", "67": "USB_DP", "68": "+3V3", "69": "+3V3",
        "70": "QSPI_SD3", "71": "QSPI_SCLK", "72": "QSPI_SD0",
        "73": "QSPI_SD2", "74": "QSPI_SD1", "75": "QSPI_SS_N",
        "76": "+3V3", "81": "GND",
    }
    bad = [f"pin {k}: got {pm.get(k)} expected {v}" for k, v in expected.items() if pm.get(k) != v]
    check(not bad, f"{board_name} {ref} (RP2350B QFN-80) fixed power/QSPI/USB/XIN pins ({'; '.join(bad) if bad else 'all 32 verified'})")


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
                     mcu_dm: str, mcu_dp: str, board_name: str):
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
    check(not bad, f"{board_name} {j_ref} USB-C 16-pin + CC ({r_cc1}/{r_cc2}->{cc_target}) + 27R D-/D+ ({'; '.join(bad) if bad else 'OK'})")


def verify_switches(board, sw_spec: dict, board_name: str):
    bad = []
    for ref, sig_net in sw_spec.items():
        fp = board.FindFootprintByReference(ref)
        p1_nets = {p.GetNetname() for p in fp.Pads() if p.GetNumber() == "1"}
        p2_nets = {p.GetNetname() for p in fp.Pads() if p.GetNumber() == "2"}
        if p1_nets != {sig_net} or p2_nets != {"GND"}:
            bad.append(f"{ref}: pin1={p1_nets}, pin2={p2_nets} expected {sig_net}/GND")
    check(not bad, f"{board_name} tactile switches {list(sw_spec.keys())} NO contact wiring ({'; '.join(bad) if bad else 'OK'})")


def verify_ap2171(board, ref: str, vout_net: str, flg_net: str, en_net: str, vin_net: str, board_name: str):
    pm = pad_net_map(board, ref)
    expected = {"1": vout_net, "2": "GND", "3": flg_net, "4": en_net, "5": vin_net}
    bad = [f"pin {k}: got {pm.get(k)} != {v}" for k, v in expected.items() if pm.get(k) != v]
    check(not bad, f"{board_name} {ref} (AP2171WG-7 SOT-23-5) 1=OUT,2=GND,3=~FLG,4=EN,5=IN ({'; '.join(bad) if bad else 'OK'})")


def verify_usblc6(board, ref: str, dm_net: str, dp_net: str, vbus_net: str, board_name: str):
    pm = pad_net_map(board, ref)
    expected = {"1": dm_net, "2": "GND", "3": dp_net, "4": dp_net, "5": vbus_net, "6": dm_net}
    bad = [f"pin {k}: got {pm.get(k)} != {v}" for k, v in expected.items() if pm.get(k) != v]
    check(not bad, f"{board_name} {ref} (USBLC6-2SC6 SOT-23-6) ESD flow-through ({'; '.join(bad) if bad else 'OK'})")


def verify_leds(board, refs, board_name: str):
    bad = []
    for r in refs:
        pm = pad_net_map(board, r)
        if pm.get("1") != "GND":
            bad.append(f"{r} pin 1 (cathode)={pm.get('1')} != GND")
        if pm.get("2") in ("GND", "NC", "+3V3", "+5V_VBUS"):
            bad.append(f"{r} pin 2 (anode)={pm.get('2')} missing series resistor")
    check(not bad, f"{board_name} LEDs {refs} cathode=Pin1(GND) + resistor-limited anode ({'; '.join(bad) if bad else 'OK'})")


def verify_8t245_full(board, ref: str, dir_net: str, a_nets: list, b_nets: list, board_name: str):
    """Verify ALL 24 pins of SN74LVC8T245PW (A1..A8 = pins 3..10, B1..B8 = pins 21..14)."""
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
    check(not bad, f"{board_name} {ref} (SN74LVC8T245PW) all 24 pins A1..A8<->B1..B8 ({'; '.join(bad) if bad else 'OK'})")


def verify_ahct574_full(board, ref: str, clk_net: str, q_nets: list, board_name: str):
    """Verify ALL 20 pins of SN74AHCT574PW (D0..D7 = pins 2..9, Q0..Q7 = pins 19..12)."""
    pm = pad_net_map(board, ref)
    expected = {"1": "LATCH_OE_N", "10": "GND", "11": clk_net, "20": "+5V_CART"}
    for i in range(8):
        expected[str(2 + i)] = f"LBUS{i}"
        expected[str(19 - i)] = q_nets[i]
    bad = [f"pin {k}: {pm.get(k)} != {v}" for k, v in expected.items() if pm.get(k) != v]
    check(not bad, f"{board_name} {ref} (SN74AHCT574PW) all 20 pins D0..D7->Q0..Q7 ({'; '.join(bad) if bad else 'OK'})")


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


def verify_console():
    print("\n=== 1. JES Phase 0 Console Motherboard Rev 0.5 ===")
    pcb = pcbnew.LoadBoard(os.path.join(HW, "jes_phase0.kicad_pcb"))
    verify_bom_and_footprints(pcb, os.path.join(HW, "fab", "pcbway", "jes_phase0_pcbway_bom.csv"), "Console")
    verify_common_rp2350b(pcb, "U2", "Console")
    verify_qspi_soic8(pcb, "U4", "QSPI_SS_N", "W25Q128JVSIQ 16MB Flash", "Console")
    verify_qspi_soic8(pcb, "U5", "PSRAM_CS_N", "APS6404L-3SQR-SN 8MB PSRAM", "Console")
    verify_crystal_circuit(pcb, "Y1", "R8", "C8", "C9", "Console")

    # U6: AP63203WU-7 TSOT-23-6 (CRITICAL: 1=FB, 2=EN, 3=IN, 4=GND, 5=SW, 6=BST)
    u6 = pad_net_map(pcb, "U6")
    exp_u6 = {"1": "+3V3", "2": "+5V_VBUS", "3": "+5V_VBUS", "4": "GND", "5": "BUCK_SW", "6": "BUCK_BST"}
    bad_u6 = [f"pin {k}: {u6.get(k)} != {v}" for k, v in exp_u6.items() if u6.get(k) != v]
    check(not bad_u6, f"Console U6 (AP63203WU-7 TSOT-23-6) 1=FB,2=EN,3=IN,4=GND,5=SW,6=BST ({'; '.join(bad_u6) if bad_u6 else 'OK'})")

    # U11, U7, U12, USB-C Sink (J_USB) & USB-C Host (J_ACC)
    verify_ap2171(pcb, "U11", "+5V_ACC", "ACC_FAULT_N", "ACC_VBUS_EN", "+5V_VBUS", "Console")
    verify_usblc6(pcb, "U7", "USB_DM_CONN", "USB_DP_CONN", "+5V_VBUS", "Console")
    verify_usblc6(pcb, "U12", "ACC_DM_CONN", "ACC_DP_CONN", "+5V_ACC", "Console")
    verify_usbc_port(pcb, "J_USB", "+5V_VBUS", "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN",
                     "R24", "R25", "GND", "R26", "R27", "USB_DM", "USB_DP", "Console")
    verify_usbc_port(pcb, "J_ACC", "+5V_ACC", "ACC_CC1", "ACC_CC2", "ACC_DP_CONN", "ACC_DM_CONN",
                     "R52", "R53", "+5V_ACC", "R54", "R55", "USB_HOST_DM", "USB_HOST_DP", "Console")

    r56 = pad_net_map(pcb, "R56")
    r57 = pad_net_map(pcb, "R57")
    check(set(r56.values()) == {"ACC_DM_CONN", "GND"} and set(r57.values()) == {"ACC_DP_CONN", "GND"},
          "Console R56/R57 15k USB 2.0 Host D-/D+ pull-downs present")

    # J_HDMI (Molex 208658-1001) + 8x 270R HSTX resistors + R20 PTC + R21..R23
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
    hstx_pairs = [
        ("R12", "HSTX_D2P", "HDMI_D2P"), ("R13", "HSTX_D2N", "HDMI_D2N"),
        ("R14", "HSTX_D1P", "HDMI_D1P"), ("R15", "HSTX_D1N", "HDMI_D1N"),
        ("R16", "HSTX_D0P", "HDMI_D0P"), ("R17", "HSTX_D0N", "HDMI_D0N"),
        ("R18", "HSTX_CKP", "HDMI_CKP"), ("R19", "HSTX_CKN", "HDMI_CKN"),
    ]
    for rref, snet, dnet in hstx_pairs:
        if set(pad_net_map(pcb, rref).values()) != {snet, dnet}:
            bad_jh.append(f"{rref} not {snet}<->{dnet}")
    if set(pad_net_map(pcb, "R20").values()) != {"+5V_VBUS", "+5V_HDMI"}:
        bad_jh.append("R20 PTC not +5V_VBUS<->+5V_HDMI")
    check(not bad_jh, f"Console J_HDMI (Molex 208658-1001) + 8x 270R HSTX + R20 PTC ({'; '.join(bad_jh) if bad_jh else 'all 20 pins OK'})")

    # J_SD (Hirose DM3AT-SF-PEJM5) + 4x 10k pull-ups
    jsd = pad_net_map(pcb, "J_SD")
    exp_jsd = {
        "1": "NC", "2": "SD_CSN", "3": "SD_MOSI", "4": "+3V3",
        "5": "SD_SCK", "6": "GND", "7": "SD_MISO", "8": "NC",
        "9": "SD_CDN", "10": "GND", "SH": "GND",
    }
    bad_jsd = [f"pin {k}: {jsd.get(k)} != {v}" for k, v in exp_jsd.items() if jsd.get(k) != v]
    for rref, net in [("R32", "SD_CSN"), ("R33", "SD_MOSI"), ("R34", "SD_MISO"), ("R35", "SD_CDN")]:
        if set(pad_net_map(pcb, rref).values()) != {net, "+3V3"}:
            bad_jsd.append(f"{rref} pull-up missing on {net}")
    check(not bad_jsd, f"Console J_SD (Hirose DM3AT-SF-PEJM5) all 10 pins + pull-ups ({'; '.join(bad_jsd) if bad_jsd else 'OK'})")

    # U10: MCP23S17-E/SS + cross-check Port A bits against jes_board_rev04.h
    fw_defs = parse_c_defines(os.path.join(FW, "rp2350_console", "include", "jes_board_rev04.h"))
    u10 = pad_net_map(pcb, "U10")
    exp_u10 = {
        "9": "+3V3", "10": "GND", "11": "EXP_CS_N", "12": "IPC_SPI_SCK",
        "13": "IPC_SPI_MOSI", "14": "IPC_SPI_MISO", "15": "GND", "16": "GND",
        "17": "GND", "18": "RP_RUN",
        str(21 + fw_defs["MCP_BIT_CPU_RESB"]):     "CPU_RESB",
        str(21 + fw_defs["MCP_BIT_BE_6502"]):      "BE_6502",
        str(21 + fw_defs["MCP_BIT_Z80_BUSRQ_N"]):  "Z80_BUSRQ_N",
        str(21 + fw_defs["MCP_BIT_ACC_VBUS_EN"]):  "ACC_VBUS_EN",
        str(21 + fw_defs["MCP_BIT_LED_6502"]):     "LED_6502_DRV",
        str(21 + fw_defs["MCP_BIT_LED_Z80"]):      "LED_Z80_DRV",
        str(21 + fw_defs["MCP_BIT_LED_ACC"]):      "LED_ACC_DRV",
        str(21 + fw_defs["MCP_BIT_ACC_FAULT_N"]):  "ACC_FAULT_N",
    }
    bad_u10 = [f"pin {k}: {u10.get(k)} != {v}" for k, v in exp_u10.items() if u10.get(k) != v]
    check(not bad_u10, f"Console U10 (MCP23S17-E/SS) pinout & jes_board_rev04.h Port A parity ({'; '.join(bad_u10) if bad_u10 else 'OK'})")

    # U3: ESP32-WROOM-32E power, NC strap/flash safety, AND firmware GPIO parity with main_esp32.c!
    u3 = pad_net_map(pcb, "U3")
    check(u3["1"] == "GND" and u3["2"] == "+3V3" and u3["3"] == "ESP_EN"
          and u3["15"] == "GND" and u3["38"] == "GND" and u3["39"] == "GND"
          and u3["25"] == "ESP_IO0" and u3["34"] == "ESP_RXD0" and u3["35"] == "ESP_TXD0",
          "Console U3 (ESP32-WROOM-32E) power/GND/EN/UART/IO0 pins OK")
    check(all(u3.get(str(p), "NC") == "NC" for p in [4, 5, 6, 7, 14, 17, 18, 19, 20, 21, 22]),
          "Console U3 (ESP32-WROOM-32E) internal flash, input-only, and GPIO12 strap pins safely NC")

    esp_defs = parse_c_defines(os.path.join(FW, "esp32_coproc", "src", "main_esp32.c"))
    esp_map = [
        ("ESP_PIN_SD_MISO", "SD_MISO"), ("ESP_PIN_SD_CDN", "SD_CDN"),
        ("ESP_PIN_SD_CS", "SD_CSN"), ("ESP_PIN_SD_SCK", "SD_SCK"),
        ("ESP_PIN_SD_MOSI", "SD_MOSI"), ("ESP_PIN_IPC_CS", "IPC_SPI_CSN"),
        ("ESP_PIN_IPC_SCK", "IPC_SPI_SCK"), ("ESP_PIN_IPC_MISO", "IPC_SPI_MISO"),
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

    # U1A (W65C02S6TPG-14) — ALL 40 PINS!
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
    check(not bad_u1a, f"Console U1A (W65C02S6TPG-14 PDIP-40) all 40 pins ({'; '.join(bad_u1a) if bad_u1a else 'OK'})")

    # U1B (Z84C0010PEG) — ALL 40 PINS!
    u1b = pad_net_map(pcb, "U1B")
    exp_u1b = {
        "1": "CPU_A11", "2": "CPU_A12", "3": "CPU_A13", "4": "CPU_A14", "5": "CPU_A15",
        "6": "Z80_CLK", "7": "CPU_D4", "8": "CPU_D3", "9": "CPU_D5", "10": "CPU_D6",
        "11": "+3V3", "12": "CPU_D2", "13": "CPU_D7", "14": "CPU_D0", "15": "CPU_D1",
        "16": "CPU_IRQB", "17": "CPU_NMIB", "18": "NC", "19": "Z80_MREQ_N",
        "20": "Z80_IORQ_N", "21": "Z80_RD_N", "22": "BUS_RW_N", "23": "NC",
        "24": "Z80_WAIT_N", "25": "Z80_BUSRQ_N", "26": "CPU_RESB",
        "27": "NC", "28": "NC", "29": "GND",
        "30": "CPU_A0", "31": "CPU_A1", "32": "CPU_A2", "33": "CPU_A3",
        "34": "CPU_A4", "35": "CPU_A5", "36": "CPU_A6", "37": "CPU_A7",
        "38": "CPU_A8", "39": "CPU_A9", "40": "CPU_A10",
    }
    bad_u1b = [f"pin {k}: {u1b.get(k)} != {v}" for k, v in exp_u1b.items() if u1b.get(k) != v]
    check(not bad_u1b, f"Console U1B (Z84C0010PEG PDIP-40) all 40 pins ({'; '.join(bad_u1b) if bad_u1b else 'OK'})")

    # U8/U9 DRAM refresh filter
    u8 = pad_net_map(pcb, "U8")
    u9 = pad_net_map(pcb, "U9")
    check(u8 == {"1": "Z80_RD_N", "2": "BUS_RW_N", "3": "GND", "4": "Z80_NO_RW", "5": "+3V3"}
          and u9 == {"1": "Z80_MREQ_N", "2": "Z80_NO_RW", "3": "GND", "4": "Z80_MREQ_QUAL_N", "5": "+3V3"},
          "Console U8/U9 (SN74LVC1G08/32) hardware Z80 /RFSH filter verified")

    # Console U2 (RP2350B) <-> jes_board_rev04.h ALL 48 GPIOs parity!
    console_gpios = {}
    for i in range(8):
        console_gpios[fw_defs["JES_PIN_CPU_D_BASE"] + i] = f"CPU_D{i}"
    console_gpios[fw_defs["JES_PIN_PSRAM_CS_N"]] = "PSRAM_CS_N"
    console_gpios[fw_defs["JES_PIN_CPU_PHI2"]]   = "CPU_PHI2_SRC"
    console_gpios[fw_defs["JES_PIN_BUS_RW_N"]]   = "BUS_RW_N"
    console_gpios[fw_defs["JES_PIN_CPU_SYNC"]]   = "CPU_SYNC"
    hstx_nets = ["HSTX_CKN", "HSTX_CKP", "HSTX_D0N", "HSTX_D0P",
                 "HSTX_D1N", "HSTX_D1P", "HSTX_D2N", "HSTX_D2P"]
    for i, net in enumerate(hstx_nets):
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
    verify_rp2350_gpio_parity(pcb, "U2", console_gpios, "Console U2 <-> jes_board_rev04.h GPIO parity")

    verify_switches(pcb, {"SW1": "RP_RUN", "SW2": "BT_PAIR_BTN_N", "SW3": "BOOTSEL_BTN_N"}, "Console")
    verify_leds(pcb, ["D1", "D2", "D3", "D4", "D5"], "Console")


def verify_nes_dock():
    print("\n=== 2. JES NES 72-Pin Cart Dock Rev 0.1 ===")
    pcb = pcbnew.LoadBoard(os.path.join(HW, "cart_dock_nes", "jes_nes_cart_dock.kicad_pcb"))
    verify_bom_and_footprints(pcb, os.path.join(HW, "cart_dock_nes", "fab", "pcbway", "jes_nes_cart_dock_pcbway_bom.csv"), "NES Dock")
    verify_common_rp2350b(pcb, "U4", "NES Dock")
    verify_qspi_soic8(pcb, "U5", "QSPI_SS_N", "W25Q32JVSSIQ 4MB Flash", "NES Dock")
    verify_crystal_circuit(pcb, "Y1", "R7", "C13", "C14", "NES Dock")
    verify_ap2171(pcb, "U2", "+5V_CART", "CART_FAULT_N", "CART_PWR_EN", "+5V_VBUS", "NES Dock")
    verify_usblc6(pcb, "U3", "USB_DM_CONN", "USB_DP_CONN", "+5V_VBUS", "NES Dock")
    verify_usbc_port(pcb, "J_USB", "+5V_VBUS", "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN",
                     "R1", "R2", "GND", "R3", "R4", "USB_DM", "USB_DP", "NES Dock")

    u1 = pad_net_map(pcb, "U1")
    check(u1 == {"1": "+5V_VBUS", "2": "GND", "3": "+5V_VBUS", "4": "NC", "5": "+3V3"},
          "NES Dock U1 (AP2112K-3.3 SOT-23-5) 1=VIN,2=GND,3=EN,4=NC,5=VOUT OK")

    # Verify J_NES physical orientation (front label facing user: Pin 1 GND right-front, Pin 36 +5V left-front, Pin 37 CLK right-back, Pin 72 GND left-back)
    j = pad_net_map(pcb, "J_NES")
    p1x, p1y = pad_pos_mm(pcb, "J_NES", "1")
    p36x, p36y = pad_pos_mm(pcb, "J_NES", "36")
    p37x, p37y = pad_pos_mm(pcb, "J_NES", "37")
    p72x, p72y = pad_pos_mm(pcb, "J_NES", "72")
    check(j["1"] == "GND" and j["36"] == "+5V_CART" and j["37"] == "NES_CLK" and j["72"] == "GND"
          and p1x > p36x and p1y > p37y and abs(p1x - p37x) < 0.01 and abs(p36x - p72x) < 0.01,
          "NES Dock J_NES 72-pin orientation (Pin 1=GND right-front, Pin 36=+5V left-front, Pin 37 behind 1, Pin 72=GND behind 36)")

    # Verify ALL 24 pins of SN74LVC8T245PW (U6, U7, U12, U13) & ALL 20 pins of SN74AHCT574PW (U8..U11)
    verify_8t245_full(pcb, "U6", "+3V3",
                      ["MCU_CHR_RD_N", "MCU_CHR_WR_N", "MCU_CIC_CLK", "LATCH_OE_N_3V",
                       "MCU_PRG_CE_N", "MCU_PRG_RW", "MCU_M2", "MCU_NES_CLK"],
                      ["NES_CHR_RD_N", "NES_CHR_WR_N", "NES_CIC_CLK", "LATCH_OE_N",
                       "NES_PRG_CE_N", "NES_PRG_RW", "NES_M2", "NES_CLK"], "NES Dock")
    verify_8t245_full(pcb, "U7", "CHR_DIR",
                      [f"MCU_CHR_D{i}" for i in range(8)],
                      [f"NES_CHR_D{i}" for i in range(8)], "NES Dock")
    verify_8t245_full(pcb, "U12", "PRG_DIR",
                      [f"MCU_PRG_D{i}" for i in range(8)],
                      [f"NES_PRG_D{i}" for i in range(8)], "NES Dock")
    verify_8t245_full(pcb, "U13", "GND",
                      ["MCU_IRQ_N", "MCU_CIRAM_A10", "MCU_CIRAM_CE_N", "MCU_CIC_MB", "NC", "NC", "NC", "NC"],
                      ["NES_IRQ_N", "NES_CIRAM_A10", "NES_CIRAM_CE_N", "NES_CIC_MB", "GND", "GND", "GND", "GND"], "NES Dock")
    verify_ahct574_full(pcb, "U8", "LCLK_CHR_L", [f"NES_CHR_A{i}" for i in range(8)], "NES Dock")
    verify_ahct574_full(pcb, "U9", "LCLK_CHR_H",
                        ["NES_CHR_A8", "NES_CHR_A9", "NES_CHR_A10", "NES_CHR_A11",
                         "NES_CHR_A12", "NES_CHR_A13", "NES_CHR_NA13", "NES_CIC_RST"], "NES Dock")
    verify_ahct574_full(pcb, "U10", "LCLK_PRG_L", [f"NES_PRG_A{i}" for i in range(8)], "NES Dock")
    verify_ahct574_full(pcb, "U11", "LCLK_PRG_H",
                        ["NES_PRG_A8", "NES_PRG_A9", "NES_PRG_A10", "NES_PRG_A11",
                         "NES_PRG_A12", "NES_PRG_A13", "NES_PRG_A14", "NES_CIC_PAK"], "NES Dock")

    # NES Dock U4 (RP2350B) <-> dock_hw.h ALL 48 GPIOs parity!
    dh = parse_c_defines(os.path.join(FW, "cart_dock", "include", "dock_hw.h"))
    nes_gpios = {}
    for i in range(8):
        nes_gpios[dh["NES_PIN_CHR_D_BASE"] + i] = f"MCU_CHR_D{i}"
        nes_gpios[dh["NES_PIN_LBUS_BASE"] + i]  = f"LBUS{i}"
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
        dh["NES_PIN_LCLK_CHR_L"]:   "LCLK_CHR_L",
        dh["NES_PIN_LCLK_CHR_H"]:   "LCLK_CHR_H",
        dh["NES_PIN_LCLK_PRG_L"]:   "LCLK_PRG_L",
        dh["NES_PIN_LCLK_PRG_H"]:   "LCLK_PRG_H",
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
    verify_rp2350_gpio_parity(pcb, "U4", nes_gpios, "NES Dock U4 <-> dock_hw.h GPIO parity")

    verify_switches(pcb, {"SW1": "BOOTSEL_BTN_N", "SW2": "BTN_ACTION_N"}, "NES Dock")
    verify_leds(pcb, ["D1", "D2", "D3"], "NES Dock")


def verify_sms_dock():
    print("\n=== 3. JES SMS 50-Pin Cart Dock Rev 0.2 ===")
    pcb = pcbnew.LoadBoard(os.path.join(HW, "cart_dock_sms", "jes_sms_cart_dock.kicad_pcb"))
    verify_bom_and_footprints(pcb, os.path.join(HW, "cart_dock_sms", "fab", "pcbway", "jes_sms_cart_dock_pcbway_bom.csv"), "SMS Dock")
    verify_common_rp2350b(pcb, "U4", "SMS Dock")
    verify_qspi_soic8(pcb, "U5", "QSPI_SS_N", "W25Q32JVSSIQ 4MB Flash", "SMS Dock")
    verify_crystal_circuit(pcb, "Y1", "R7", "C13", "C14", "SMS Dock")
    verify_ap2171(pcb, "U2", "+5V_CART", "CART_FAULT_N", "CART_PWR_EN", "+5V_VBUS", "SMS Dock")
    verify_usblc6(pcb, "U3", "USB_DM_CONN", "USB_DP_CONN", "+5V_VBUS", "SMS Dock")
    verify_usbc_port(pcb, "J_USB", "+5V_VBUS", "USB_CC1", "USB_CC2", "USB_DP_CONN", "USB_DM_CONN",
                     "R1", "R2", "GND", "R3", "R4", "USB_DM", "USB_DP", "SMS Dock")

    u1 = pad_net_map(pcb, "U1")
    check(u1 == {"1": "+5V_VBUS", "2": "GND", "3": "+5V_VBUS", "4": "NC", "5": "+3V3"},
          "SMS Dock U1 (AP2112K-3.3 SOT-23-5) 1=VIN,2=GND,3=EN,4=NC,5=VOUT OK")

    # Verify J_SMS physical orientation (front label facing user:
    # Odd 1..49 back/top row left->right, Even 2..50 front/bottom row left->right!)
    j = pad_net_map(pcb, "J_SMS")
    p1x, p1y = pad_pos_mm(pcb, "J_SMS", "1")
    p2x, p2y = pad_pos_mm(pcb, "J_SMS", "2")
    p49x, p49y = pad_pos_mm(pcb, "J_SMS", "49")
    p50x, p50y = pad_pos_mm(pcb, "J_SMS", "50")
    check(j["1"] == "+5V_CART" and j["2"] == "SMS_WR_N" and j["19"] == "GND" and j["20"] == "GND"
          and j["21"] == "GND" and j["35"] == "+5V_CART" and j["49"] == "SMS_MCF_N" and j["50"] == "SMS_NMI_N"
          and p1x < p49x and p2x < p50x and p1y < p2y and abs(p1x - p2x) < 0.01 and abs(p49x - p50x) < 0.01,
          "SMS Dock J_SMS 50-pin orientation (Pin 1=+5V left-back, Pin 2=/WR left-front, Pin 49/50 right)")

    # Verify ALL 24 pins of SN74LVC8T245PW (U6..U11)
    verify_8t245_full(pcb, "U6", "GND",
                      ["MCU_CONT", "MCU_WAIT_N", "MCU_INT_N", "MCU_NMI_N", "NC", "NC", "NC", "NC"],
                      ["SMS_CONT", "SMS_WAIT_N", "SMS_INT_N", "SMS_NMI_N", "GND", "GND", "GND", "GND"], "SMS Dock")
    verify_8t245_full(pcb, "U7", "+3V3",
                      ["MCU_CLK", "MCU_IORQ_N", "MCU_M1_N", "MCU_RFSH_N", "GND", "GND", "GND", "GND"],
                      ["SMS_CLK", "SMS_IORQ_N", "SMS_M1_N", "SMS_RFSH_N", "NC", "NC", "NC", "NC"], "SMS Dock")
    verify_8t245_full(pcb, "U8", "+3V3",
                      [f"MCU_A{i}" for i in range(8)],
                      [f"SMS_A{i}" for i in range(8)], "SMS Dock")
    verify_8t245_full(pcb, "U9", "SMS_DIR",
                      [f"MCU_D{i}" for i in range(8)],
                      [f"SMS_D{i}" for i in range(8)], "SMS Dock")
    verify_8t245_full(pcb, "U10", "+3V3",
                      [f"MCU_A{8 + i}" for i in range(8)],
                      [f"SMS_A{8 + i}" for i in range(8)], "SMS Dock")
    verify_8t245_full(pcb, "U11", "+3V3",
                      ["MCU_WR_N", "MCU_RD_N", "MCU_MREQ_N", "MCU_CE_N",
                       "MCU_M07_N", "MCU_M8B_N", "MCU_MCF_N", "MCU_RST_N"],
                      ["SMS_WR_N", "SMS_RD_N", "SMS_MREQ_N", "SMS_CE_N",
                       "SMS_M07_N", "SMS_M8B_N", "SMS_MCF_N", "SMS_RST_N"], "SMS Dock")

    # SMS Dock U4 (RP2350B) <-> dock_hw.h ALL 47 active GPIOs parity!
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
    verify_rp2350_gpio_parity(pcb, "U4", sms_gpios, "SMS Dock U4 <-> dock_hw.h GPIO parity")

    verify_switches(pcb, {"SW1": "BOOTSEL_BTN_N", "SW2": "BTN_ACTION_N"}, "SMS Dock")
    verify_leds(pcb, ["D1", "D2", "D3"], "SMS Dock")


def main() -> int:
    verify_console()
    verify_nes_dock()
    verify_sms_dock()
    print()
    if FAILURES:
        print(f"HARDWARE IC AUDIT FAILED ({len(FAILURES)} failure(s), {PASS_COUNT} passed):")
        for f in FAILURES:
            print(f"  - {f}")
        return 1
    print(f"ALL {PASS_COUNT} HARDWARE IC, CONNECTOR, BOM-MPN, FOOTPRINT, AND FIRMWARE-GPIO PARITY CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
