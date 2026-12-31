# Joki Entertainment System (JES) — Phase 0 Dual-CPU 8-Bit Console

An original open-hardware 8-bit video game console pairing **two real through-hole static-CMOS 8-bit processors**—a **WDC `W65C02S`** (`U1A`) and a **Zilog `Z84C00` CMOS Z80** (`U1B`)—on a shared 3.3 V bus (the Z80 itself runs at 5 V, behind bus switches) arbitrated by a **Raspberry Pi `RP2350B`** (`QFN-80`) and an **`ESP32-WROOM-32E`** wireless controller & microSD co-processor.

![JES Phase 0 Dual-CPU Motherboard Isometric Render](hardware/renders/jes_phase0_finished_iso.png)

## Project Status

* **Rev 0.9 console motherboard, Rev 0.6 NES dock (`JES-DN72`) and Rev 0.6 SMS dock (`JES-DS50`): revised on 2026-12-23 after a check against the makers' documents, and again on 2026-12-24 and 25 after the finished boards were simulated and every part was checked a second time. The NES dock was changed once more on 2026-12-26, so that a cartridge goes all the way into its slot.** No JES hardware has been made or powered on yet. Everything below describes the design, the automated checks, and the desktop simulator, not tested silicon.
* KiCad 10 DRC and `hardware/verify_all_ics.py` (part of `make test`) check pinouts, BOM-to-footprint matches, copper and planes, and firmware GPIOs against the netlists. The script also compares the files for PCBWay (Gerbers, drill files, parts list, placement file, assembly drawing) with the boards, and `hardware/test_factory_files.py` damages copies of them to prove that it notices. They mostly compare the design files with each other, so a pass does not prove that a board works.
* **The `Z84C00` Z80 runs at 5 V,** inside Zilog's rated 4.5 to 5.5 V. Four `SN74CB3T3245PWR` bus switches (`U17` to `U20`) keep its signals within what the 3.3 V chips can take, `R77` to `R84` pull its eight data lines up to a safe "1", and an `SN74AHCT1G125DBVR` (`U21`) drives its clock at 5 V. Use a USB supply and cable that hold at least 4.75 V under load. Each board takes a short gulp of current when it is plugged in (its 47 µF surge filter), more than USB allows, so another device on the same small hub may drop out for a moment.
* **Not proven until boards exist:** soldering, whether a given old cartridge gives a strong enough signal (the docks need about 3 V), and whether a given 72-pin slot fits the holes (87.5 mm from the first pin to the last in one row).
* The design and code were produced with AI coding tools under the author's direction and review. Treat it as a prototype that has not been built yet, not a proven product.

## Key Capabilities

* **Four Hardware Silicon Modes (Zero Rewiring):**
  1. **NES Compatibility (`.nes`):** `W65C02S` @ `1.79 MHz` + Ricoh 2C02 PPU + 2A03 5-channel APU + Mappers `0, 1 (MMC1), 2 (UxROM), 3 (CNROM), 4 (MMC3), 7 (AxROM)`.
  2. **JES Native 9-Bit Color (`.jes`):** `W65C02S` @ `3.58 MHz` + **9-bit `RGB333` JPU (512 master colors, 256 simultaneous, 4bpp tiles, dual `64×64` parallax layers, 128 sprites / 32 per scanline, hardware DMA)** + 6-channel stereo wavetable/PCM JAPU.
  3. **Sega Master System (`.sms`) & Z80 9-Bit (`.jez`):** `Z84C00` Z80 solo (`W65C02S` tri-stated via `BE=0`) at `3.58 MHz` (`315-5124` Mode 4 VDP + `SN76489` PSG + Sega Mapper) or `4.00 MHz` native 9-bit JPU (`OTIR` streaming).
  4. **Asymmetric Dual-CPU Co-Op (`.jes` with `FLAGS[3]=1`):** Both `W65C02S` (`3.58 MHz`) and `Z84C00` (`4.00 MHz`) execute every scanline via static-CMOS time-sliced bus handoff, sharing 8 KB Dual-CPU WRAM (`65C02 $6000` ↔ `Z80 $E000`) and an 8-byte hardware mailbox (`$4138–$413F` ↔ Z80 ports `$38–$3F`).
* **HDMI Video & Digital Audio:** `640×480p60` CEA-861 + `48 kHz` 16-bit stereo LPCM over `RP2350B` `HSTX` straight-line differential pairs.
* **Bluetooth Controllers, microSD Boot Menu & USB-C Host Accessories Bus (`J_ACC`):**
  * `ESP32-WROOM-32E` (Bluepad32 BT Classic + BLE for up to 4 players) + microSD cartridge browser running on the `W65C02S` Boot BIOS.
  * Dedicated **USB 2.0 Host Accessories Type-C Port (`J_ACC`)** via `RP2350B` `PIO-USB` (`GPIO20/21`), `AP2171WG-7` 5 V 1 A current-limited host power switch, `USBLC6-2SC6` ESD protection, and `MCP23S17-E/SS` POR-safe SPI control expander (live overcurrent sensing + `65C02`/`Z80`/`USB-H` activity LEDs)—ready for wired USB-C gamepads, arcade sticks, USB keyboards (Z80 CP/M / BASIC), original NES/SMS controller adapters, and a **Smart NES (72-pin) / SMS (50-pin) Cartridge Reader Dock**.
* **PCBWay Turnkey PCBA + Hand-Soldered Twin CPUs:** Single-sided top-only SMD pick-and-place (`RP2350B`, `ESP32`, `16 MB` Flash, `8 MB` PSRAM, `MCP23S17`, `AP2171`, `SN74LVC1G08`/`1G32` Z80 refresh filter, `SN74LVC1G125` ESP32 data buffer, 4× `SN74CB3T3245` and `SN74AHCT1G125` for the 5 V Z80, 2× USB-C, HDMI, microSD); user hand-solders only the two DIP-40 sockets (`U1A` & `U1B`) and the 1×4 pin header for programming the ESP32 (`J_ESP`).

| Populated Console (Top) | PCBWay PCBA As-Delivered (`DNP` Sockets) |
| :---: | :---: |
| ![Top View](hardware/renders/jes_phase0_finished_top.png) | ![As Delivered](hardware/renders/jes_phase0_pcba_as_delivered.png) |

---

## Modular USB-C Cartridge Reader Docks (NES & SMS)

Two companion single-sided SMD desktop docks plug directly into the JES `J_ACC` USB-C Host port (or any Mac/PC as a standalone ROM & `.sav` battery-save dumper/writer). Each board uses an `RP2350B`, an `AP2171WG-7` current-limited 5 V smart cartridge power switch, and `Ioff`-isolated `SN74LXC8T245PW` 3.3 V ↔ 5 V level shifters to protect vintage CR2032 battery saves during hot-swap insertion. Every line that drives a cartridge has a 68 Ω series resistor, so old chips do not see ringing. Every data line has a 4.7 kΩ pull-up, because an old ROM only promises 2.4 V for a "1". All three boards have a surge filter behind the USB socket for cables that are already live when they are plugged in:

* **NES 72-Pin USB-C Dock (`hardware/cart_dock_nes/`, `124 × 68 mm`):** Authentic **`2.50 mm` pitch** vertical top-loading 72-pin slot, independent `PRG` + `CHR` buses (4× `SN74LXC8T245PW` + 4× `SN74LV8T574PW`), full `M2`/`CLK`/`/IRQ`/`CIRAM_A10` mirroring auto-detection for NROM, MMC1, MMC3, MMC5, VRC, and homebrew carts.
* **SMS 50-Pin USB-C Dock (`hardware/cart_dock_sms/`, `110 × 66 mm`):** Standard **`2.54 mm` pitch** vertical top-loading 50-pin US/EU Sega Master System slot (**Sullins `EBC25DCWN`**, `.200"` row spacing, `.610"` height, `3.18 mm` PC dip-solder tail) with zero-latch 1-to-1 bus routing through 6× `SN74LXC8T245PW`.

| NES 72-Pin USB-C Dock (`124 × 68 mm`) | SMS 50-Pin USB-C Dock (`110 × 66 mm`) |
| :---: | :---: |
| ![NES Cart Dock](hardware/cart_dock_nes/renders/jes_nes_dock_finished_iso.png) | ![SMS Cart Dock](hardware/cart_dock_sms/renders/jes_sms_dock_finished_iso.png) |

---

## Quick Start (macOS Desktop Simulator)

Requirements: `clang`, `sdl2` (`brew install sdl2`), `cc65` (`brew install cc65` for `ca65`/`ld65`), and `python3`.

```bash
make run
```

This builds the 32 KB `65C02` Boot Menu BIOS and all bundled original cartridges into `sdcard/roms/`, compiles the portable C chipset + SDL2 console simulator (`sim/jes_sim`), and boots straight into the microSD ROM selector:

* **`[JES] 512-Color Spectrum Lab`** — Interactive 512-color `RGB333` & JAPU synth explorer (`W65C02S`).
* **`[DUO] Dual-CPU 6502+Z80 Co-Op`** — Both CPUs running live every scanline (`Z80` real-time wavetable synth + `OTIR` upload, `65C02` 32-sprite oscilloscope & VU meters; press `Z`/`Enter` to fire a hardware `65C02 → Z80 /NMI`).
* **`[JES] Neon Horizon 512`** — Playable 9-bit dual-parallax starfighter shooter (`W65C02S`).
* **`[SMS] SMS Emerald Hill Runner`** — Authentic 32 KB `TMR SEGA` Sega Master System cartridge (`Z84C00` @ `3.58 MHz` + `315-5124` Mode 4 VDP + `SN76489` PSG).
* **`[Z80] Z80 Star Swarm 9-Bit`** — Pure `Z84C00` @ `4.00 MHz` 9-bit `RGB333` arcade shooter (`OTIR` palettes & OAM DMA).

Drop your own legally obtained `.nes` or `.sms` ROMs into `sdcard/roms/` to play them from the Boot Menu (or set `JES_EXTRA_NES_DIR` before `make run` to link a folder of `.nes` files). No commercial ROMs are included in this repository; the bundled cartridges above are all original homebrew built from source in `roms/`.

### Simulator Controls
* **D-Pad:** Arrow Keys (or any USB / Bluetooth game controller)
* **A / B:** `Z` (or `Enter`) / `X` (or `Right Shift`)
* **Select / Start (SMS Pause):** `Backspace` / `Space`
* **System Menu:** `Esc`, `Tab`, or Controller `Home/Guide`
* **Mute Audio:** `M`
* **Hardware Reset to Boot Menu:** `Cmd+R`, `F12`, `A+B+Select+Start`, or hold `Select+Start` (0.75 s)

### Bonus Mode: Texas Instruments TI-85 (`JES_CPU_MODE_TI85`, Zero Hardware Changes)

The shared Z80 chipset (`firmware/chipset/jes_chipset.c`) also implements TI-85 hardware (6.00 MHz `Z84C00`, 128 KB 8-page Port `$05` ROM, 32 KB RAM, ASIC Ports `$00–$07`, 240 Hz `IM 1` timer, 7×8 keypad matrix, and exact 2× `128×64` olive-green LCD):

```bash
# Run the built-in 100% original MIT self-test & grapher demo (.85r)
./sim/jes_sim roms/z80_ti85/jes85_grapher_demo.85r

# Or boot your own legally dumped 128 KB (131,072-byte) TI-85 ROM (v3.0A-v10.0)
./sim/jes_sim ~/Downloads/TI85.ROM
```

Press **`Q`** (`ON`) on a fresh TI-85 ROM to wake the calculator (`Mem cleared / Defaults set`), then **`F6`** (`GRAPH`) → **`F1`** (`y(x)=`) → type an equation → **`Enter`** → **`Alt`** (`2nd`) + **`F5`** (`GRAPH`). Back up your own physical TI-85 using `TiLP` + `ROM85` (`ticalc.org`) over a 2.5 mm TI-Graph Link cable; no copyrighted TI ROMs are included or linked in this repository.

### Bonus Mode: Micronix, a Unix from 1983 (`JES_CPU_MODE_MICRONIX`, Zero Hardware Changes)

The `Z84C00` can also run [Micronix 2.0](https://github.com/cm68/micronix), the Unix of the Morrow Decision I, with a C compiler, an 80-column screen and a network card. The firmware plays the rest of that computer, and a file on the microSD card is its hard disk. **[Try it in the browser](https://jes.quest/play/?cart=micronix)**, or see step 3 of [docs/flashing-and-bringup.md](docs/flashing-and-bringup.md) for the console. In the browser it reaches the internet (`ping`, `telnet`, `http`); the console's network card only reaches the console itself so far. It has run in simulation only, like everything else here, and the desktop simulator does not have it.

The disk image is not in this repository. Its licenses are listed at [jes.quest/licenses/micronix.txt](https://jes.quest/licenses/micronix.txt), and `tools/make_micronix_card.py` packs your own.

---

## Repository Structure

* [docs/phase0-spec.md](docs/phase0-spec.md) — Complete hardware pinout, shared-bus arbitration, memory/port maps, and 9-bit JPU/JAPU register specification.
* [docs/cart-docks-spec.md](docs/cart-docks-spec.md) — Hardware specification for the modular NES (72-pin) and SMS (50-pin) USB-C Cartridge Reader Docks.
* [docs/flashing-and-bringup.md](docs/flashing-and-bringup.md) — Day-1 hardware bring-up checklist, RP2350B `.uf2` & ESP32 Bluepad32 `.bin` flashing instructions, and 8BitDo pairing steps.
* [hardware/build_jes_phase0_pcb.py](hardware/build_jes_phase0_pcb.py) — Programmatic KiCad 10 4-layer PCB generator & Specctra `.dsn`/`.ses` Freerouting pipeline (`136 × 86 mm`).
* [hardware/cart_dock_nes/](hardware/cart_dock_nes/) & [hardware/cart_dock_sms/](hardware/cart_dock_sms/) — Modular USB-C Cartridge Reader Dock KiCad 10 boards, PCBWay Turnkey PCBA bundles, and 3D renders.
* [hardware/fab/pcbway/](hardware/fab/pcbway/) — JES Phase 0 PCBWay Turnkey PCBA bundle (`gerbers.zip`, `bom.csv`, `centroid_pos.csv`, `assembly_top.pdf`).
* [firmware/chipset/](firmware/chipset/) — Portable C11 chipset (`jes_chipset.c`, `cpu_65c02.c`, `cpu_z80.c`, `jes_bios_rom.h`) shared between the desktop simulator and `RP2350B` firmware.
* [firmware/cart_dock/](firmware/cart_dock/) — Unified Pico SDK (`RP2350B`) + PIO firmware for both NES 72-pin and SMS 50-pin USB-C Cartridge Reader Docks (`JECD` CRC-16 protocol, NROM/MMC1/UxROM/CNROM/MMC3/AxROM/Sega/Codemasters auto-probe, battery-save `.sav` sync) + [tools/jes_cart_tool.py](tools/jes_cart_tool.py) Mac/Linux/Windows CLI dumper.
* [firmware/rp2350_console/](firmware/rp2350_console/) & [firmware/esp32_coproc/](firmware/esp32_coproc/) — Dual-core `RP2350B` console firmware for Rev 0.7 to Rev 0.9 (dual-PLL exact clocks, `APS6404L` QMI PSRAM, `MCP23S17` Port A/B independent-reset/`~BUSACK`/`~M1`/Z80 `~NMI` dual-CPU arbiter + cold-socket `J_ACC` CC sensing, 2-channel chained SRAM `HSTX` `640×480p60` HDMI + 48 kHz L-PCM audio Data Islands, shared OSD, `Pico-PIO-USB` `J_ACC` Host) and `ESP32-WROOM-32E` Bluepad32 (up to 4 gamepads + BT keyboard) + microSD `SPI3_HOST` Mode 3 `IOMUX` IPC co-processor firmware.
* [enclosures/](enclosures/) — Parametric OpenSCAD `.scad` sources, ready-to-slice `.stl` shells (`bottom` + `top`), and 3D renders for the JES Console (twin DIP-40 showcase window) and both NES & SMS Cartridge Docks (integrated vertical cartridge alignment shrouds).
* [roms/](roms/) — `65C02` Boot Menu BIOS, native `.jes` games, and symbolic Z80 assembler producing `.jez`, Dual-CPU `.jes`, and `.sms` cartridges.
* [sim/jes_sim_sdl.c](sim/jes_sim_sdl.c) — SDL2 desktop console simulator (60 Hz video, 48 kHz adaptive-queue stereo audio, USB/BT gamepads).

Run `make test` to execute all virtual-cartridge (`16/16`), `MCP23S17`/dual-CPU/HDMI-audio/IPC/OSD console (`13/13`), and hardware IC/BOM/copper/plane/origin/GPIO parity checks, and `make fw-all` to cross-compile all four target firmware images.

---

## License

* **Software** (`firmware/`, `sim/`, `tools/`, `roms/`, and all scripts and the `Makefile`): [MIT](LICENSE)
* **Hardware** (KiCad boards, fabrication files, enclosures): [CERN-OHL-P-2.0](LICENSE-HARDWARE)
* **Media and documentation** (renders, promo video, Blender scene, docs): [CC BY 4.0](LICENSE-MEDIA)
* **80-column font** (`firmware/chipset/jes_font_8x16.h`): Spleen by Frederic Cambus, BSD 2-Clause, with its license in the file

Nintendo Entertainment System and Sega Master System are trademarks of their respective owners. JES is an independent hobby project and is not affiliated with or endorsed by Nintendo or Sega.
