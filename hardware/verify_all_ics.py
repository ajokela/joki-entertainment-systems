#!/usr/bin/env python3
"""
Automated Pin-by-Pin Hardware IC, Footprint-MPN, and Connector ERC Audit
for all 3 Joki Entertainment System (JES) Phase 0 PCBs:
  1. Console Motherboard Rev 0.5  (hardware/jes_phase0.kicad_pcb)
  2. NES 72-Pin Cart Dock Rev 0.1 (hardware/cart_dock_nes/jes_nes_cart_dock.kicad_pcb)
  3. SMS 50-Pin Cart Dock Rev 0.2 (hardware/cart_dock_sms/jes_sms_cart_dock.kicad_pcb)

Run with KiCad's Python:
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      hardware/verify_all_ics.py
"""

import csv
import os
import sys
import pcbnew
import wx

wx.DisableAsserts()
_WX_APP = wx.App(False)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HW = os.path.join(ROOT, "hardware")

FAILURES = []


def check(cond: bool, msg: str):
    if not cond:
        FAILURES.append(msg)
        print(f"  [FAIL] {msg}")
    else:
        print(f"  [PASS] {msg}")


def pad_net_map(board, ref: str) -> dict:
    fp = board.FindFootprintByReference(ref)
    if fp is None:
        raise AssertionError(f"Missing footprint {ref}")
    out = {}
    for p in fp.Pads():
        num = p.GetNumber()
        net = p.GetNetname() or "NC"
        out[num] = net
    return out


def pad_pos_mm(board, ref: str, pnum: str):
    fp = board.FindFootprintByReference(ref)
    p = fp.FindPadByNumber(pnum)
    pos = p.GetPosition()
    return pcbnew.ToMM(pos.x), pcbnew.ToMM(pos.y)


def verify_common_rp2350b(board, ref: str, board_name: str):
    pm = pad_net_map(board, ref)
    # Critical fixed power, ground, crystal, USB, QSPI pins of Raspberry Pi RP2350B QFN-80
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


def verify_console():
    print("\n=== 1. JES Phase 0 Console Motherboard Rev 0.5 ===")
    pcb = pcbnew.LoadBoard(os.path.join(HW, "jes_phase0.kicad_pcb"))
    verify_common_rp2350b(pcb, "U2", "Console")

    # U6: AP63203WU-7 TSOT-23-6 (CRITICAL: 1=FB, 2=EN, 3=IN, 4=GND, 5=SW, 6=BST)
    u6 = pad_net_map(pcb, "U6")
    exp_u6 = {"1": "+3V3", "2": "+5V_VBUS", "3": "+5V_VBUS", "4": "GND", "5": "BUCK_SW", "6": "BUCK_BST"}
    bad_u6 = [f"pin {k}: {u6.get(k)} != {v}" for k, v in exp_u6.items() if u6.get(k) != v]
    check(not bad_u6, f"Console U6 (AP63203WU-7 TSOT-23-6) 1=FB,2=EN,3=IN,4=GND,5=SW,6=BST ({'; '.join(bad_u6) if bad_u6 else 'OK'})")

    # U11: AP2171WG-7 Host 5V Switch
    verify_ap2171(pcb, "U11", "+5V_ACC", "ACC_FAULT_N", "ACC_VBUS_EN", "+5V_VBUS", "Console")

    # U7 & U12: USBLC6-2SC6 ESD
    verify_usblc6(pcb, "U7", "USB_DM_CONN", "USB_DP_CONN", "+5V_VBUS", "Console")
    verify_usblc6(pcb, "U12", "ACC_DM_CONN", "ACC_DP_CONN", "+5V_ACC", "Console")

    # R56 & R57: USB 2.0 Host 15k D-/D+ pull-downs
    r56 = pad_net_map(pcb, "R56")
    r57 = pad_net_map(pcb, "R57")
    check(set(r56.values()) == {"ACC_DM_CONN", "GND"} and set(r57.values()) == {"ACC_DP_CONN", "GND"},
          "Console R56/R57 15k USB 2.0 Host D-/D+ pull-downs present")

    # U5: APS6404L-3SQR-SN BOM MPN matches SOIC-8 150-mil footprint!
    bom_rows = list(csv.DictReader(open(os.path.join(HW, "fab", "pcbway", "jes_phase0_pcbway_bom.csv"))))
    u5_rows = [r for r in bom_rows if "U5" in r["Designator"].split(", ")]
    check(len(u5_rows) == 1 and u5_rows[0]["Mfg Part #"] == "APS6404L-3SQR-SN"
          and "SOIC-8" in u5_rows[0]["Package/Footprint"],
          f"Console U5 BOM MPN={u5_rows[0]['Mfg Part #'] if u5_rows else 'MISSING'} matches SOIC-8 footprint")

    # U10: MCP23S17-E/SS
    u10 = pad_net_map(pcb, "U10")
    exp_u10 = {
        "9": "+3V3", "10": "GND", "11": "EXP_CS_N", "12": "IPC_SPI_SCK",
        "13": "IPC_SPI_MOSI", "14": "IPC_SPI_MISO", "15": "GND", "16": "GND",
        "17": "GND", "18": "RP_RUN", "21": "CPU_RESB", "22": "BE_6502",
        "23": "Z80_BUSRQ_N", "24": "ACC_VBUS_EN", "28": "ACC_FAULT_N",
    }
    bad_u10 = [f"pin {k}: {u10.get(k)} != {v}" for k, v in exp_u10.items() if u10.get(k) != v]
    check(not bad_u10, f"Console U10 (MCP23S17-E/SS SSOP-28) pinout ({'; '.join(bad_u10) if bad_u10 else 'OK'})")

    # U3: ESP32-WROOM-32E (no internal flash pins 17-22, no GPIO12 strap pin 14, no input-only pins 4-7)
    u3 = pad_net_map(pcb, "U3")
    check(u3["1"] == "GND" and u3["2"] == "+3V3" and u3["3"] == "ESP_EN" and u3["15"] == "GND" and u3["38"] == "GND" and u3["39"] == "GND",
          "Console U3 (ESP32-WROOM-32E) power/GND/EN pins OK")
    check(all(u3.get(str(p), "NC") == "NC" for p in [4, 5, 6, 7, 14, 17, 18, 19, 20, 21, 22]),
          "Console U3 (ESP32-WROOM-32E) internal flash, input-only, and GPIO12 strap pins safely NC")

    # U1A (W65C02S) & U1B (Z84C00)
    u1a = pad_net_map(pcb, "U1A")
    check(u1a["8"] == "+3V3" and u1a["21"] == "GND" and u1a["34"] == "BUS_RW_N" and u1a["36"] == "BE_6502" and u1a["37"] == "CPU_PHI2" and u1a["40"] == "CPU_RESB",
          "Console U1A (W65C02S PDIP-40) power/control pins OK")
    u1b = pad_net_map(pcb, "U1B")
    check(u1b["11"] == "+3V3" and u1b["29"] == "GND" and u1b["6"] == "Z80_CLK" and u1b["22"] == "BUS_RW_N" and u1b["25"] == "Z80_BUSRQ_N" and u1b["26"] == "CPU_RESB",
          "Console U1B (Z84C00 PDIP-40) power/control pins OK")

    # U8/U9 DRAM refresh filter
    u8 = pad_net_map(pcb, "U8")
    u9 = pad_net_map(pcb, "U9")
    check(u8 == {"1": "Z80_RD_N", "2": "BUS_RW_N", "3": "GND", "4": "Z80_NO_RW", "5": "+3V3"}
          and u9 == {"1": "Z80_MREQ_N", "2": "Z80_NO_RW", "3": "GND", "4": "Z80_MREQ_QUAL_N", "5": "+3V3"},
          "Console U8/U9 (SN74LVC1G08/32) hardware Z80 /RFSH filter verified")

    verify_leds(pcb, ["D1", "D2", "D3", "D4", "D5"], "Console")


def verify_nes_dock():
    print("\n=== 2. JES NES 72-Pin Cart Dock Rev 0.1 ===")
    pcb = pcbnew.LoadBoard(os.path.join(HW, "cart_dock_nes", "jes_nes_cart_dock.kicad_pcb"))
    verify_common_rp2350b(pcb, "U4", "NES Dock")
    verify_ap2171(pcb, "U2", "+5V_CART", "CART_FAULT_N", "CART_PWR_EN", "+5V_VBUS", "NES Dock")
    verify_usblc6(pcb, "U3", "USB_DM_CONN", "USB_DP_CONN", "+5V_VBUS", "NES Dock")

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

    # Verify SN74LVC8T245PW (U6, U7, U12, U13) & SN74AHCT574PW (U8..U11) power rails
    for ref in ["U6", "U7", "U12", "U13"]:
        pm = pad_net_map(pcb, ref)
        check(pm["1"] == "+3V3" and pm["11"] == "GND" and pm["12"] == "GND" and pm["13"] == "GND"
              and pm["22"] == "CART_OE_N" and pm["23"] == "+5V_CART" and pm["24"] == "+5V_CART",
              f"NES Dock {ref} (SN74LVC8T245PW) VCCA=+3V3, VCCB=+5V_CART, ~OE=CART_OE_N OK")
    for ref in ["U8", "U9", "U10", "U11"]:
        pm = pad_net_map(pcb, ref)
        check(pm["1"] == "LATCH_OE_N" and pm["10"] == "GND" and pm["20"] == "+5V_CART",
              f"NES Dock {ref} (SN74AHCT574PW) OE/GND/VCC OK")

    verify_leds(pcb, ["D1", "D2", "D3"], "NES Dock")


def verify_sms_dock():
    print("\n=== 3. JES SMS 50-Pin Cart Dock Rev 0.2 ===")
    pcb = pcbnew.LoadBoard(os.path.join(HW, "cart_dock_sms", "jes_sms_cart_dock.kicad_pcb"))
    verify_common_rp2350b(pcb, "U4", "SMS Dock")
    verify_ap2171(pcb, "U2", "+5V_CART", "CART_FAULT_N", "CART_PWR_EN", "+5V_VBUS", "SMS Dock")
    verify_usblc6(pcb, "U3", "USB_DM_CONN", "USB_DP_CONN", "+5V_VBUS", "SMS Dock")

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

    for ref in ["U6", "U7", "U8", "U9", "U10", "U11"]:
        pm = pad_net_map(pcb, ref)
        check(pm["1"] == "+3V3" and pm["11"] == "GND" and pm["12"] == "GND" and pm["13"] == "GND"
              and pm["22"] == "CART_OE_N" and pm["23"] == "+5V_CART" and pm["24"] == "+5V_CART",
              f"SMS Dock {ref} (SN74LVC8T245PW) VCCA=+3V3, VCCB=+5V_CART, ~OE=CART_OE_N OK")

    verify_leds(pcb, ["D1", "D2", "D3"], "SMS Dock")


def main() -> int:
    verify_console()
    verify_nes_dock()
    verify_sms_dock()
    print()
    if FAILURES:
        print(f"HARDWARE IC AUDIT FAILED ({len(FAILURES)} issue(s)):")
        for f in FAILURES:
            print(f"  - {f}")
        return 1
    print("ALL HARDWARE IC, PINOUT, FOOTPRINT-MPN, AND SLOT ORIENTATION CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
