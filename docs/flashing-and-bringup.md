# JES Phase 0 — Flashing & Day-1 Hardware Bring-Up Guide

This guide walks through bringing up all three JES Phase 0 boards safely in order: the **Console Motherboard (Rev 0.6)**, the **NES 72-Pin Cart Dock (`JES-DN72` Rev 0.2)**, and the **SMS 50-Pin Cart Dock (`JES-DS50` Rev 0.3)**.

---

## 0. Pre-Power Visual & Continuity Checks (Before Plugging In USB-C)

1. Visually inspect the PCBA from PCBWay (especially `U6` AP63203WU-7 buck regulator, `U5` APS6404L-3SQR-SN PSRAM, `U2` RP2350B QFN-80, `U3` ESP32-WROOM-32E, and `J_HDMI`).
2. With a multimeter in continuity/resistance mode (no power connected):
   - Check **`+5V` to `GND`**: should **not** be shorted (expect >1 kΩ after cap charge).
   - Check **`+3V3` to `GND`**: should **not** be shorted (expect >200 Ω).
3. Solder the two 40-pin DIP machined sockets (`U1A` W65C02S and `U1B` Z84C00) and the optional 1×4 `J_ESP` header (`GND`, `IO0`, `RXD0`, `TXD0`). **Leave both CPUs out of their sockets for the first power-on check.**
4. Plug a 5 V USB-C cable into `J_USB` (power/debug) and verify `+3V3` measures **3.25–3.35 V** and the green power LED lights. Unplug USB-C and seat `U1A` (`W65C02S6TPG-14`, notch toward pin 1) and `U1B` (`Z84C00`, notch toward pin 1).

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
4. Reset the board and verify the bring-up self-test line:
   ```text
   [JES SELFTEST] PASS | U5_PSRAM=1(ID=0D/5D) U10_MCP=1 U11_AP2171=1 U1A_65C02=1(0x5A) U1B_Z80_3V3=1(0xC3) Z80_IO=1(0xC3)
   ```
   - `U5_PSRAM=1(ID=0D/5D)`: AP Memory 8 MB QSPI PSRAM initialized in QPI mode and passed uncached 8 MB pattern test.
   - `U10_MCP=1` / `U11_AP2171=1`: MCP23S17 bus arbiter responds on SPI1 and `J_ACC` 5 V switch has no overcurrent fault.
   - `U1A_65C02=1(0x5A)`: Physical W65C02S executed real machine code (`LDA #$A5; EOR #$FF; STA $0200`).
   - `U1B_Z80_3V3=1(0xC3)` / `Z80_IO=1(0xC3)`: Physical CMOS Z84C00 ran reliably at 3.3 V on both memory and I/O cycles! *(If a particular vintage Z80 fails at 3.3 V, 65C02 NES + JES 9-bit modes still work normally.)*

---

## 2. Flash the Console ESP32-WROOM-32E (`jes_esp32_coproc_merged.bin`)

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
3. Connect an HDMI cable from `J_HDMI` to a TV/monitor — you should see the 640×480p60 **JES Boot Menu** with crisp 48 kHz HDMI audio.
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
4. Plug the dock into the console's **`J_ACC`** USB-C port, insert a cartridge, press **Home** on your controller, and select **`LOAD CARTRIDGE (J-ACC READY)`** — the dock powers the cartridge for <0.5 s, streams PRG/CHR/SRAM into JES PSRAM, powers the cartridge safely back off, and launches it directly on physical 65C02 / Z80 silicon.

---

## Rebuilding All Firmware Targets

```bash
export PICO_SDK_PATH=/path/to/pico-sdk
export PICO_PIO_USB_DIR=/path/to/Pico-PIO-USB
export BLUEPAD32_ROOT=/path/to/bluepad32
source /path/to/esp-idf/export.sh

make test     # Host unit tests (16+12) + 93/93 hardware IC/BOM/copper/origin/GPIO checks
make fw-all   # Builds Console UF2, NES/SMS Dock UF2s, and ESP32 merged BIN
```
