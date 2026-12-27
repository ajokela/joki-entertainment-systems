# Joki Entertainment Systems (JES) — Phase 0 Dual-CPU Specification

**Status:** Rev 0.9 (`W65C02S` + `Z84C00` at 5 V behind `SN74CB3T3245` bus switches with pull-ups on its data lines + `J_ACC` Host + `MCP23S17` Port B `Z80_RESB`/`~BUSACK`/`~M1`/`~NMI`/`CC` cold-socket sense + `SN74LVC1G125` ESP32 data buffer + `AP2331SA-7` HDMI switch + `TPD4E05U06` ESD), revised on 2026-12-23 after a check against the makers' documents and on 2026-12-24 after the finished board was simulated and every part was checked a second time. No JES hardware has been made or powered on yet.  
**Authoritative sources:** where this document and the generated board disagree, `hardware/build_jes_phase0_pcb.py`, the PCBWay BOM, and `firmware/rp2350_console/include/jes_board_rev04.h` win; `make test` runs `hardware/verify_all_ics.py` to cross-check all three.  
**Target Hardware:** JES Phase 0 Single-Board Development Console (`136 × 86 mm`, 4-Layer)  
**Assembly Model:** PCBWay Turnkey SMT Pick-and-Place (all SMD ICs, memory, logic, power, USB-C Host & HDMI connectors) + User Hand-Soldered Twin Through-Hole CPUs (`U1A: W65C02S` & `U1B: Z84C00`, DIP-40) and `1×4` ESP32 Programming Header (`J_ESP`)

---

## 1. System Overview & Design Goals

The **Joki Entertainment System (JES)** is a dual-processor 8-bit video game console built around **two iconic, real through-hole 8-bit microprocessors sharing a 3.3 V bus**—a **WDC `W65C02S`** and a **Zilog CMOS `Z84C00` (Z80)**—paired with a C-programmable `RP2350B` media/bus companion SoC and an `ESP32-WROOM-32E` wireless controller co-processor:

1. **Twin Real 8-Bit Silicon Bays (`W65C02S` + `Z80`):** Two side-by-side DIP-40 sockets sit on a shared 3.3 V address (`A0..A15`) and data (`D0..D7`) bus arbitrated in hardware by `RP2350B` via `6502 BE` and `Z80 ~BUSREQ` (the `W65C02S` runs at 3.3 V; the `Z84C00` runs at 5 V behind four `SN74CB3T3245PWR` bus switches). Because both CMOS CPUs support static `0 Hz` clock halting, `RP2350B` can run:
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
     |   [Socketed, 3.3V Static CMOS]    |   |    [Socketed, 5V Static CMOS]     |
     |  1.79 MHz (NES) / 3.58 MHz (JES)  |   |   4.00 MHz (Z80 Solo / Dual Co-Op)|
     +-----------------+-----------------+   +-----------------+-----------------+
                       |  BE_6502, PHI2,                       | ~BUSREQ, CLK_Z80,
                       |  SYNC, ~RES, ~NMI                     | ~MREQ_QUAL, ~IORQ,
                       |                                       | ~RESET, ~NMI
                       +-------------------+-------------------+
                                           |
                         Shared 3.3V Bus: A0-A15 (16), D0-D7 (8),
                          BUS_RW_N (RWB/~WR), ~IRQ
                                           |
+--------------------+     SPI1 (7.2 MHz)  v                    HSTX (8 pins)
| U3: ESP32-WROOM-32E|<----------------->+--------------------+   270R Series   +-------------+
|  - Bluepad32 BT/BLE|                   |   U2: RP2350B      |================>| HDMI Type-A |
|  - microSD (SPI)   |                   |   (QFN-80, 144MHz) |  480p60 Video   | Video+Audio |
|  - SPI slave to U2 |                   |  Core 0: Dual Bus  |  + 48kHz LPCM   +-------------+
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
* **`+5V_VBUS`:** Supplied via USB-C receptacle (`J_USB`, 5.1 kΩ `CC1`/`CC2` Rd resistors for USB-C 5 V @ up to 1.5–3 A) through `F1` (2.5 A PTC). Feeds the 3.3 V synchronous buck converter (`U6`, `AP63200WU-7`, 2 A, output set to 3.33 V by `R73` 196 kΩ and `R74` 62 kΩ, with `C40` 100 pF across `R73`) and provides `+5V_HDMI` to HDMI Pin 18 through `U13` (`AP2331SA-7`, 0.2 A current-limited switch, `C39` 100 nF at its input, `C28` 1 µF at its output). It also powers the `Z84C00` (`VCC`) and its clock driver `U21`. Right behind `F1` sits a surge filter: `R75` 0.2 Ω (`WSL1206R2000FEA`) in series with `C41` 47 µF (`GRM31CR61A476KE15L`). Without it, plugging in a cable that is already live can push this rail to 9.4 V; with it the simulated peak is at most 6.3 V with ordinary cables (the chips stand 6.5 V). An unusually long and thick USB-A cable could still go past that. `R76` 1 kΩ drains the accessory port's `+5V_ACC` after `U11` switches off.
* **`+3V3` (Main Logic Rail):** Powers `W65C02S` (`VDD`), the bus switches `U17`..`U20`, `SN74LVC1G08`/`1G32` refresh-qualifier gates, `SN74LVC1G125` ESP32 data buffer, `MCP23S17` expander, `RP2350B` (`IOVDD`, `QSPI_IOVDD`, `ADC_AVDD`, `USB_OTP_VDD`, `VREG_VIN`, `VREG_AVDD`), `W25Q128JV` Flash, `APS6404L-3SQR` 3.3 V PSRAM, `ESP32-WROOM-32E`, and microSD card. **All inter-chip digital signals operate natively at 3.3 V CMOS, except the Z80's side of `U17`..`U20` and its clock.**
* **The Z80 at 5 V:** the `Z84C00` is rated for 4.5 to 5.5 V. What it drives (`A0..A15`, `D0..D7`, `~MREQ`, `~IORQ`, `~RD`, `~WR`, `~BUSACK`, `~M1`) reaches the 3.3 V bus through `U17`..`U20` (`SN74CB3T3245PWR`, 5 V-tolerant bus switches that pass no more than about 3.3 V, always on, no direction pin). Its nets on the 5 V side are named `Z5_*`. Its inputs `~INT`, `~NMI`, `~RESET`, `~BUSREQ` and `~WAIT` take 3.3 V signals directly, because they only need 2.2 V. Its clock must come within 0.6 V of its supply, so `U21` (`SN74AHCT1G125DBVR`) drives it at 5 V.
* **Pull-ups on the Z80's data lines:** a bus switch at 3.3 V passes a "1" towards the Z80 only up to about 1.9 to 2.2 V, and the `Z84C00` is guaranteed to read a "1" from 2.2 V. TI therefore asks for pull-up resistors in this direction (`SCDA008C`, section 4.11). `R77`..`R84` (`3.3 kΩ` to `+3V3`) lift `Z5_D0`..`Z5_D7` past 2.2 V within 50 ns and to more than 3 V after that. They stand in the open window of the `U1B` socket. Rev 0.8 does not have them.
* **`+1V1` (`RP2350B` Core `DVDD`):** Generated by `RP2350B`'s internal switched-mode regulator (`VREG_LX` Pin 63 → `L1` 3.3 µH shielded inductor → `DVDD` Pins 10, 32, 51 & `VREG_FB` Pin 65). `L1` has a direction: pad 1 (the end with the white dot) is `+1V1`, pad 2 is `VREG_LX`. Every `RP2350B` supply pin has its own capacitor close by (Pins 59/60 and 68/69 share one each, and the one for Pin 15 stands 5 mm away, between two HDMI pairs). `hardware/rp2350_core.py` lays out the regulator as in Raspberry Pi's RP2350 minimal design.

### 2.2 Contention-Free Hardware Bus Arbitration & Z80 Refresh Qualification
* **Safe Power-On Tri-State Defaults:**
  * `BE_6502` (`U1A` Pin 36) has a **`10 kΩ` pull-down to `GND`**, keeping `W65C02S` `A0..A15`, `D0..D7`, and `RWB` (Pin 34) tri-stated at power-on until `RP2350B` asserts `BE_6502 = 1`.
  * `Z80_BUSRQ_N` (`U1B` Pin 25 `~BUSREQ`) has a **`10 kΩ` pull-down to `GND`**. After `Z80_RESB` goes high, `RP2350B` pulses `CLK_Z80` while `Z80_BUSRQ_N = 0` until `~BUSACK` is low. Only then has the `Z84C00` let go of `A0..A15`, `D0..D7`, `~MREQ`, `~IORQ`, `~RD` and `~WR`. While it is still in reset only its address and data lines float: it drives `~WR` high, so `BE_6502` has to stay 0 until `~BUSACK` is low.
* **Unified `BUS_RW_N` Polarity (`GPIO10`):**
  * Connects `W65C02S` Pin 34 (`RWB`) and, through `U20`, `Z84C00` Pin 22 (`~WR`) with a **`10 kΩ` pull-up to `+3V3`**. Both pins hardware-tri-state when their respective CPU yields the bus, and both share identical semantics: **`1` = Read / Idle, `0` = Write**.
* **Hardware Z80 DRAM-Refresh Filter (`U8: SN74LVC1G08` + `U9: SN74LVC1G32`):**
  * During `M1` T3/T4, the Z80 asserts `~MREQ = 0` and `~RFSH = 0` while both `~RD = 1` and `~WR = 1`.
  * `U8` (`74LVC1G08` AND) computes `Z80_NO_RW = Z80_RD_N & BUS_RW_N` (`0` whenever `~RD=0` or `~WR=0`; `1` during T3/T4 refresh).
  * `U9` (`74LVC1G32` OR) computes `Z80_MREQ_QUAL_N = Z80_MREQ_N | Z80_NO_RW` → `RP2350B` `GPIO30`. Refresh cycles remain `1` (inactive), eliminating false memory reads in hardware while using only a single `RP2350B` GPIO.

### 2.3 Master Clock Architecture
* **Crystal (`Y1`):** Abracon `ABM8-272-T3` `12.000 MHz` 10 pF SMD 3225 crystal (Raspberry Pi's recommended part) on `RP2350B` `XIN`/`XOUT` (Pins 30/31) with 15 pF load capacitors and a 1 kΩ `XOUT` series resistor.
* **`RP2350B` System Clock (`clk_sys`, `clk_peri`):** **`144.000 MHz`** (`pll_sys` = `12 MHz × 120 / 5` = `288 MHz`, divided by 2). `clk_usb` = `48.000 MHz` from the same PLL.
  * **HDMI Pixel & TMDS Bit Clock (`clk_hstx`):** `126.000 MHz` DDR from `pll_usb` (`12 MHz × 63 / 6`) = **`252.000 Mbps/lane`** (`25.200 MHz` CEA-861 `640×480 @ 60 Hz`).
  * **NES `65C02` Clock (`PHI2`):** `1.789773 MHz` (`144 MHz / 80.46`).
  * **JES Native `65C02` Clock (`PHI2`):** `3.579545 MHz` (`144 MHz / 40.23`).
  * **Z80 Clock (`CLK_Z80`):** `4.000000 MHz` (`144 MHz / 36`); `6.000 MHz` (`144 MHz / 24`) in TI-85 mode. Core 0 steps both CPU clocks in software, so these CPU clocks are target rates.
  * **Shared SPI1 Clock (`U3` + `U10`):** `7.2 MHz` (`144 MHz / 20`). The firmware asks for `7.5 MHz`, and this is the nearest rate below it.
  * **HDMI Audio Sample Clock:** `48.000 kHz` stereo 16-bit LPCM (`N = 6144`, `CTS = 25200`).

---

## 3. Authoritative Pinout & Netlist Specification

All physical pin numbers below are cross-checked against WDC's pinout for the `W65C02S` and **KiCad 10.0.5** for the rest (`CPU:Z84C00xxP`, `74xGxx:74LVC1G08`/`1G32`, `MCU_RaspberryPi:RP2350B`, `RF_Module:ESP32-WROOM-32E`).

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
| **4** | `IRQB` | In | `CPU_IRQB` | Shared with `Z80 ~INT`, driven by `RP2350B` `GPIO22` + `3.3 kΩ` pull-up to `+3V3` |
| **6** | `NMIB` | In | `CPU_NMIB` | `RP2350B` `GPIO23` (Pin 23) + `3.3 kΩ` pull-up to `+3V3` (`65C02` only) |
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
| **40** | `RESB` | In | `CPU_RESB` | Active-low Reset from `U10` `MCP23S17` `GPA0` (Pin 21) + `10 kΩ` pull-down (`65C02` held in reset at power-on) |

---

### 3.2 `U1B`: Zilog `Z84C0010PEG` / `Z84C0020PEG` CMOS Z80 (PDIP-40 — Marked `DNP` for Hand-Soldering)

> **Critical `Z84C00` Pin Order Traps:**
> * Non-sequential **Data Bus pins**: `D0=14, D1=15, D2=12, D3=8, D4=7, D5=9, D6=10, D7=13`.
> * Split **Address Bus pins**: `A0..A10` are Pins `30..40`, while `A11..A15` wrap to Pins `1..5`.
> * **Power pins**: `VCC (+5V_VBUS) = Pin 11`, `GND = Pin 29`.

| `U1B` Pin | Z84C00 Signal | Dir | Net Name | Destination / Termination |
| :---: | :--- | :---: | :--- | :--- |
| **1..5** | `A11..A15` | Tri-Out | `Z5_A11..A15` | `U17` → shared bus `CPU_A11..A15` → `U1A` (`65C02`) & `RP2350B` `GPIO43..47` |
| **6** | `CLK` | In | `Z80_CLK` | `R40` `33 Ω` from the 5 V clock driver `U21`, fed by `RP2350B` `GPIO24` (Pin 25) |
| **7** | `D4` | Bidir | `Z5_D4` | `R81` `3.3 kΩ` pull-up to `+3V3`; `U19` → shared bus `CPU_D4` → `RP2350B` `GPIO4` |
| **8** | `D3` | Bidir | `Z5_D3` | `R80` `3.3 kΩ` pull-up to `+3V3`; `U19` → shared bus `CPU_D3` → `RP2350B` `GPIO3` |
| **9** | `D5` | Bidir | `Z5_D5` | `R82` `3.3 kΩ` pull-up to `+3V3`; `U19` → shared bus `CPU_D5` → `RP2350B` `GPIO5` |
| **10** | `D6` | Bidir | `Z5_D6` | `R83` `3.3 kΩ` pull-up to `+3V3`; `U19` → shared bus `CPU_D6` → `RP2350B` `GPIO6` |
| **11** | `VCC` | Power | `+5V_VBUS` | `+5V_VBUS` rail + `100 nF` & `1 µF` local X7R decoupling |
| **12** | `D2` | Bidir | `Z5_D2` | `R79` `3.3 kΩ` pull-up to `+3V3`; `U19` → shared bus `CPU_D2` → `RP2350B` `GPIO2` |
| **13** | `D7` | Bidir | `Z5_D7` | `R84` `3.3 kΩ` pull-up to `+3V3`; `U19` → shared bus `CPU_D7` → `RP2350B` `GPIO7` |
| **14** | `D0` | Bidir | `Z5_D0` | `R77` `3.3 kΩ` pull-up to `+3V3`; `U19` → shared bus `CPU_D0` → `RP2350B` `GPIO0` |
| **15** | `D1` | Bidir | `Z5_D1` | `R78` `3.3 kΩ` pull-up to `+3V3`; `U19` → shared bus `CPU_D1` → `RP2350B` `GPIO1` |
| **16** | `~INT` | In | `CPU_IRQB` | Shared with `65C02 IRQB`, driven by `RP2350B` `GPIO22` + `3.3 kΩ` pull-up |
| **17** | `~NMI` | In | `Z80_NMI_N` | `U10` `MCP23S17` `GPB6` (Pin 7) + `10 kΩ` pull-up to `+3V3` (`Z80` only) |
| **18, 28** | `~HALT, ~RFSH` | Out | `NC` | Unconnected (refresh filtered in hardware by `U8`/`U9`) |
| **19** | `~MREQ` | Tri-Out | `Z5_MREQ_N` | `U20` → `Z80_MREQ_N`: `10 kΩ` pull-up to `+3V3` + `U9` (`74LVC1G32` Pin 1) |
| **20** | `~IORQ` | Tri-Out | `Z5_IORQ_N` | `U20` → `Z80_IORQ_N`: `10 kΩ` pull-up to `+3V3` + `RP2350B` `GPIO31` (Pin 39) |
| **21** | `~RD` | Tri-Out | `Z5_RD_N` | `U20` → `Z80_RD_N`: `10 kΩ` pull-up to `+3V3` + `U8` (`74LVC1G08` Pin 1) |
| **22** | `~WR` | Tri-Out | `Z5_WR_N` | `U20` → `BUS_RW_N`: shared with `65C02 RWB` + `U8` Pin 2 + `RP2350B` `GPIO10` |
| **23** | `~BUSACK` | Out | `Z5_BUSAK_N` | `U20` → `Z80_BUSAK_N`: `U10` `MCP23S17` `GPB1` (Pin 2) + `10 kΩ` pull-up to `+3V3` |
| **24** | `~WAIT` | In | `Z80_WAIT_N` | `3.3 kΩ` pull-up to `+3V3` |
| **25** | `~BUSREQ` | In | `Z80_BUSRQ_N` | `U10` `MCP23S17` `GPA2` (Pin 23) + `10 kΩ` pull-down to `GND` |
| **26** | `~RESET` | In | `Z80_RESB` | Active-low Reset from `U10` `MCP23S17` `GPB0` (Pin 1) + `10 kΩ` pull-down (`Z80` held in reset at power-on) |
| **27** | `~M1` | Out | `Z5_M1_N` | `U20` → `Z80_M1_N`: `U10` `MCP23S17` `GPB2` (Pin 3) + `10 kΩ` pull-up to `+3V3` |
| **29** | `GND` | Power | `GND` | Solid Layer-2 `GND` plane |
| **30..40** | `A0..A10` | Tri-Out | `Z5_A0..A10` | `U18` (`A0..A7`) and `U17` (`A8..A10`) → shared bus `CPU_A0..A10` → `U1A` (`65C02`) & `RP2350B` `GPIO32..42` |

---

### 3.3 `U2`: Raspberry Pi `RP2350B` (QFN-80, Complete 48-GPIO Allocation)

| `RP2350B` GPIO | QFN-80 Pin | Mode | Net Name | Function |
| :--- | :---: | :--- | :--- | :--- |
| `GPIO0..GPIO3` | `77..80` | `SIO`/`PIO0` | `CPU_D0..D3` | Shared `65C02 + Z80` Data Bus `[3:0]` |
| `GPIO4..GPIO7` | `1..4` | `SIO`/`PIO0` | `CPU_D4..D7` | Shared `65C02 + Z80` Data Bus `[7:4]` |
| `GPIO8` | `6` | `F9: QMI_CS1n` | `PSRAM_CS_N` | Chip Select for `U5` 8 MB QSPI PSRAM (`1.8 kΩ` pull-up `R11`) |
| `GPIO9` | `7` | `PIO0` | `CPU_PHI2_SRC` | `W65C02S` `PHI2` Clock Driver (`33 Ω` series to `U1A` Pin 37) |
| `GPIO10` | `8` | `SIO`/`PIO0` | `BUS_RW_N` | Shared Read (`1`) / Write (`0`) (`65C02 RWB` + `Z80 ~WR`) |
| `GPIO11` | `9` | `SIO`/`PIO0` | `CPU_SYNC` | `W65C02S` `SYNC` Opcode Fetch indicator |
| `GPIO12..19` | `11..14, 16..19` | `F0: HSTX` | `HSTX_*` | `8 × 270 Ω` straight-line zero-via HDMI TMDS video + 48 kHz audio |
| `GPIO20` | `20` | `PIO1: USB-H` | `USB_HOST_DP` | `27 Ω` → `U12` ESD → `J_ACC` USB-C Host Accessories `D+` (adjacent pair!) |
| `GPIO21` | `21` | `PIO1: USB-H` | `USB_HOST_DM` | `27 Ω` → `U12` ESD → `J_ACC` USB-C Host Accessories `D-` (adjacent pair!) |
| `GPIO22` | `22` | `SIO` | `CPU_IRQB` | Shared `65C02` `/IRQ` / `Z80` `~INT` (`3.3 kΩ` pull-up) |
| `GPIO23` | `23` | `SIO` | `CPU_NMIB` | `65C02` `/NMI` only (`3.3 kΩ` pull-up). The `Z80` `~NMI` (SMS Pause) is on `U10` `GPB6` |
| `GPIO24` | `25` | `PIO1` | `Z80_CLK_SRC` | `Z84C00` clock, to the 5 V driver `U21` (then `R40` `33 Ω` to `U1B` Pin 6) |
| `GPIO25` | `26` | `SIO` | `EXP_CS_N` | SPI1 Chip Select for `U10` (`MCP23S17-E/SS`, `3.3 kΩ` pull-up `R46`) |
| `GPIO26..29` | `27, 28, 36, 37` | `F1: SPI1` | `IPC_SPI_*` | Shared 7.2 MHz SPI1 (`SCK, MOSI, MISO` → `U3` ESP32 + `U10` MCP23S17; `CSN` → `U3` + `U16` enable). `U3` drives `MISO` through `U16` |
| `GPIO30` | `38` | `SIO`/`PIO1` | `Z80_MREQ_QUAL_N` | Refresh-filtered Z80 Memory Request from `U9` (`~MREQ | (~RD & ~WR)`) |
| `GPIO31` | `39` | `SIO`/`PIO1` | `Z80_IORQ_N` | Z80 I/O Request (`U1B` Pin 20 `~IORQ`, `10 kΩ` pull-up) |
| `GPIO32..47` | `40, 42..49, 52..58` | `SIO`/`PIO` | `CPU_A0..A15` | Shared 16-bit Address Bus (`(uint16_t)sio_hw->gpio_hi_in` single-cycle read!) |
| `SWCLK, SWDIO` (not GPIOs) | `33, 34` | `SWD` | `SWCLK, SWDIO` | Debug port → optional `J_SWD` header Pins 1 & 3 (Pin 2 is `GND`) |

### 3.3b `U10` (`MCP23S17-E/SS`), `U11` (`AP2171WG-7`), & `J_ACC` USB-C Host Accessories Port
* **`U10` (`MCP23S17-E/SS`, `SSOP-28`, Hardware POR Hi-Z Safety):** Shares `SPI1` (`SCK, MOSI, MISO`) with `~CS = EXP_CS_N (GPIO25)` and `~RESET = RP_RUN` (`A0=A1=A2=GND`, address `0x40`). Guarantees all outputs start Hi-Z on power-on/reset so external `10 kΩ` pull-downs lock `CPU_RESB=0`, `Z80_RESB=0`, `BE_6502=0`, `Z80_BUSRQ_N=0`, and `ACC_VBUS_EN=0` until `RP2350B` firmware arbitrates:
  * `GPA0` (Pin 21): `CPU_RESB` (`10 kΩ` pull-down → `W65C02S` held safely in reset at power-on)
  * `GPA1` (Pin 22): `BE_6502` (`10 kΩ` pull-down → `W65C02S` bus tri-stated at power-on)
  * `GPA2` (Pin 23): `Z80_BUSRQ_N` (`10 kΩ` pull-down → the bus is requested from power-on; the `Z84C00` lets go once it is out of reset and clocked)
  * `GPA3` (Pin 24): `ACC_VBUS_EN` (`10 kΩ` pull-down → `U11 AP2171` 5 V Host VBUS off until enabled)
  * `GPA4` (Pin 25): `LED_6502_DRV` → `1 kΩ` → `D3` Orange `65C02` Active LED
  * `GPA5` (Pin 26): `LED_Z80_DRV` → `Q2` (`BSS138`) → `D4` Blue `Z80` Active LED (fed from `+5V_VBUS` through `1 kΩ`)
  * `GPA6` (Pin 27): `LED_ACC_DRV` → `1 kΩ` → `D5` Green `USB-H` Accessory Active LED
  * `GPA7` (Pin 28): `ACC_FAULT_N` (Input from `U11 AP2171` Pin 3 `~FLG` + `10 kΩ` pull-up for live overcurrent sensing)
  * `GPB0` (Pin 1): `Z80_RESB` (`10 kΩ` pull-down → `Z84C00` held safely in reset at power-on, independent of `CPU_RESB`)
  * `GPB1` (Pin 2): `Z80_BUSAK_N` (Input from `Z84C00` `~BUSACK` + `10 kΩ` pull-up → confirms that the `Z80` has let go of the bus)
  * `GPB2` (Pin 3): `Z80_M1_N` (Input from `Z84C00` `~M1` + `10 kΩ` pull-up → tells an interrupt acknowledge from an `IN`)
  * `GPB3` (Pin 4): `ESP_EN_DRV` → `100 Ω` → `U3` `EN` (warm reset of the ESP32, driven low or left Hi-Z)
  * `GPB4`, `GPB5` (Pins 5, 6): `ACC_CC1_SENSE`, `ACC_CC2_SENSE` (Inputs from `J_ACC` `CC1`/`CC2` through `10 kΩ`)
  * `GPB6` (Pin 7): `Z80_NMI_N` (`10 kΩ` pull-up `R72` → `Z84C00` `~NMI`). The `Z80` remembers an NMI edge even while its clock is stopped, so it has its own line
  * `GPB7` (Pin 8): Unconnected
* **`J_ACC` (`GCT USB4105-GF-A`) + `U11` (`AP2171WG-7`) + `U12` (`USBLC6-2SC6`):**
  * True standards-compliant **USB 2.0 Host Type-C port**: `36 kΩ` `Rp` pull-ups on `CC1`/`CC2` to `+3V3` advertise standard `5 V / 500 mA` USB Host power; `U11` provides 1 A current-limiting, thermal shutdown, reverse-current protection, and `150 µF + 100 nF` of host output capacitance sits on `+5V_ACC`; `27 Ω` series resistors + `U12` protect `RP2350B` `PIO-USB` (`GPIO20/21`).
  * Supports wired USB gamepads, arcade sticks, USB keyboards (Z80 CP/M / BASIC), original NES/SMS controller adapters, and an external **Smart NES (72-pin) / SMS (50-pin) Cartridge Reader Dock** (which dumps PRG/CHR/SRAM over USB-CDC into `RP2350B`'s 8 MB PSRAM in about 1 second for a 40 KB game and about 5 seconds for 256 KB, for execution on the physical `W65C02S` / `Z84C00` silicon).

---

### 3.4 `U3`: `ESP32-WROOM-32E`, `U16` Data Buffer, microSD & `J_ESP` Programming Header
* **`ESP32-WROOM-32E`:** Supports simultaneous **Bluetooth Classic (BR/EDR)** and **BLE** in Bluepad32 (`ESP32-S3`/`C3` lack BT Classic). microSD stays exclusively on non-strapping pins (`IO25, IO26, IO27, IO32, IO33`) so `IO12` (`MTDI`) 3.3 V flash strapping is never disturbed.
* **`U16` (`SN74LVC1G125DBVR`):** The ESP32's SPI slave drives its data output even when it is not selected, so `IO19` (Pin 31) goes to its own net `ESP_SPI_MISO` (`R71` `10 kΩ` pull-up) and reaches the shared `IPC_SPI_MISO` line only through `U16` (`A` Pin 2 → `Y` Pin 4). Its enable (`/OE`, Pin 1) is `IPC_SPI_CSN`, so `U3` drives the shared line only while it is selected.
* **`J_SD` (`DM3AT-SF-PEJM5`):** The card runs in SPI mode. Its unused data lines `DAT1` (Pin 8) and `DAT2` (Pin 1) each have a `10 kΩ` pull-up to `+3V3` (`R69`, `R70`).
* **`J_ESP` (`1×4` `2.54 mm`, `DNP`, required):** Exposes `GND, ESP_IO0, ESP_RXD0, ESP_TXD0` beside `U3` for Bluepad32 UART flashing, freeing 4 `RP2350B` GPIOs for dedicated hardware Z80 bus control. It is the only way to program the ESP32, so solder the header on every console and use a 3.3 V USB serial adapter.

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

### 7.1 4-Layer PCB Stackup (`136 mm × 86 mm`, Standard 1.6 mm)
* **L1 (Top Copper):** Straight-line zero-via `HSTX` HDMI pairs, QSPI star cluster, single-sided SMD component pads, three bare copper fiducial marks (`FID1..FID3`) for the assembly machine.
* **L2 (Inner 1 — Solid `GND` Plane):** Continuous ground reference plane (cleared under `ESP32` antenna overhang, and under the `RP2350B` core regulator's coil and `VREG_LX` as RP2350 datasheet section 6.3.8 asks).
* **L3 (Inner 2 — `+3V3` Power Plane):** Solid `+3V3` pour, no bus tracks.
* **L4 (Bottom Copper):** Shared 16-bit address & 8-bit data bus trunk between `U1A` (`W65C02S`), `U1B` (`Z84C00`), and `U2` (`RP2350B`) — **zero bottom-side SMD parts** for lowest-cost single-sided PCBA.

### 7.2 Bill of Materials & Assembly Split

| RefDes | Part / Value | Package | Populated By | Notes |
| :--- | :--- | :--- | :---: | :--- |
| **`U1A`** | **WDC `W65C02S6TPG-14`** (+ 40-pin socket, Assmann `A 40-LC-TT`) | **DIP-40 (15.24 mm)** | **User (`DNP`)** | 65C02 CPU Bay (`1.79 / 3.58 MHz`) |
| **`U1B`** | **Zilog `Z84C0010PEG` / `Z84C0020PEG`** (+ 40-pin socket, Assmann `A 40-LC-TT`) | **DIP-40 (15.24 mm)** | **User (`DNP`)** | CMOS Z80 CPU Bay (`4.00 MHz`) |
| `U2` | Raspberry Pi `RP2350B` | `QFN-80` (0.4 mm pitch) | Fab SMT (Top) | System/Video/Audio/Dual-Bus SoC |
| `U3` | Espressif `ESP32-WROOM-32E-N8` | SMD Module | Fab SMT (Top) | BT Classic + BLE (Bluepad32) + microSD |
| `U4` | Winbond `W25Q128JVSIQ` (16 MB NOR Flash) | `SOIC-8` (208 mil) | Fab SMT (Top) | Firmware + Dual-CPU Boot Menu BIOS |
| `U5` | AP Memory `APS6404L-3SQR-SN` (8 MB QSPI PSRAM) | `SOIC-8` (150 mil) | Fab SMT (Top) | Large ROM cartridge staging |
| `U6` | Diodes Inc. `AP63200WU-7` (2 A Sync Buck, adjustable) | `TSOT-23-6` | Fab SMT (Top) | `5 V` USB-C → `+3V3` main rail. `AP63201WU-7` also fits. Never the fixed types `AP63203` or `AP63205`: with `R73` and `R74` fitted they put 5 V on the 3.3 V rail |
| `U7, U12` | ST `USBLC6-2SC6` (×2) | `SOT-23-6` | Fab SMT (Top) | ESD protection for `J_USB` & `J_ACC` USB-C Host |
| `U8, U9` | TI `SN74LVC1G08DBVR` & `SN74LVC1G32DBVR` | `SOT-23-5` | Fab SMT (Top) | Hardware Z80 DRAM-refresh filter |
| `U10` | Microchip `MCP23S17-E/SS` | `SSOP-28` | Fab SMT (Top) | 16-bit SPI control expander (Reset/BE/BUSRQ/BUSACK/M1/Z80 NMI/VBUS/LEDs/Fault) |
| `U11` | Diodes Inc. `AP2171WG-7` | `SOT-23-5` | Fab SMT (Top) | 5 V 1 A current-limited USB-C Host VBUS power switch |
| `U13` | Diodes Inc. `AP2331SA-7` | `SOT-23` | Fab SMT (Top) | 0.2 A current-limited HDMI 5 V switch |
| `U14, U15` | TI `TPD4E05U06DQAR` (×2) | `USON-10` | Fab SMT (Top) | ESD protection for the HDMI TMDS pairs |
| `U16` | TI `SN74LVC1G125DBVR` | `SOT-23-5` | Fab SMT (Top) | Tri-state buffer: ESP32 SPI data onto `IPC_SPI_MISO` |
| `C38, C39` | Murata `GRM155R71E104KE14D` (100 nF) | `0402` SMD | Fab SMT (Top) | Supply capacitor for `U16`, input capacitor for `U13` |
| `R69, R70, R71, R72` | Yageo `RC0603FR-0710KL` (10 kΩ) | `0603` SMD | Fab SMT (Top) | Pull-ups: microSD `DAT1` & `DAT2`, `ESP_SPI_MISO`, `Z80_NMI_N` |
| `R73, R74` | Yageo `RC0603FR-07196KL` (196 kΩ) & `RC0603FR-0762KL` (62 kΩ) | `0603` SMD | Fab SMT (Top) | Output divider of `U6`: 0.8 V × (1 + 196/62) = 3.33 V |
| `C40` | Samsung `CL10C101JB8NNNC` (100 pF C0G) | `0603` SMD | Fab SMT (Top) | Feed-forward capacitor across `R73` |
| `U17, U18, U19, U20` | TI `SN74CB3T3245PWR` (×4) | `TSSOP-20` | Fab SMT (Top) | Bus switches between the 5 V Z80 and the 3.3 V bus. Never `CBT`, `CBTLV` or `CB3Q` types |
| `U21` | TI `SN74AHCT1G125DBVR` | `SOT-23-5` | Fab SMT (Top) | Drives the Z80's clock at 5 V |
| `C42, C43, C44, C45, C46` | Samsung `CL10B104KB8NNNC` (100 nF) | `0603` SMD | Fab SMT (Top) | Supply capacitors for `U17` to `U21` |
| `R75` & `C41` | Vishay `WSL1206R2000FEA` (0.2 Ω) & Murata `GRM31CR61A476KE15L` (47 µF, ±10 %) | `1206` SMD | Fab SMT (Top) | Surge filter behind `J_USB`. A ±20 % capacitor could let the surge past 6.5 V |
| `R76` | Yageo `RC0603FR-071KL` (1 kΩ) | `0603` SMD | Fab SMT (Top) | Drains `+5V_ACC` after `U11` switches off |
| `C47` | Samsung `CL10B105KO8NNNC` (1 µF) | `0603` SMD | Fab SMT (Top) | Second supply capacitor for `U5` |
| `R77`..`R84` | Yageo `RC0603FR-073K3L` (3.3 kΩ) | `0603` SMD | Fab SMT (Top) | Pull-ups on the Z80's data lines `Z5_D0`..`Z5_D7`, inside the socket of `U1B` |
| `R9, R36, R11` | Yageo `RC0603FR-071K8L` (1.8 kΩ) | `0603` SMD | Fab SMT (Top) | Pull-ups of `SW1` and `SW2` (1.8 mA through the buttons, C&K asks for at least 1 mA) and of the PSRAM chip select |
| `C48` | Samsung `CL10B104KB8NNNC` (100 nF) | `0603` SMD | Fab SMT (Top) | Supply capacitor of the ESD chip `U7`, as ST recommends |
| `J_HDMI, J_USB, J_ACC, J_SD` | HDMI Type-A (Molex `208658-1001`), 2× USB-C 16P (GCT `USB4105-GF-A`), microSD Push-Push (Hirose `DM3AT-SF-PEJM5`) | SMD Top-Mount | Fab SMT (Top) | All fine-pitch connectors fab-soldered |
| `D3, D4, D5` | Orange (`65C02`), Blue (`Z80`), Green (`USB-H`) LEDs | `0603` SMD | Fab SMT (Top) | Live CPU & accessory host activity indicators |
| **`J_ESP`** | Harwin `M20-9990446` `1×4` ESP32 UART Header | THT `2.54 mm` | **User (`DNP`)** | **Required:** the only way to program the ESP32 |
| `J_DBG, J_SWD` | `1×8` Bus Probe (Harwin `M20-9990846`) & `1×3` `RP2350B` SWD (Harwin `M20-9990346`) Headers | THT `2.54 mm` | **User (Optional `DNP`)** | Optional bring-up headers |
