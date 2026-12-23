# Joki Entertainment Systems (JES) — Phase 0 Dual-CPU Specification

**Status:** Rev 0.6 — Red-Team verified & PCBWay-ready (`W65C02S` + `Z84C00` + `J_ACC` Host + `MCP23S17` Port B `Z80_RESB`/`~BUSACK`/`~M1`/`CC` cold-socket sense + `AP2331SA-7` HDMI switch + `TPD4E05U06` ESD). Hardware has not yet been fabricated or powered.  
**Authoritative sources:** where this document and the generated board disagree, `hardware/build_jes_phase0_pcb.py`, the PCBWay BOM, and `firmware/rp2350_console/include/jes_board_rev04.h` win; `make test` runs `hardware/verify_all_ics.py` to cross-check all three.  
**Target Hardware:** JES Phase 0 Single-Board Development Console (`136 × 86 mm`, 4-Layer)  
**Assembly Model:** PCBWay Turnkey SMT Pick-and-Place (all SMD ICs, memory, logic, power, USB-C Host & HDMI connectors) + User Hand-Soldered Twin Through-Hole CPUs (`U1A: W65C02S` & `U1B: Z84C00`, DIP-40)

---

## 1. System Overview & Design Goals

The **Joki Entertainment System (JES)** is a dual-processor 8-bit video game console built around **two iconic, real through-hole 8-bit microprocessors sharing a pure 3.3 V bus**—a **WDC `W65C02S`** and a **Zilog CMOS `Z84C00` (Z80)**—paired with a C-programmable `RP2350B` media/bus companion SoC and an `ESP32-WROOM-32E` wireless controller co-processor:

1. **Twin Real 8-Bit Silicon Bays (`W65C02S` + `Z80`):** Two side-by-side DIP-40 sockets sit on a shared 3.3 V address (`A0..A15`) and data (`D0..D7`) bus arbitrated in hardware by `RP2350B` via `6502 BE` and `Z80 ~BUSREQ` (zero 5 V↔3.3 V level-shifters). Because both CMOS CPUs support static `0 Hz` clock halting, `RP2350B` can run:
   * **Mode 0 — `65C02` Solo:** Strict **1.789773 MHz** NES compatibility (`.nes`) or **3.579545 MHz** 9-bit JES Native games (`.jes`).
   * **Mode 1 — `Z80` Solo (`.jez` & Sega Master System `.sms`):** Pure **4.000 MHz** native Z80 9-bit games (`.jez`) using Z80 block-I/O (`OTIR`/`LDIR`), OR authentic **3.579545 MHz** **Sega Master System (`.sms`)** compatibility (`315-5124` Mode 4 VDP, `SN76489` 4-channel PSG, Sega Mapper `$FFFC–$FFFF`, and Pause `/NMI`).
   * **Mode 2 — Asymmetric Dual-CPU (`65C02 + Z80` Co-Op):** Both processors execute every scanline via static-CMOS time-division multiplexing—`W65C02S` runs main game logic & 9-bit JPU video at **3.58 MHz** while `Z84C00` runs real Z80 audio synth / physics coprocessor code at **4.00 MHz**, exchanging data through **8 KB Shared WRAM** and an **8-byte Hardware Mailbox (`$4138–$413F`)**.
2. **NES & Sega Master System Backward Compatibility:** Boots unmodified `.nes` ROMs (Mappers `0, 1, 2, 3, 4, 7`) on `W65C02S` (`1.79 MHz`) and unmodified `.sms` ROMs (`TMR SEGA` / Sega Mapper) on `Z84C00` (`3.58 MHz`) from microSD or via an external Smart Cartridge Reader Dock on `J_ACC`.
3. **JES Native 9-Bit Color & 11-Channel Audio:** Exposes **9-bit `RGB333` color (512 master colors, 256 simultaneous on-screen colors, 4bpp tiles, dual `64×64` parallax tilemaps, 128 sprites / 32 per scanline)**, hardware VRAM/OAM/Palette DMA, and **6 stereo wavetable/PCM audio channels** mixed alongside the 5-channel 2A03 APU (plus `SN76489` PSG in SMS mode).
4. **HDMI Video & Digital Audio:** Single HDMI Type-A connection carrying **640×480p60 CEA-861 video** (2× integer-scaled 256×240) and **48 kHz 16-bit stereo LPCM audio** via `RP2350B` `HSTX` hardware TMDS + TERC4 Data Island DMA.
5. **Bluetooth Wireless Controllers, microSD Media & USB-C Host Accessories Bus (`J_ACC`):**
   * Onboard **`ESP32-WROOM-32E`** running **Bluepad32** supports both **Bluetooth Classic (BR/EDR)** and **BLE** controllers for up to 4 players and manages the microSD slot (`.nes` / `.sms` / `.jes` / `.jez`).
   * Dedicated **USB 2.0 Host Accessories Type-C Port (`J_ACC`)** driven by `RP2350B` **`PIO-USB`** (`GPIO20/21`) with an **`AP2171WG-7`** current-limited 5 V host power switch (`1 A` limit + hardware `/FAULT` sensing via `U10: MCP23S17`) supports wired USB-C gamepads, arcade sticks, USB keyboards (Z80 CP/M / BASIC), original NES/SMS controller adapters, and a **Smart NES (72-pin) / SMS (50-pin) Cartridge Reader Dock**.

```
     +-----------------------------------+   +-----------------------------------+
     |  U1A: WDC W65C02S6TPG-14 (DIP-40) |   | U1B: Zilog Z84C0010PEG Z80(DIP-40)|
     |   [Socketed, 3.3V Static CMOS]    |   |   [Socketed, 3.3V Static CMOS]    |
     |  1.79 MHz (NES) / 3.58 MHz (JES)  |   |   4.00 MHz (Z80 Solo / Dual Co-Op)|
     +-----------------+-----------------+   +-----------------+-----------------+
                       |  BE_6502, PHI2                        | ~BUSREQ, CLK_Z80,
                       |  SYNC                                 | ~MREQ_QUAL, ~IORQ
                       +-------------------+-------------------+
                                           |
                         Shared 3.3V Bus: A0-A15 (16), D0-D7 (8),
                          BUS_RW_N (RWB/~WR), ~RES, ~NMI, ~IRQ
                                           |
+--------------------+     SPI1 (24 MHz)   v                    HSTX (8 pins)
| U3: ESP32-WROOM-32E|<----------------->+--------------------+   270R Series   +-------------+
|  - Bluepad32 BT/BLE|                   |   U2: RP2350B      |================>| HDMI Type-A |
|  - microSD (SPI)   |                   |   (QFN-80, 252MHz) |  480p60 Video   | Video+Audio |
|  - Wi-Fi Dev Push  |                   |  Core 0: Dual Bus  |  + 48kHz LPCM   +-------------+
+---------+----------+                   |  Core 1: JPU+JAPU  |
          |                              +----+----------+----+
          v                                   |          |
   +--------------+                  QSPI CS0 |          | QSPI CS1 (GPIO8)
   | microSD Slot |                           v          v
   | .nes/.jes/   |                    +----------+  +----------+
   |     .jez     |                    | 16MB NOR |  | 8MB QSPI |
   +--------------+                    |  Flash   |  |  PSRAM   |
                                       | (SOIC-8) |  | (SOIC-8) |
                                       +----------+  +----------+
```

---

## 2. Electrical Domains, Shared-Bus Arbitration & Clock Plan

### 2.1 Voltage Rails
* **`+5V_VBUS`:** Supplied via USB-C receptacle (`J_USB`, 5.1 kΩ `CC1`/`CC2` Rd resistors for USB-C 5 V @ up to 1.5–3 A). Feeds the 3.3 V synchronous buck converter (`U6`, `AP63203WU-7`, 2 A) and provides polyfuse-protected `+5V_HDMI` (100 mA PTC) to HDMI Pin 18.
* **`+3V3` (Main Logic Rail):** Powers `W65C02S` (`VDD`), `Z84C00` (`VCC`), `SN74LVC1G08`/`1G32` refresh-qualifier gates, `RP2350B` (`IOVDD`, `QSPI_IOVDD`, `ADC_AVDD`, `USB_OTP_VDD`, `VREG_VIN`, `VREG_AVDD`), `W25Q128JV` Flash, `APS6404L-3SQR` 3.3 V PSRAM, `ESP32-WROOM-32E`, and microSD card. **All inter-chip digital signals operate natively at 3.3 V CMOS.**
* **`+1V1` (`RP2350B` Core `DVDD`):** Generated by `RP2350B`'s internal switched-mode regulator (`VREG_LX` Pin 63 → 3.3 µH shielded inductor → `DVDD` Pins 10, 32, 51 & `VREG_FB` Pin 65).

### 2.2 Contention-Free Hardware Bus Arbitration & Z80 Refresh Qualification
* **Safe Power-On Tri-State Defaults:**
  * `BE_6502` (`U1A` Pin 36) has a **`10 kΩ` pull-down to `GND`**, keeping `W65C02S` `A0..A15`, `D0..D7`, and `RWB` (Pin 34) tri-stated at power-on until `RP2350B` asserts `BE_6502 = 1`.
  * `Z80_BUSRQ_N` (`U1B` Pin 25 `~BUSREQ`) has a **`10 kΩ` pull-down to `GND`**. During boot reset, `RP2350B` pulses `CLK_Z80` while `Z80_BUSRQ_N = 0`, causing `Z84C00` to tri-state `A0..A15`, `D0..D7`, `~MREQ`, `~IORQ`, `~RD`, and `~WR`.
* **Unified `BUS_RW_N` Polarity (`GPIO10`):**
  * Connects `W65C02S` Pin 34 (`RWB`) and `Z84C00` Pin 22 (`~WR`) with a **`10 kΩ` pull-up to `+3V3`**. Both pins hardware-tri-state when their respective CPU yields the bus, and both share identical semantics: **`1` = Read / Idle, `0` = Write**.
* **Hardware Z80 DRAM-Refresh Filter (`U8: SN74LVC1G08` + `U9: SN74LVC1G32`):**
  * During `M1` T3/T4, the Z80 asserts `~MREQ = 0` and `~RFSH = 0` while both `~RD = 1` and `~WR = 1`.
  * `U8` (`74LVC1G08` AND) computes `Z80_NO_RW = Z80_RD_N & BUS_RW_N` (`0` whenever `~RD=0` or `~WR=0`; `1` during T3/T4 refresh).
  * `U9` (`74LVC1G32` OR) computes `Z80_MREQ_QUAL_N = Z80_MREQ_N | Z80_NO_RW` → `RP2350B` `GPIO30`. Refresh cycles remain `1` (inactive), eliminating false memory reads in hardware while using only a single `RP2350B` GPIO.

### 2.3 Master Clock Architecture
* **Crystal (`Y1`):** Abracon `ABM8-272-T3` `12.000 MHz` 10 pF SMD 3225 crystal (Raspberry Pi's recommended part) on `RP2350B` `XIN`/`XOUT` (Pins 30/31) with 15 pF load capacitors and a 1 kΩ `XOUT` series resistor.
* **`RP2350B` System PLL (`clk_sys`):** **`252.000 MHz`** (`12 MHz × 42 / 2`).
  * **HDMI Pixel & TMDS Bit Clock (`clk_hstx`):** `126.000 MHz` DDR = **`252.000 Mbps/lane`** (`25.200 MHz` CEA-861 `640×480 @ 59.94 Hz`).
  * **NES `65C02` Clock (`PHI2`):** `1.789773 MHz` (`252 MHz / 140.8000`).
  * **JES Native `65C02` Clock (`PHI2`):** `3.579545 MHz` (`252 MHz / 70.4000`).
  * **Z80 Clock (`CLK_Z80`):** `4.000000 MHz` (`252 MHz / 63` exact integer divide; burst-capable to `6.000 MHz` = `252 MHz / 42` during Dual-CPU time-slicing).
  * **HDMI Audio Sample Clock:** `48.000 kHz` stereo 16-bit LPCM (`N = 6144`, `CTS = 25200`).

---

## 3. Authoritative Pinout & Netlist Specification

All physical pin numbers below are cross-checked against **KiCad 10.0.5** (`CPU:W65C02SxP`, `CPU:Z84C00xxP`, `74xGxx:74LVC1G08`/`1G32`, `MCU_RaspberryPi:RP2350B`, `RF_Module:ESP32-WROOM-32E`).

### 3.1 `U1A`: WDC `W65C02S6TPG-14` (PDIP-40 — Marked `DNP` for Hand-Soldering)

> **Critical `W65C02S` Design Rules:**
> * **Pin 1 (`VPB`):** Active-low Vector Pull **output** (**never tie Pin 1 to `GND`**).
> * **Pin 2 (`RDY`):** Pulled HIGH (`3.3 kΩ` to `+3V3`); static CMOS `PHI2` clock stretching handles DMA and Dual-CPU bus handoff cleanly.
> * **Pin 36 (`BE`):** Driven by `U10` (`MCP23S17`) `GPA1` (`BE_6502`) with **`10 kΩ` pull-down to `GND`** so `A0..A15`, `D0..D7`, and `RWB` tri-state whenever the Z80 owns the bus.
> * **Pin 38 (`SOB`):** Pulled HIGH (`10 kΩ` to `+3V3`).

| `U1A` Pin | W65C02S Signal | Dir | Net Name | Destination / Termination |
| :---: | :--- | :---: | :--- | :--- |
| **1** | `VPB` | Out | `CPU_VPB` | Unconnected / Probe point (**DO NOT ground**) |
| **2** | `RDY` | Bidir | `CPU_RDY_6502` | `3.3 kΩ` pull-up to `+3V3` |
| **3, 5, 35, 39** | `PHI1O, MLB, NC, PHI2O` | Out/NC | `NC` | Unconnected (per WDC datasheet) |
| **4** | `IRQB` | In | `CPU_IRQB` | Shared open-drain `RP2350B` `GPIO22` + `3.3 kΩ` pull-up to `+3V3` |
| **6** | `NMIB` | In | `CPU_NMIB` | Shared open-drain `RP2350B` `GPIO23` + `3.3 kΩ` pull-up to `+3V3` |
| **7** | `SYNC` | Out | `CPU_SYNC` | `RP2350B` `GPIO11` (Pin 9) + `J_DBG` |
| **8** | `VDD` | Power | `+3V3` | `+3V3` rail + `100 nF` & `1 µF` local X7R decoupling |
| **9..20** | `A0..A11` | Tri-Out | `CPU_A0..A11` | Shared bus → `U1B` (`Z80`) & `RP2350B` `GPIO32..43` |
| **21** | `VSS` | Power | `GND` | Solid Layer-2 `GND` plane |
| **22..25** | `A12..A15` | Tri-Out | `CPU_A12..A15` | Shared bus → `U1B` (`Z80`) & `RP2350B` `GPIO44..47` |
| **26..33** | `D7..D0` | Bidir | `CPU_D7..D0` | Shared bus (descending pin order!) → `U1B` & `RP2350B` `GPIO7..0` |
| **34** | `RWB` | Tri-Out | `BUS_RW_N` | Shared with `Z80 ~WR` + `10 kΩ` pull-up + `RP2350B` `GPIO10` |
| **36** | `BE` | In | `BE_6502` | `U10` `MCP23S17` `GPA1` (Pin 22) + `10 kΩ` pull-down to `GND` |
| **37** | `PHI2` | In | `CPU_PHI2` | `33 Ω` series damping from `RP2350B` `GPIO9` (Pin 7) |
| **38** | `SOB` | In | `CPU_SOB` | `10 kΩ` pull-up to `+3V3` |
| **40** | `RESB` | In | `CPU_RESB` | Shared active-low Reset from `U10` `MCP23S17` `GPA0` (Pin 21) + `10 kΩ` pull-down (CPUs held in reset at power-on) |

---

### 3.2 `U1B`: Zilog `Z84C0010PEG` / `Z84C0020PEG` CMOS Z80 (PDIP-40 — Marked `DNP` for Hand-Soldering)

> **Critical `Z84C00` Pin Order Traps:**
> * Non-sequential **Data Bus pins**: `D0=14, D1=15, D2=12, D3=8, D4=7, D5=9, D6=10, D7=13`.
> * Split **Address Bus pins**: `A0..A10` are Pins `30..40`, while `A11..A15` wrap to Pins `1..5`.
> * **Power pins**: `VCC (+3V3) = Pin 11`, `GND = Pin 29`.

| `U1B` Pin | Z84C00 Signal | Dir | Net Name | Destination / Termination |
| :---: | :--- | :---: | :--- | :--- |
| **1..5** | `A11..A15` | Tri-Out | `CPU_A11..A15` | Shared bus → `U1A` (`65C02`) & `RP2350B` `GPIO43..47` |
| **6** | `CLK` | In | `Z80_CLK` | `33 Ω` series damping from `RP2350B` `GPIO24` (Pin 25) |
| **7** | `D4` | Bidir | `CPU_D4` | Shared bus → `RP2350B` `GPIO4` |
| **8** | `D3` | Bidir | `CPU_D3` | Shared bus → `RP2350B` `GPIO3` |
| **9** | `D5` | Bidir | `CPU_D5` | Shared bus → `RP2350B` `GPIO5` |
| **10** | `D6` | Bidir | `CPU_D6` | Shared bus → `RP2350B` `GPIO6` |
| **11** | `VCC` | Power | `+3V3` | `+3V3` rail + `100 nF` & `1 µF` local X7R decoupling |
| **12** | `D2` | Bidir | `CPU_D2` | Shared bus → `RP2350B` `GPIO2` |
| **13** | `D7` | Bidir | `CPU_D7` | Shared bus → `RP2350B` `GPIO7` |
| **14** | `D0` | Bidir | `CPU_D0` | Shared bus → `RP2350B` `GPIO0` |
| **15** | `D1` | Bidir | `CPU_D1` | Shared bus → `RP2350B` `GPIO1` |
| **16** | `~INT` | In | `CPU_IRQB` | Shared open-drain `RP2350B` `GPIO22` + `3.3 kΩ` pull-up |
| **17** | `~NMI` | In | `CPU_NMIB` | Shared open-drain `RP2350B` `GPIO23` + `3.3 kΩ` pull-up |
| **18, 23, 27, 28** | `~HALT, ~BUSACK, ~M1, ~RFSH` | Out | `NC` | Unconnected (refresh filtered in hardware by `U8`/`U9`) |
| **19** | `~MREQ` | Tri-Out | `Z80_MREQ_N` | `10 kΩ` pull-up to `+3V3` + `U9` (`74LVC1G32` Pin 1) |
| **20** | `~IORQ` | Tri-Out | `Z80_IORQ_N` | `10 kΩ` pull-up to `+3V3` + `RP2350B` `GPIO31` (Pin 39) |
| **21** | `~RD` | Tri-Out | `Z80_RD_N` | `10 kΩ` pull-up to `+3V3` + `U8` (`74LVC1G08` Pin 1) |
| **22** | `~WR` | Tri-Out | `BUS_RW_N` | Shared with `65C02 RWB` + `U8` Pin 2 + `RP2350B` `GPIO10` |
| **24** | `~WAIT` | In | `Z80_WAIT_N` | `3.3 kΩ` pull-up to `+3V3` |
| **25** | `~BUSREQ` | In | `Z80_BUSRQ_N` | `U10` `MCP23S17` `GPA2` (Pin 23) + `10 kΩ` pull-down to `GND` |
| **26** | `~RESET` | In | `CPU_RESB` | Shared active-low Reset from `U10` `MCP23S17` `GPA0` (Pin 21) + `10 kΩ` pull-down |
| **29** | `GND` | Power | `GND` | Solid Layer-2 `GND` plane |
| **30..40** | `A0..A10` | Tri-Out | `CPU_A0..A10` | Shared bus → `U1A` (`65C02`) & `RP2350B` `GPIO32..42` |

---

### 3.3 `U2`: Raspberry Pi `RP2350B` (QFN-80, Complete 48-GPIO Allocation)

| `RP2350B` GPIO | QFN-80 Pin | Mode | Net Name | Function |
| :--- | :---: | :--- | :--- | :--- |
| `GPIO0..GPIO3` | `77..80` | `SIO`/`PIO0` | `CPU_D0..D3` | Shared `65C02 + Z80` Data Bus `[3:0]` |
| `GPIO4..GPIO7` | `1..4` | `SIO`/`PIO0` | `CPU_D4..D7` | Shared `65C02 + Z80` Data Bus `[7:4]` |
| `GPIO8` | `6` | `F9: QMI_CS1n` | `PSRAM_CS_N` | Chip Select for `U5` 8 MB QSPI PSRAM (`10 kΩ` pull-up) |
| `GPIO9` | `7` | `PIO0` | `CPU_PHI2_SRC` | `W65C02S` `PHI2` Clock Driver (`33 Ω` series to `U1A` Pin 37) |
| `GPIO10` | `8` | `SIO`/`PIO0` | `BUS_RW_N` | Shared Read (`1`) / Write (`0`) (`65C02 RWB` + `Z80 ~WR`) |
| `GPIO11` | `9` | `SIO`/`PIO0` | `CPU_SYNC` | `W65C02S` `SYNC` Opcode Fetch indicator |
| `GPIO12..19` | `11..14, 16..19` | `F0: HSTX` | `HSTX_*` | `8 × 270 Ω` straight-line zero-via HDMI TMDS video + 48 kHz audio |
| `GPIO20` | `20` | `PIO2: USB-H` | `USB_HOST_DP` | `27 Ω` → `U12` ESD → `J_ACC` USB-C Host Accessories `D+` (adjacent pair!) |
| `GPIO21` | `21` | `PIO2: USB-H` | `USB_HOST_DM` | `27 Ω` → `U12` ESD → `J_ACC` USB-C Host Accessories `D-` (adjacent pair!) |
| `GPIO22` | `22` | `SIO` (OD) | `CPU_IRQB` | Shared open-drain `/IRQ` / SMS `~INT` (`3.3 kΩ` pull-up) |
| `GPIO23` | `23` | `SIO` (OD) | `CPU_NMIB` | Shared open-drain `/NMI` / SMS Pause (`3.3 kΩ` pull-up) |
| `GPIO24` | `25` | `PIO1` | `Z80_CLK_SRC` | `Z84C00` `CLK` Driver (`33 Ω` series to `U1B` Pin 6) |
| `GPIO25` | `26` | `SIO` | `EXP_CS_N` | SPI1 Chip Select for `U10` (`MCP23S17-E/SS`, `10 kΩ` pull-up) |
| `GPIO26..29` | `27, 28, 36, 37` | `F1: SPI1` | `IPC_SPI_*` | Shared 24/10 MHz SPI1 (`SCK, MOSI, MISO` → `U3` ESP32 + `U10` MCP23S17; `CSN` → `U3`) |
| `GPIO30` | `38` | `SIO`/`PIO1` | `Z80_MREQ_QUAL_N` | Refresh-filtered Z80 Memory Request from `U9` (`~MREQ | (~RD & ~WR)`) |
| `GPIO31` | `39` | `SIO`/`PIO1` | `Z80_IORQ_N` | Z80 I/O Request (`U1B` Pin 20 `~IORQ`, `10 kΩ` pull-up) |
| `GPIO32..47` | `40, 42..49, 52..58` | `SIO`/`PIO` | `CPU_A0..A15` | Shared 16-bit Address Bus (`(uint16_t)sio_hw->gpio_hi_in` single-cycle read!) |

### 3.3b `U10` (`MCP23S17-E/SS`), `U11` (`AP2171WG-7`), & `J_ACC` USB-C Host Accessories Port
* **`U10` (`MCP23S17-E/SS`, `SSOP-28`, Hardware POR Hi-Z Safety):** Shares `SPI1` (`SCK, MOSI, MISO`) with `~CS = EXP_CS_N (GPIO25)` and `~RESET = RP_RUN` (`A0=A1=A2=GND`, address `0x40`). Guarantees all outputs start Hi-Z on power-on/reset so external `10 kΩ` pull-downs lock `CPU_RESB=0`, `BE_6502=0`, `Z80_BUSRQ_N=0`, and `ACC_VBUS_EN=0` until `RP2350B` firmware arbitrates:
  * `GPA0` (Pin 21): `CPU_RESB` (`10 kΩ` pull-down → both CPUs held safely in reset at power-on)
  * `GPA1` (Pin 22): `BE_6502` (`10 kΩ` pull-down → `W65C02S` bus tri-stated at power-on)
  * `GPA2` (Pin 23): `Z80_BUSRQ_N` (`10 kΩ` pull-down → `Z84C00` bus tri-stated at power-on)
  * `GPA3` (Pin 24): `ACC_VBUS_EN` (`10 kΩ` pull-down → `U11 AP2171` 5 V Host VBUS off until enabled)
  * `GPA4` (Pin 25): `LED_6502_DRV` → `1 kΩ` → `D3` Amber `65C02` Active LED
  * `GPA5` (Pin 26): `LED_Z80_DRV` → `1 kΩ` → `D4` Cyan `Z80` Active LED
  * `GPA6` (Pin 27): `LED_ACC_DRV` → `1 kΩ` → `D5` Green `USB-H` Accessory Active LED
  * `GPA7` (Pin 28): `ACC_FAULT_N` (Input from `U11 AP2171` Pin 3 `~FLG` + `10 kΩ` pull-up for live overcurrent sensing)
* **`J_ACC` (`GCT USB4105-GF-A`) + `U11` (`AP2171WG-7`) + `U12` (`USBLC6-2SC6`):**
  * True standards-compliant **USB 2.0 Host Type-C port**: `56 kΩ` `Rp` pull-ups on `CC1`/`CC2` to `+5V_ACC` advertise standard `5 V / 500 mA` USB Host power; `U11` provides 1 A current-limiting, thermal shutdown, reverse-current protection, and `22 µF + 100 nF` host output capacitance; `27 Ω` series resistors + `U12` protect `RP2350B` `PIO-USB` (`GPIO20/21`).
  * Supports wired USB gamepads, arcade sticks, USB keyboards (Z80 CP/M / BASIC), original NES/SMS controller adapters, and an external **Smart NES (72-pin) / SMS (50-pin) Cartridge Reader Dock** (which dumps PRG/CHR/SRAM over USB-CDC into `RP2350B`'s 8 MB PSRAM in `<0.3 s` for execution on the physical `W65C02S` / `Z84C00` silicon).

---

### 3.4 `U3`: `ESP32-WROOM-32E` & `J_ESP` Programming Header
* **`ESP32-WROOM-32E`:** Supports simultaneous **Bluetooth Classic (BR/EDR)** and **BLE** in Bluepad32 (`ESP32-S3`/`C3` lack BT Classic). microSD stays exclusively on non-strapping pins (`IO25, IO26, IO27, IO32, IO33`) so `IO12` (`MTDI`) 3.3 V flash strapping is never disturbed.
* **`J_ESP` (`1×4` `2.54 mm`, `DNP`):** Exposes `GND, ESP_IO0, ESP_RXD0, ESP_TXD0` beside `U3` for initial Bluepad32 UART flashing (subsequent updates supported over Wi-Fi OTA), freeing 4 `RP2350B` GPIOs for dedicated hardware Z80 bus control.

---

## 4. Dual-CPU Programmer's Model (`65C02`, `Z80`, and `65C02 + Z80` Co-Op)

### 4.1 Three Operating Modes
1. **Mode 0 — `65C02` Solo (`.nes` @ 1.79 MHz or `.jes` @ 3.58 MHz):**
   * `BE_6502 = 1`, `Z80_BUSRQ_N = 0` (`Z84C00` tri-stated, `Z80_CLK = 0`).
   * `.nes` locks `$4100–$41FF` and filters `$F8` (`SED` → `NOP`) via `SYNC`; `.jes` unlocks full `65C02` + 9-bit JPU + 6-channel stereo JAPU.
2. **Mode 1 — `Z80` Solo (`.jez` @ 4.00 MHz):**
   * `BE_6502 = 0` (`W65C02S` tri-stated, `PHI2 = 0`), `Z80_BUSRQ_N = 1`.
   * `Z84C00` runs continuously at `4.00 MHz` with full access to 9-bit JPU, Hardware DMA, 11-channel audio (2A03 + JAPU), and 4-player Bluetooth gamepads via Z80 `IN`/`OUT`/`OTIR` I/O ports!
3. **Mode 2 — Asymmetric Dual-CPU Co-Op (`.jes` with `FLAGS[3] = 1` or runtime `Z80_CTRL`):**
   * Every video scanline (`262` times per 60 Hz frame), `RP2350B` runs `W65C02S` for its scanline budget (`~227` cycles @ 3.58 MHz) and time-slices the bus to `Z84C00` (`~254` T-states @ 4.00 MHz).
   * Both processors share the active 8 KB WRAM bank (`$6000–$7FFF` on `65C02` ↔ `$E000–$FFFF` on `Z80`) and 8 Dual-CPU Mailbox registers (`$4138–$413F` on `65C02` ↔ I/O Ports `$38–$3F` on `Z80`).

### 4.2 Side-by-Side 64 KB Memory Maps

| Address Range | `65C02` NES Mode (`.nes`) | `65C02` JES Native (`.jes`) | `Z80` Solo (`.jez`) & Dual Co-Op (`.jes`) |
| :--- | :--- | :--- | :--- |
| `$0000–$1FFF` | `2 KB` RAM (mirrored ×4) | `8 KB` Fast 65C02 RAM | **Z80 Boot Window (8 KB):** PRG Bank (`Z80_BANK`, default `0`) *or* Shared WRAM Bank 0 when `Z80_CTRL.RAMBOOT=1` |
| `$2000–$3FFF` | 2C02 PPU (`$2000–$2007`) | `$2000–$2007` PPU + `$2008–$200F` JPU Fast Ports | **Z80 Fixed Code (8 KB):** PRG Bank (`Z80_BANK + 1`, default `1`) |
| `$4000–$5FFF` | 2A03 APU (`$4000–$4017`) + Cart | `$4000–$4017` APU + **`$4100–$41FF` JES Regs** | **Z80 Switchable PRG0 (8 KB):** `BANK_PRG0` (default `2`) |
| `$6000–$7FFF` | Cartridge PRG-RAM / `.sav` | **Shared 8 KB WRAM Bank** (`BANK_WRAM`) | **Z80 Switchable PRG1 (8 KB):** `BANK_PRG1` (default `3`) |
| `$8000–$9FFF` | Cartridge PRG-ROM | **Switchable 8 KB PRG0** (`BANK_PRG0`) | **Z80 Switchable PRG2 (8 KB):** `BANK_PRG2` (default `4`) |
| `$A000–$BFFF` | Cartridge PRG-ROM | **Switchable 8 KB PRG1** (`BANK_PRG1`) | **Z80 Fixed Last PRG Bank (8 KB)** |
| `$C000–$DFFF` | Cartridge PRG-ROM | **Switchable 8 KB PRG2** (`BANK_PRG2`) | **Z80 Dedicated Local Work RAM (8 KB)** (`SP` top = `$E000`) |
| `$E000–$FFFF` | Cartridge PRG-ROM + Vectors | **Fixed Last 8 KB PRG Bank** + Vectors | **Shared 8 KB WRAM Bank** (`BANK_WRAM` — shared live with `65C02` `$6000–$7FFF`!) |

### 4.3 Z80 Hardware I/O Port Map (`~IORQ` — `IN`, `OUT`, `INI`/`OUTI`, `OTIR`)

* **8-Bit Fast I/O Ports (`IN A,(n)` / `OUT (n),A` / `OTIR` with `C = port`):**
  * **Ports `$00–$7F`:** Direct hardware alias to **`$4100–$417F`** (`SYS_CTRL`, `IRQ_STATUS`, `IRQ_ENABLE`, `BANK_*`, `PAD0..PAD3`, `JPU_CTRL`, `BG0/BG1_SCROLL`, `DMA_*`, `Z80_CTRL`, `MAILBOX0..7`, and `JAPU` 6-channel stereo synth `$40–$6F`).
  * **Ports `$80–$87`:** Direct hardware alias to **`$2008–$200F`** (`$80=JPU_VADDR_LO`, `$81=JPU_VADDR_HI`, `$82=JPU_VDATA`, `$83=JPU_PADDR`, `$84=JPU_PDATA` — supports single-instruction `OTIR` VRAM and 9-bit `$0RGB` palette bursts!).
  * **Ports `$90–$97`:** Legacy 2C02 PPU registers (`$2000–$2007`).
  * **Ports `$A0–$B7`:** Legacy 2A03 5-channel APU registers (`$4000–$4017`), enabling a Z80 sound driver to orchestrate **all 11 audio channels** (`5 × 2A03` + `6 × stereo JAPU`).
* **Full 16-Bit I/O Addressing (`OUT (C), r` / `OTIR` with `B = $41`):**
  * Any Z80 I/O cycle where upper address byte `A15..A8 == $41` maps 1:1 to `$4100–$41FF` (including programmable 32-byte wavetables `$4180–$41FE` and `$41FF` `JES_UNLOCK`).

---

## 5. JES Native Register Map (`$2008–$200F` & `$4100–$41FF` / Z80 Ports `$00–$87`)

### 5.1 System, Banking, Gamepads, BIOS & Dual-CPU Control (`$4100–$413F`)

| `65C02` Addr | Z80 Port | Name | R/W | Bit Layout / Description |
| :---: | :---: | :--- | :---: | :--- |
| `$4100` | `$00` | `JES_VER` | R | Hardware version ID (`$12` = JES Phase 0 Dual-CPU `65C02 + Z80`). |
| `$4101` | `$01` | `SYS_CTRL` | R/W | `[0]` `TURBO_3M58` · `[1]` `JPU_EN` (9-bit Video) · `[2]` `JAPU_EN` (6-ch Stereo) · `[3]` `WIDE_4_3` |
| `$4102` | `$02` | `IRQ_STATUS` | R/W | Read: `[7]` VBlank · `[6]` Scanline IRQ · `[5]` Audio Timer. Write `1` to acknowledge. |
| `$4103` | `$03` | `IRQ_ENABLE` | R/W | `[7]` VBlank NMI (`65C02 NMI` / `Z80 IM 1` or `NMI`) · `[6]` Scanline IRQ · `[5]` Timer IRQ |
| `$4104` | `$04` | `BANK_WRAM` | R/W | Shared 8 KB WRAM bank (`0..7` = 64 KB) at `65C02 $6000–$7FFF` & `Z80 $E000–$FFFF` |
| `$4105–$4107` | `$05–$07` | `BANK_PRG0..2` | R/W | Switchable 8 KB PRG-ROM banks (`0..255` = up to 2 MB) |
| `$4108–$4109` | `$08–$09` | `PAD0_LO/HI` | R | Player 1 Buttons: `LO=[0]A [1]B [2]Sel [3]Start [4]U [5]D [6]L [7]R`, `HI=[0]X [1]Y [2]L1 [3]R1 ...` |
| `$410A–$410F` | `$0A–$0F` | `PAD1..PAD3` | R | Players 2–4 instant 16-bit button bitmasks |
| `$4130–$4132` | `$30–$32` | `BIOS_CMD/ARG/CNT` | R/W | BIOS microSD directory refresh (`$01`), ROM launch (`$02`), discovered ROM count |
| `$4134` | `$34` | `Z80_CTRL` | R/W | `[0]` `Z80_RUN` (`1`=clock Z80 slice every scanline, `0`=hold in reset) · `[1]` `Z80_RAMBOOT` (`1`=map Shared WRAM Bank 0 at Z80 `$0000–$1FFF`, `0`=map `Z80_BANK` PRG-ROM) · `[2]` `Z80_VBL_INT` (`1`=fire Z80 `IM 1` `$0038` IRQ every VBlank) · `[7]` `Z80_ACTIVE` (Read-only status) |
| `$4135` | `$35` | `Z80_BANK` | R/W | Selects 8 KB PRG-ROM bank mapped at Z80 `$0000–$1FFF` (and `+1` at `$2000–$3FFF`) |
| `$4136` | `$36` | `Z80_IRQ_TRIG` | W | Write `$01` for `65C02→Z80` maskable `~INT` (`$0038`); write `$02` for `65C02→Z80` `~NMI` (`$0066`) |
| `$4137` | `$37` | `CPU_WHOAMI` | R | Returns `$00` when read by `W65C02S`, `$80` when read by `Z84C00` |
| `$4138–$413F` | `$38–$3F` | `MAILBOX0..7` | R/W | 8-byte zero-wait hardware Dual-CPU IPC mailbox registers shared between `65C02` and `Z80` |
| `$41FF` | `$41FF` | `JES_UNLOCK` | W | Write `$4A` (`'J'`) then `$53` (`'S'`) to unlock Native Mode |

### 5.2 JPU — 9-Bit Color (`RGB333`, `$0RGB`) Graphics Engine & Hardware DMA
* **Nibble-Aligned 9-Bit Color (`$0RGB`, 512 Master Colors):** 256 palette entries (`128 BG` + `128 Sprite`), Little-Endian 16-bit words `$0RGB` (`R,G,B ∈ 0..7`).
* **64 KB Dedicated JPU VRAM:** `$0000–$7FFF` (1,024 4bpp `8×8` tiles), `$8000–$9FFF` (`BG0` `64×64` tilemap), `$A000–$BFFF` (`BG1` `64×64` parallax tilemap), `$C000–$FFFF` (extra 512 tiles or 8bpp bitmap buffer).
* **Extended OAM (`512 B`):** 128 sprites (`8×8` or `16×16`), up to 32 sprites per scanline.
* **Fast Ports (`$2008–$200C` / Z80 `$80–$84`) & DMA (`$4120–$4126` / Z80 `$20–$26`):** Supports instant block copies from either `65C02` or `Z80` address space into JPU VRAM, OAM, or Palette RAM.

### 5.3 JAPU — 5-Channel 2A03 APU + 6-Channel Native Stereo Wavetable/PCM Synth (`$4140–$41FE`)
* 5 legacy 2A03 channels (`$4000–$4017` / Z80 `$A0–$B7`) + 6 stereo-panned 48 kHz wavetable/PCM channels (`$4140–$416F` / Z80 `$40–$6F`) + 4 programmable 32-byte wavetables (`$4180–$41FE`).

---

## 6. Native ROM File Formats (`.jes` & `.jez`)

Both native formats share the exact same 16-byte header structure:

| Byte Offset | `.jes` (`65C02` / Dual-CPU) | `.jez` (`Z80` Primary) | Description |
| :---: | :--- | :--- | :--- |
| `0..3` | `"JES\x1A"` (`4A 45 53 1A`) | `"JEZ\x1A"` (`4A 45 5A 1A`) | 4-byte magic signature |
| `4` | `$01` | `$01` | Header version (`1`) |
| `5` | `PRG_BANKS_8K` | `PRG_BANKS_8K` | Count of 8 KB PRG-ROM banks (`1..255`) |
| `6` | `CHR_BANKS_8K` | `CHR_BANKS_8K` | Count of 8 KB initial JPU VRAM banks (`0..8`) |
| `7` | `WRAM_BANKS_8K` | `WRAM_BANKS_8K` | Count of 8 KB Work/Save RAM banks (`0..8`) |
| `8` | `FLAGS` | `FLAGS` | `[0]` Battery `.sav` · `[1]` Fast CPU clock (`3.58/4.00 MHz`) · `[2]` Boot with `JPU_EN` & `JAPU_EN` · **`[3]` Dual-CPU Co-Op (`65C02 + Z80` active at boot!)** |
| `9` | `Z80_BOOT_BANK` | `$00` | Initial 8 KB PRG bank for `Z80` `$0000–$3FFF` when `FLAGS[3]=1` |
| `10..15` | `$00` | `$00` | Reserved |

---

## 7. PCB Stackup, Layout Rules & Assembly Split (`PCBWay Turnkey + Twin DIP-40 Sockets`)

### 7.1 4-Layer PCB Stackup (`134 mm × 86 mm`, Standard 1.6 mm)
* **L1 (Top Copper):** Straight-line zero-via `HSTX` HDMI pairs, QSPI star cluster, single-sided SMD component pads.
* **L2 (Inner 1 — Solid `GND` Plane):** Continuous ground reference plane (cleared under `ESP32` antenna overhang).
* **L3 (Inner 2 — `+3V3` Power Plane):** Solid `+3V3` pour + shared `65C02/Z80` bus channels.
* **L4 (Bottom Copper):** Shared 16-bit address & 8-bit data bus trunk between `U1A` (`W65C02S`), `U1B` (`Z84C00`), and `U2` (`RP2350B`) — **zero bottom-side SMD parts** for lowest-cost single-sided PCBA.

### 7.2 Bill of Materials & Assembly Split

| RefDes | Part / Value | Package | Populated By | Notes |
| :--- | :--- | :--- | :---: | :--- |
| **`U1A`** | **WDC `W65C02S6TPG-14`** (+ 40-pin turned-pin socket) | **DIP-40 (15.24 mm)** | **User (`DNP`)** | 65C02 CPU Bay (`1.79 / 3.58 MHz`) |
| **`U1B`** | **Zilog `Z84C0010PEG` / `Z84C0020PEG`** (+ 40-pin socket) | **DIP-40 (15.24 mm)** | **User (`DNP`)** | CMOS Z80 CPU Bay (`4.00 MHz`) |
| `U2` | Raspberry Pi `RP2350B` | `QFN-80` (0.4 mm pitch) | Fab SMT (Top) | System/Video/Audio/Dual-Bus SoC |
| `U3` | Espressif `ESP32-WROOM-32E-N8` | SMD Module | Fab SMT (Top) | BT Classic + BLE (Bluepad32) + microSD |
| `U4` | Winbond `W25Q128JVSIQ` (16 MB NOR Flash) | `SOIC-8` (208 mil) | Fab SMT (Top) | Firmware + Dual-CPU Boot Menu BIOS |
| `U5` | AP Memory `APS6404L-3SQR-SN` (8 MB QSPI PSRAM) | `SOIC-8` (150 mil) | Fab SMT (Top) | Large ROM cartridge staging |
| `U6` | Diodes Inc. `AP63203WU-7` (3.3 V 2 A Sync Buck) | `TSOT-23-6` | Fab SMT (Top) | `5 V` USB-C → `+3V3` main rail |
| `U7, U12` | ST `USBLC6-2SC6` (×2) | `SOT-23-6` | Fab SMT (Top) | ESD protection for `J_USB` & `J_ACC` USB-C Host |
| `U8, U9` | TI `SN74LVC1G08DBVR` & `SN74LVC1G32DBVR` | `SOT-23-5` | Fab SMT (Top) | Hardware Z80 DRAM-refresh filter |
| `U10` | Microchip `MCP23S17-E/SS` | `SSOP-28` | Fab SMT (Top) | 16-bit SPI control expander (Reset/BE/BUSRQ/VBUS/LEDs/Fault) |
| `U11` | Diodes Inc. `AP2171WG-7` | `SOT-23-5` | Fab SMT (Top) | 5 V 1 A current-limited USB-C Host VBUS power switch |
| `J_HDMI, J_USB, J_ACC, J_SD` | HDMI Type-A, 2× USB-C 16P (`USB4105`), microSD Push-Push | SMD Top-Mount | Fab SMT (Top) | All fine-pitch connectors fab-soldered |
| `D3, D4, D5` | Amber (`65C02`), Cyan (`Z80`), Green (`USB-H`) LEDs | `0603` SMD | Fab SMT (Top) | Live CPU & accessory host activity indicators |
| `J_DBG, J_ESP` | `1×8` Bus Probe & `1×4` ESP32 UART Headers | THT `2.54 mm` | **User (Optional `DNP`)** | Optional bring-up headers |
