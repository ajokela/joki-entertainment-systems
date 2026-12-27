# JES Modular USB-C Cartridge Reader Docks — Hardware Specification (NES Rev 0.6 / SMS Rev 0.6)

## 1. Overview
Two modular, single-sided SMD desktop **USB-C Cartridge Reader Docks** designed to plug directly into the **Joki Entertainment System (JES Rev 0.9)** `J_ACC` USB-C Host Accessories Port — **or** into any macOS/Linux/Windows computer as a standalone USB-C cartridge dumper and battery-save (`.sav`) manager:

1. **JES NES Cartridge Reader Dock (`hardware/cart_dock_nes/`)** — `124 × 68 mm`, 4-layer PCB with a vertical top-loading **72-pin `2.50 mm`-pitch** NES cartridge slot.
2. **JES SMS Cartridge Reader Dock (`hardware/cart_dock_sms/`)** — `110 × 66 mm`, 4-layer PCB with a vertical top-loading **50-pin `2.54 mm`-pitch** US/EU Sega Master System cartridge slot.

Both docks share the same **Raspberry Pi `RP2350B` (QFN-80, 48 GPIO)** controller, `W25Q128JVSIQ` 16 MB QSPI flash, `GCT USB4105` USB-C receptacle, `USBLC6-2SC6` ESD protection, `AP2112K-3.3` 600 mA LDO, `AP2171WG-7` current-limited 5 V 1 A cartridge power switch, and **`TI SN74LXC8T245PW`** dual-supply level shifters for maximum PCBWay BOM part reuse.

---

## 2. Shared Electrical Architecture & Vintage Cartridge Safety

### 2.1 Dual-Host USB-C Operation (JES `J_ACC` + Mac/PC)
- **Connector:** `J_USB` (`GCT USB4105-GF-A`, 16-pin USB 2.0 Type-C) with `5.1 kΩ` `Rd` pull-downs on `CC1`/`CC2`, `USBLC6-2SC6` ESD clamping (with its own 100 nF, `C39`), and `27 Ω` series resistors into `RP2350B` native USB (`USB_DP`/`USB_DM`).
- **Surge filter:** `R23` 0.2 Ω (`WSL1206R2000FEA`) in series with a 47 µF capacitor (`GRM31CR61A476KE15L`, `C34` on the NES dock, `C33` on the SMS dock) sits right behind the connector. Without it, plugging in a cable that is already live can push the 5 V rail to 10.8 V; with it the simulated peak is at most 6.4 V with ordinary cables (the chips stand 6.5 V). An unusually long and thick USB-A cable could still go past 6.5 V, and so could a ±20 % capacitor in this place.
- **Dual Firmware Personality:**
  - **JES `J_ACC` Mode:** Enumerates as a full-speed USB serial (CDC) device, the **JES Cart Bridge**. Inserting a cartridge and pressing `READ / EJECT` (or auto-detecting on power-up) reads mapper metadata, PRG/CHR ROMs, and battery-backed SRAM into JES in about 1 second for a 40 KB game and about 5 seconds for 256 KB, then writes back updated `.sav` data on exit.
  - **Mac / PC Mode:** Appears as the same USB serial (CDC) device. `tools/jes_cart_tool.py` uses it for backing up `.nes` / `.sms` ROMs and archiving/restoring `.sav` saves on desktop hosts.

### 2.2 Battery-Save & Hot-Swap Protection (`+5V_CART` Power Sequencing)
Vintage 5 V NMOS/CMOS ROMs, mapper ASICs (MMC1, MMC3, MMC5, VRC, Sega 315-5235), and CR2032-backed SRAMs must run at a clean **`+5.0 V`** when active — never under-volted at 3.3 V — and must be completely isolated before insertion or removal:
1. **Switched Current-Limited `+5V_CART` Rail (`U2`, `AP2171WG-7`):** Gates `+5V_VBUS` → `+5V_CART` with soft-start, `1.0 A` current limiting, reverse-current blocking, and active-low `CART_FAULT_N` (`~FLG`) feedback to `RP2350B`. External `10 kΩ` pull-down on `CART_PWR_EN` keeps the slot **unpowered (`0 V`)** on boot and during idle/eject. `U2` leaves its output floating when it is off, so a `1 kΩ` resistor to `GND` (`R21` on the NES dock, `R22` on the SMS dock, Yageo `RC0603FR-071KL`) drains the rail's 45 µF to below `0.5 V` in about 0.1 s (0.13 s at worst).
2. **True `Ioff` Level Translation (`SN74LXC8T245PW`):** Dual-supply (`VCCA = +3.3 V`, `VCCB = +5V_CART`) with hardware `Ioff` partial-power-down isolation. `CART_OE_N` has an external `10 kΩ` pull-up to `+3.3 V`, holding every cartridge bus pin strictly **High-Z** on reset or power loss. Every line that drives the cartridge has a `68 Ω` series resistor within 4.5 mm of its driver (`YC164-JR-0768RL` arrays, `RN4`..`RN17` on the NES dock, `RN1`..`RN9` on the SMS dock). With the strongest drivers TI allows and 5.46 V on the slot, the simulated lines reach 11.5 V without resistors, 7.4 V with `47 Ω` and 6.5 V with `68 Ω`; old chips stand 7 V. On the chip side of the resistor the net name ends in `_R`. The lines the cartridge drives have pull-ups to `+5V_CART`: an old mask ROM only promises 2.4 V for a "1" (Sharp `LH53259`), and the 5 V side of an `SN74LXC8T245PW` may ask for up to 2.7 V at 4.5 V and 3.3 V at 5.5 V. `4.7 kΩ` arrays (`YC164-JR-074K7L`: `RN18`..`RN21` on the NES dock, `RN10` and `RN11` on the SMS dock) lift all data lines past that. They go off together with the cartridge, so they cannot feed it. NES Rev 0.4 and SMS Rev 0.5 do not have them.
3. **Glitch-Free Save Shutdown:** Firmware parks `/ROMSEL`, `/CE`, `/WR`, and `M2` in safe inactive levels (and holds the SMS `/RESET` low), disables `AP2171WG-7`, and keeps driving those levels for 150 ms while the `1 kΩ` resistor empties `+5V_CART`. Only then does it disable the buffers with `CART_OE_N`, so battery-backed SRAMs never experience spurious write strobes. At power-on the buffers are switched on with the same idle levels before `AP2171WG-7` is enabled, so their outputs rise together with `+5V_CART`. Firmware checks `CART_FAULT_N` 20 ms later, because `AP2171WG-7` can take 15 ms to report an overload, and once more 20 ms after the bus has started.
4. **Front-Panel Status & Controls:**
   - `D1` (Green `PWR`): `+3V3` USB power present
   - `D2` (Blue `CART`): Cartridge powered / reading / synced
   - `D3` (Red `FAULT`): Overcurrent or bad-contact fault (`AP2171WG-7` `~FLG`)
   - `SW1` (`BOOTSEL`, rear): RP2350B USB UF2 firmware flashing
   - `SW2` (`READ / EJECT`, front): Safe cartridge power-on/read or power-down/eject toggle

---

## 3. Dock 1: JES NES 72-Pin USB-C Cartridge Reader (`hardware/cart_dock_nes/`)

### 3.1 Board Envelope & Mechanical Slot
- **Dimensions:** `124.0 × 68.0 mm`, 4-layer FR-4 (`1.6 mm`, `F.Cu / In1.Cu GND / In2.Cu +3V3 / B.Cu`), `3.0 mm` rounded corners, 4 × M3 corner mounting holes.
- **Cartridge Slot (`J_NES`, DNP / User Hand-Solder):** Vertical top-loading **72-pin `2.50 mm` pitch** (`2 × 36` pins, `5.00 mm` row spacing, `1.00 mm` PTH drill / `1.65 mm` pad). The BOM lists Xunbeifang `GNI06700`.
  - **CRITICAL:** Authentic NES pitch is **`2.50 mm`**, not `2.54 mm`.
  - **Front Label Orientation (facing user / bottom edge):** Bottom row = Pins `1` (right, `GND`) → `36` (left, `+5V_CART`); Top row (cart back) = Pins `37` (right, `CLK`) → `72` (left, `GND`).
- **Room for the cartridge's rim:** the cartridge's own board ends 5.8 to 6.6 mm inside the plastic, so the plastic has to reach down almost to the dock's board. The case floor is open around the slot (`108.0 × 18.6 mm`), and a ledge at each end stops the rim `0.95 mm` above the board. Only resistors and resistor packs (`0.7 mm`) may stand under the rim. That is why Rev 0.6 has `SW2`, `Q1`, `R20` and `C20` outside it. `make test` checks both (`hardware/verify_all_ics.py`, `enclosures/verify_cartridge_fit.py`). The 5.8 to 6.6 mm are read off photos, and no cartridge has been tried yet.

### 3.2 Independent PRG + CHR Bus Architecture (Zero Mapper Contention)
To guarantee 100% compatibility with **MMC2, MMC3 (scanline `CHR_A12` IRQ), MMC5, Sunsoft, Konami VRC, and Namco 163** cartridges without ever shorting `PRG_A` and `CHR_A` together:
- **4 × `SN74LV8T574PW` (TSSOP-20, 5 V octal edge-triggered latches with 3.3 V-compatible `VIH = 2.0 V` TTL inputs):** TI specifies them from 1.65 V to 5.5 V. Behind a console whose own supply has sagged to 4.75 V they can get as little as 4.36 V. That is fine for them, but it was too low for the `SN74AHCT574PW` used before, which has the same pins and needs 4.5 V. The old chips inside a cartridge were made for about 5 V too, so a supply and a cable that hold 5 V are still the better choice.
  - `U8`: `CHR_A0..A7` (`LCLK_CHR_L`)
  - `U9`: `CHR_A8..A13`, `CHR_/A13` (Pin 58), `CIC_RST` (Pin 70) (`LCLK_CHR_H`)
  - `U10`: `PRG_A0..A7` (`LCLK_PRG_L`)
  - `U11`: `PRG_A8..A14`, `CIC_TO_PAK` (Pin 34) (`LCLK_PRG_H`)
  - Shared `LATCH_OE_N` is pulled up to `+5V_CART` (`10 kΩ`) and driven by `U6` (`SN74LXC8T245PW`), guaranteeing `0 µA` back-powering when `+5V_CART = 0 V` and High-Z startup until initialized.
- **4 × `SN74LXC8T245PW` (TSSOP-24, `Ioff` dual-supply level shifters):**
  - `U7`: Bidirectional `CHR_D0..D7` (`DIR = CHR_DIR`), `4.7 kΩ` pull-ups `RN18`, `RN19`
  - `U12`: Bidirectional `PRG_D0..D7` (`DIR = PRG_DIR`), `4.7 kΩ` pull-ups `RN21`, `RN20`
  - `U6` (A→B, 3.3V→5V): Fast direct strobes/clocks — `CHR_/RD`, `CHR_/WR`, `CIC_CLK`, `LATCH_OE_N`, `PRG_/CE` (`/ROMSEL`), `PRG_RW`, `M2` (`1.79 MHz`), `NES_CLK` (`21.48 MHz`)
  - `U13` (B→A, 5V→3.3V): Sense inputs — `CART_/IRQ` (Pin 15, `4.7 kΩ` PU to `+5V_CART`), `CIRAM_A10` (Pin 22, `4.7 kΩ` PU `R24`, mirroring auto-detect), `CIRAM_/CE` (Pin 57, `4.7 kΩ` PU `R25`, 4-screen detect), `CIC_TO_MB` (Pin 35, `47 kΩ` PD, then `1 kΩ` `R22` in series to `U13` because some unlicensed cartridges send -5 V pulses on this pin; it has no pull-up, so an old lockout chip's "1" may be too low for `U13`. The firmware does not read it).

### 3.3 NES Dock `RP2350B` GPIO Allocation (48 / 48 GPIOs, PIO Byte-Aligned)
| GPIOs | Bus / Signal | Direction | Connected IC |
| :--- | :--- | :--- | :--- |
| `GPIO0..7` | `CHR_D0..7` | Bidir (PIO byte) | `U7` (`SN74LXC8T245PW`) |
| `GPIO8..15` | `LBUS0..7` | Out (PIO byte) | `U8..U11` (`SN74LV8T574PW` D0..7) |
| `GPIO16..23` | `CHR_RD_N, CHR_WR_N, CIC_CLK, LATCH_OE_N_3V, PRG_CE_N, PRG_RW, M2, NES_CLK` | Out (PIO byte) | `U6` (`SN74LXC8T245PW`) |
| `GPIO24..27` | `LCLK_CHR_L, LCLK_CHR_H, LCLK_PRG_L, LCLK_PRG_H` | Out | `U8..U11` `CLK` |
| `GPIO28..29` | `CHR_DIR, PRG_DIR` | Out | `U7`, `U12` `DIR` |
| `GPIO30` | `CART_OE_N` (`10 kΩ` PU to `+3V3`) | Out | `U6, U7, U12, U13` `~OE` |
| `GPIO31..32` | `CART_PWR_EN` (`10 kΩ` PD), `CART_FAULT_N` (`10 kΩ` PU) | Out / In | `U2` (`AP2171WG-7`) |
| `GPIO33..36` | `CART_IRQ_N, CIRAM_A10, CIRAM_CE_N, CIC_TO_MB` | In | `U13` (`SN74LXC8T245PW`) |
| `GPIO37..39` | `BTN_ACTION_N, LED_ACT_DRV, LED_ERR_DRV` | In / Out | `SW2`, `D2`, `D3` |
| `GPIO40..47` | `PRG_D0..7` | Bidir (PIO byte) | `U12` (`SN74LXC8T245PW`) |

---

## 4. Dock 2: JES SMS 50-Pin USB-C Cartridge Reader (`hardware/cart_dock_sms/`)

### 4.1 Board Envelope & Mechanical Slot
- **Dimensions:** `110.0 × 66.0 mm`, 4-layer FR-4 (`1.6 mm`, `F.Cu / In1.Cu GND / In2.Cu +3V3 / B.Cu`), `3.0 mm` rounded corners, 4 × M3 corner mounting holes.
- **Cartridge Slot (`J_SMS`, DNP / User Hand-Solder):** Vertical top-loading **50-pin `2.54 mm` (`0.100"`) pitch** (`2 × 25` pins, `5.08 mm` (`0.200"`) row spacing, `1.00 mm` PTH drill / `1.65 mm` pad — **Sullins `EBC25DCWN`**, `.610"` insulator height, `3.18 mm` dip-solder tail, `Ø 0.76 mm` min hole; `86 mm` component-free keepout corridor accommodates flush and flanged variants).
  - **Front Label Orientation (facing user / bottom edge):** Bottom row = Even pins `2` (right, `/WR`) → `50` (left, `/NMI`); Top row (cart back) = Odd pins `1` (right, `+5V_CART`) → `49` (left, `/MC-F`).

### 4.2 Direct 1-to-1 Zero-Latch Bus Architecture
All 40 active SMS cartridge signals map directly to `RP2350B` through **6 identical `SN74LXC8T245PW`** level shifters with full `Ioff` partial-power-down isolation:
- `U6` (B→A, 5V→3.3V): `SMS_CONT` (Pin 34), `SMS_WAIT_N` (Pin 41), `SMS_INT_N` (Pin 42), `SMS_NMI_N` (Pin 50) — each with a `10 kΩ` pull-up to `+5V_CART` so open-drain / unconnected cartridge lines never float.
- `U7` (A→B, 3.3V→5V): `SMS_CLK` (Pin 47, `3.58 MHz`), `SMS_IORQ_N` (Pin 38), `SMS_M1_N` (Pin 37), `SMS_RFSH_N` (Pin 39).
- `U8` (A→B, 3.3V→5V): `SMS_A0..A7` (Pins 25–32).
- `U9` (Bidir, `DIR = SMS_DIR`): `SMS_D0..D7` (Pins 24, 23, 22, 18, 17, 16, 15, 14), `4.7 kΩ` pull-ups `RN11`, `RN10`.
- `U10` (A→B, 3.3V→5V): `SMS_A8..A15` (Pins 8, 9, 12, 10, 33, 7, 6, 36).
- `U11` (A→B, 3.3V→5V): `SMS_WR_N` (Pin 2), `SMS_RD_N` (Pin 4), `SMS_MREQ_N` (Pin 3), `SMS_CE_N` (Pin 13), `SMS_M07_N` (Pin 11), `SMS_M8B_N` (Pin 5), `SMS_MCF_N` (Pin 49), `SMS_RST_N` (Pin 46).

### 4.3 SMS Dock `RP2350B` GPIO Allocation (47 / 48 GPIOs, PIO Byte-Aligned)
| GPIOs | Bus / Signal | Direction | Connected IC |
| :--- | :--- | :--- | :--- |
| `GPIO0..3` | `SMS_CONT, SMS_WAIT_N, SMS_INT_N, SMS_NMI_N` | In | `U6` (`SN74LXC8T245PW`) |
| `GPIO4..7` | `SMS_CLK, SMS_IORQ_N, SMS_M1_N, SMS_RFSH_N` | Out | `U7` (`SN74LXC8T245PW`) |
| `GPIO8..15` | `SMS_A0..A7` | Out (PIO byte) | `U8` (`SN74LXC8T245PW`) |
| `GPIO16..23` | `SMS_D0..D7` | Bidir (PIO byte) | `U9` (`SN74LXC8T245PW`) |
| `GPIO24..25` | `SMS_DIR, CART_OE_N` (`10 kΩ` PU to `+3V3`) | Out | `U9 DIR` / `U6..U11 ~OE` |
| `GPIO26..27` | `CART_PWR_EN` (`10 kΩ` PD), `CART_FAULT_N` (`10 kΩ` PU) | Out / In | `U2` (`AP2171WG-7`) |
| `GPIO28..30` | `BTN_ACTION_N, LED_ACT_DRV, LED_ERR_DRV` | In / Out | `SW2`, `D2`, `D3` |
| `GPIO32..39` | `SMS_A8..A15` | Out (PIO byte) | `U10` (`SN74LXC8T245PW`) |
| `GPIO40..47` | `SMS_WR_N, SMS_RD_N, SMS_MREQ_N, SMS_CE_N, SMS_M07_N, SMS_M8B_N, SMS_MCF_N, SMS_RST_N` | Out (PIO byte) | `U11` (`SN74LXC8T245PW`) |

---

## 5. PCBWay Turnkey Assembly & Post-Fab Soldering
- **PCBWay SMT Assembly:** 100% single-sided **Top-Side SMD only** (`0` bottom-side components) on 4-layer `1.6 mm` FR-4 (ENIG, green soldermask, like JES Rev 0.9). Each board has three bare copper fiducial marks (`FID1..FID3`) for the assembly machine.
- **Post-Fab Hand-Soldering:** Exactly **1 required through-hole component per board** — the vertical card-edge cartridge slot (`J_NES` 72-pin `2.50 mm` or `J_SMS` 50-pin `2.54 mm`). The 1×3 `2.54 mm` debug header `J_SWD` (Harwin `M20-9990346`; Pin 1 `SWCLK`, Pin 2 `GND`, Pin 3 `SWDIO`) is optional (`DNP`).
