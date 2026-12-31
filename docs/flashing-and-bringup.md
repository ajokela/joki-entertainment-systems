# JES Phase 0 — Flashing & Day-1 Hardware Bring-Up Guide

This guide walks through bringing up all three JES Phase 0 boards safely in order: the **Console Motherboard (Rev 0.9)**, the **NES 72-Pin Cart Dock (`JES-DN72` Rev 0.6)**, and the **SMS 50-Pin Cart Dock (`JES-DS50` Rev 0.6)**.

---

## 0. Pre-Power Visual & Continuity Checks (Before Plugging In USB-C)

1. Visually inspect the PCBA from PCBWay (especially `U6` AP63200WU-7 buck regulator with its divider `R73` 196 kΩ / `R74` 62 kΩ, `U5` APS6404L-3SQR-SN PSRAM, `U2` RP2350B QFN-80, `U3` ESP32-WROOM-32E, and `J_HDMI`).
2. With a multimeter in continuity/resistance mode (no power connected):
   - Check **`+5V` to `GND`**: should **not** be shorted (expect >1 kΩ after cap charge).
   - Check **`+3V3` to `GND`**: should **not** be shorted (expect >200 Ω).
   - On the console measure the resistance across **`R74`** (62 kΩ, just above `U6`): about **47 kΩ** is right. About 62 kΩ means `R73` is not connected: **do not plug the board in**, because `U6` would then put about 5 V on the 3.3 V chips. About 196 kΩ or more means `R74` is not connected.
   - On the docks also check **`+5V_CART` to `GND`** across `C5`: about 1 kΩ is right. That is the resistor that drains the cartridge supply (`R21` on the NES dock, `R22` on the SMS dock), not a short.
3. Solder the two 40-pin DIP sockets (`U1A` W65C02S and `U1B` Z84C00, Assmann `A 40-LC-TT`) and the 1×4 `J_ESP` pin header (`GND`, `IO0`, `RXD0`, `TXD0`). The 1×3 `J_SWD` header (`SWCLK`, `GND`, `SWDIO`) is optional. **Leave both CPUs out of their sockets for the first power-on check.**
   - `J_ESP` is required: it is the only way to program the ESP32, and PCBWay does not fit it. Each console needs one 1×4 `2.54 mm` pin header (for example Harwin `M20-9990446`). You also need a 3.3 V USB serial adapter for section 2.
   - `J_SWD` takes a Raspberry Pi Debug Probe and has the same pin order on all three boards. With the board unplugged, connect the probe's **`D`** port with its 0.1-inch female cable: `SC` (orange) to pin 1 `SWCLK`, `GND` (black) to pin 2, `SD` (yellow) to pin 3 `SWDIO`.
4. Plug a 5 V USB-C cable into `J_USB` (power/debug) and verify `+3V3` measures **3.24–3.45 V** on the console (3.33 V nominal) or **3.25–3.35 V** on the docks, `+1V1` measures about **1.1 V** across `C3` (output capacitor of the RP2350B core regulator; `C7` on both docks), and the green power LED lights. Also measure pin 11 of the empty `U1B` socket against `GND`: it must read the same as the 5 V rail. Unplug USB-C and seat `U1A` (`W65C02S6TPG-14`, notch toward pin 1) and `U1B` (`Z84C00`, notch toward pin 1).
   - Use a supply that measures 5.0 to 5.2 V. `U13`, the HDMI 5 V switch, is rated for up to 5.2 V and turns itself off somewhere above 5.3 V. If the picture drops out, measure the 5 V rail first. The Z80 runs from the same rail and needs at least 4.5 V at its pins.

---

## 1. Flash the Console RP2350B (`jes_phase0_console.uf2`)

1. Hold the **`BOOTSEL`** tactile button while plugging `J_USB` into your Mac/PC (or tap `RESET` while holding `BOOTSEL`).
2. The `RP2350` mass-storage drive appears. Copy the compiled firmware onto it:
   ```bash
   cp firmware/rp2350_console/build/jes_phase0_console.uf2 /Volumes/RP2350/
   ```
   *(Or flash via `picotool load -f -x firmware/rp2350_console/build/jes_phase0_console.uf2`.)*
3. Immediately open the USB-C debug serial console (`JES Phase 0 Console (Debug CDC)`):
   ```bash
   screen /dev/cu.usbmodem* 115200
   ```
4. Read the bring-up self-test line. The console sends it each time a terminal opens the port, and the hardware menu (Home button) shows the short form:
   ```text
   [JES SELFTEST] PASS | U5_PSRAM=1(ID=0D/5D) U10_MCP=1 U11_AP2171=1 U1A_65C02=1(0x5A) U1B_Z80_3V3=1(0xC3) Z80_IO=1(0xC3)
   ```
   - `U5_PSRAM=1(ID=0D/5D)`: AP Memory 8 MB QSPI PSRAM initialized in QPI mode and passed uncached 8 MB pattern test.
   - `U10_MCP=1` / `U11_AP2171=1`: MCP23S17 bus arbiter responds on SPI1 and `J_ACC` 5 V switch has no overcurrent fault.
   - `U1A_65C02=1(0x5A)`: Physical W65C02S executed real machine code (`LDA #$A5; EOR #$FF; STA $0200`).
   - `U1B_Z80_3V3=1(0xC3)` / `Z80_IO=1(0xC3)`: Physical CMOS Z84C00 ran correctly on both memory and I/O cycles. *(The label dates from Rev 0.7. Since Rev 0.8 the Z80 runs at 5 V.)*

---

## 2. Flash the Console ESP32-WROOM-32E (`jes_esp32_coproc_merged.bin`)

The ESP32 comes from the factory without the JES firmware and can only be programmed through `J_ESP`, the first time and for every later update.

Connect a **3.3 V** USB-to-UART adapter (never 5 V logic!) to `J_ESP`:
- `J_ESP Pin 1` → Adapter `GND`
- `J_ESP Pin 3 (ESP_RXD0)` → Adapter `TX`
- `J_ESP Pin 4 (ESP_TXD0)` → Adapter `RX`
- Jumper **`J_ESP Pin 2 (ESP_IO0)` to `GND`** before applying USB-C power to `J_USB` so the ESP32 boots into its ROM serial bootloader.

Flash the single merged 8 MB image with `esptool.py`:
```bash
esptool.py --chip esp32 --port /dev/cu.usbserial-* --baud 460800 \
  write_flash 0x0 firmware/esp32_coproc/build/jes_esp32_coproc_merged.bin
```
Remove the `ESP_IO0` jumper and power-cycle the console. The blue `BT_LED` (`D2`) will blink at 2.5 Hz to indicate Bluepad32 pairing is active.

---

## 3. Prepare microSD & Pair Your 8BitDo SN30 Pro

1. Format a microSD card as **FAT32** and create `/roms/` (and optionally `/saves/`).
2. Copy the 5 built-in JES/SMS test ROMs from `sdcard/roms/` plus any `.nes` / `.sms` dumps into `/roms/`, and insert the card into the console's microSD slot.
   - **Micronix (optional):** download [`Micronix 2.0.mnx.gz`](https://jes.quest/roms/Micronix%202.0.mnx.gz), unpack it with `gunzip`, and copy the `.mnx` file into `/roms/` too. You need a Bluetooth keyboard, a USB keyboard on `J_ACC`, or a PC with a serial terminal on `J_USB`. Type `sync` before you leave it.
3. Connect an HDMI cable from `J_HDMI` to a TV/monitor — you should see the 640×480p60 **JES Boot Menu** with crisp 48 kHz HDMI audio. *If there is no picture, `firmware-todo.md`, point 1, says how to try it without sound.*
4. Put your **8BitDo SN30 Pro (Hall Effect)** into pairing mode:
   - Press **Start + Y** (Switch mode, recommended) or **Start + B** (D-Input), then hold the top **Pair** button until the LEDs cycle.
   - Wait 2–5 seconds: the controller gives a short rumble confirmation, its Player 1 LED lights, and `BT_LED` turns solid blue.
   - **Controls:** D-pad/stick navigates; physical **A** = NES A / confirm; **B** = NES B / cancel; **Home** = Hardware System Menu OSD (freezes both CPUs cleanly); hold **Select + Start** for 0.75 s = hard reset back to the BIOS menu.
   - **Re-pairing:** Short-press `SW2` (`BT_PAIR`) on the console (or toggle **Pair Bluetooth Controller** in the Home OSD); hold `SW2` for 5 seconds to clear all stored Bluetooth keys.

---

## 4. Flash the NES & SMS Cartridge Reader Docks

1. Hold `BOOTSEL` on the dock while plugging its USB-C port into your Mac/PC.
2. Copy the matching UF2 onto `/Volumes/RP2350/`:
   - NES 72-pin Dock: `firmware/cart_dock/build/jes_nes_cart_dock.uf2`
   - SMS 50-pin Dock: `firmware/cart_dock/build/jes_sms_cart_dock.uf2`
3. Test standalone on Mac/PC first before plugging into `J_ACC`:
   ```bash
   python3 tools/jes_cart_tool.py info
   python3 tools/jes_cart_tool.py dump-rom -o game.nes
   ```
4. Plug the dock into the console's **`J_ACC`** USB-C port, insert a cartridge, press **Home** on your controller, and select **`LOAD CARTRIDGE (J-ACC READY)`** — the dock powers the cartridge while it streams PRG/CHR/SRAM into JES PSRAM (about 1 second for a 40 KB game, about 5 seconds for 256 KB), powers the cartridge safely back off, and launches it directly on physical 65C02 / Z80 silicon. *With today's firmware a dock rarely connects here (`firmware-todo.md`, point 6). On a Mac/PC it works on its own USB connection.*
5. Before you pull a cartridge, unplug a dock or flash it: press `READ / EJECT` and wait until the blue `CART` light is off. If the dock loses power with a cartridge on, the cartridge lines float for about 0.1 s and a save could be damaged.

---

## Rebuilding All Firmware Targets

```bash
export PICO_SDK_PATH=/path/to/pico-sdk
export PICO_PIO_USB_DIR=/path/to/Pico-PIO-USB
export BLUEPAD32_ROOT=/path/to/bluepad32
source /path/to/esp-idf/export.sh

make test     # Host unit tests (16+13) + hardware IC/BOM/copper/origin/GPIO checks
make fw-all   # Builds Console UF2, NES/SMS Dock UF2s, and ESP32 merged BIN
```
