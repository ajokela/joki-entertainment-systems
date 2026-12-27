# JES-01 firmware: what is still open (2026-12-26)

**None of these points stops the board order.** Each one is fixed in firmware, and the boards already have every connection the fixes need. The three that would have shown up on the first day (1, 2 and 3) were fixed on 2026-12-26: the HDMI picture that broke because of the sound packets, the Z80 programs that started wrong, and the self-test text that never appeared. They are tested in simulation only.

Nothing here was measured on a board, because none has been made yet. Points 5 and 6 are calculated, and point 4 rests on estimated times. The others were read in the code and in reference documents. Each point says which.

Paths are inside `firmware/` in the repo. Build everything with `make fw-all` before you flash.

## Before the first power-on: done

### 1. HDMI lost the picture because sound packets were on (fixed)
- **What went wrong:** One HDMI line lasts 31.75 us, which is 3810 clocks at 120 MHz. The interrupt that prepared the next line needed about 5000 instructions when it also built a sound packet, on almost every line. The monitor would have lost the picture, and core 1 would have had no time for anything else.
- **What it does now:** The DMA plays a ring of 32 prepared lines by itself, and the hardware doubles the pixels. The interrupt comes every 4 lines and has up to 28 lines (0.9 ms) to prepare new ones. If it is ever later than that, the DMA repeats old lines, which can show as a flicker, but the signal does not stop. Sound packets are built with lookup tables. One line now takes about 400 instructions with sound, or 850 in 4:3 mode, and never more than 1500.
- **Where:** `rp2350_console/src/jes_hdmi_lines.c` (new), `hstx_hdmi.c` and `jes_hdmi_audio.c`.
- **How it was tested:** `make test` plays 24 frames through a model of the DMA and the HSTX block and compares every pixel clock, with the interrupt up to 28 lines late. The instructions were counted in an emulator. The model assumes that the DMA needs at most 30 clocks to change to the next block. That has to be seen on a real chip.
- **If the picture still fails on a real board:** make `sound_packet()` in `jes_hdmi_lines.c` return `false` at once. Then there is no sound, and you know whether the sound packets are the reason.

### 2. The Z80 lost the first byte of every program (fixed)
- **What went wrong:** The Z80 always reads one instruction after a reset before it lets go of the bus. The firmware asked for the bus during the reset, so that read came from floating data lines, and the program went on at its second byte. The self-test could call a good Z80 bad for the same reason.
- **What it does now:** When the Z80 runs next, `Z80_BUSRQ_N` is 1 before the reset ends, and the first read is answered from memory. When the 65C02 runs next, the Z80 is parked as before and gets a new reset before it is used.
- **Where:** `rp2350_console/src/mcp23s17.c`, `mcp_start_z80()` and `jes_mcp_set_bus_owner()`.
- **How it was tested:** The simulated Z80 in `make test` now reads one instruction before it gives up the bus, and the old code fails that test. A transistor-level model of the older NMOS Z80 starts its program correctly with the new sequence, and not with the old one.

### 3. The self-test result never appeared (fixed)
- **What went wrong:** Text for the USB serial port is thrown away until a PC has opened the port. The self-test printed its line once, long before that.
- **What it does now:** The result is kept and sent each time a terminal opens the port. The hardware menu (Home button) shows it too: `SELF-TEST: OK`, or for example `CHECK: U10 Z80`. Messages from core 1 are now sent by core 0.
- **Where:** `rp2350_console/src/jes_selftest.c`, `jes_usb_cdc.c` and `chipset/jes_osd.c`.
- **How it was tested:** `make test`, with a terminal that opens late, reads slowly, closes and opens again.

## Before you play

### 4. Commands to the ESP32 can get lost, and a lost one can cut a save short
- **What goes wrong:** No wire tells the console that the ESP32 is ready, and the console sends each command only once. A command that follows right after a short answer can arrive while the ESP32 is still getting ready for it. The console gives up after about 0.6 seconds. The game list is then empty or too short although the card is fine, because `esp_ipc_scan_and_load_dir()` still reports success.
- **Saves:** they are less likely to be hit, because the console first works out a checksum for about 0.6 ms. The damage is worse, though. `backend_write_sav()` empties the old save file when the first 2 KB arrive, and `save_active_wram_hw()` ignores the result. If a later part gets lost, the save on the card is cut short and no message appears.
- **Where:** `rp2350_console/src/esp32_ipc_client.c`, `esp_ipc_cmd()` and `esp_ipc_scan_and_load_dir()`; `rp2350_console/src/main_console.c`, `save_active_wram_hw()`; `esp32_coproc/src/jes_esp_ipc.c`, `jes_esp_slave_handle_rx()`; `esp32_coproc/src/main_esp32.c`, `backend_write_sav()`.
- **Fix:** wait at least 250 us before each command. If the ESP32 answers with its idle `POLL_PADS` frame, send the same command again with the same sequence number, and let the ESP32 repeat its stored answer for a number it has already done. Return false when the game list stops early. For saves, check the result, show a message when it failed, and write to a second file that replaces the old one only when all parts have arrived.
- **How it was found:** read in the code. The times are estimates: 10 to 20 us between a short answer and the next command, and 40 us or more until the ESP32 is ready again.

### 5. Games run too slow
- **What goes wrong:** Core 0 makes the clocks of both processors in software and also draws every line. One Z80 clock takes about 57 system clocks. There is time for 33 in Master System games, 30 at 4.00 MHz and 20 in TI-85 mode. One 65C02 read takes about 55 plus the memory access. There is time for 67 at 1.79 MHz and 33 at 3.58 MHz. Games run slow and the sound does not keep up. Nothing is damaged, because both processors can wait as long as needed.
- **Where:** `rp2350_console/src/main_console.c`, `run_physical_65c02_cycles()`, `hw_step_z80_bus_tstate()` and the main loop; `rp2350_console/src/mcp23s17.c`, `jes_hw_z80_handle_iorq_read()`.
- **Fix:** let PIO make `PHI2` and `Z80_CLK` and read the bus: one PIO block for GPIO0 to GPIO31 and one with base 16 for the address pins GPIO32 to GPIO47. Move the drawing off core 0. Do not read `~M1` over SPI on every `IN`: `~IORQ` falls after a rising clock edge for `IN` and after a falling edge for an interrupt acknowledge, which tells them apart. Keep `PHI2` high for at least 62 ns and low for at least 63 ns, WDC's limits at 3.3 V. The comments in the code quote the 5 V ones. Read the 65C02's write data at least 70 ns after `PHI2` rises: today it is 50 to 66 ns, and at WDC's 3.3 V limits, with the bus switches on the same lines, the data is ready after 51 to 61 ns. Until PIO does this, change `7u` to `10u` in the write branch of `run_physical_65c02_cycles()`.
- **Start with:** 65C02 games at 1.79 MHz, which have the most time.
- **How it was found:** calculated. 23 of the 57 clocks are fixed waits in the code, the other 34 are an estimate. The limits and clock edges were read in the WDC and Zilog documents.

### 6. Docks and wired controllers on J_ACC: try them early
- **What went wrong:** The USB host for `J_ACC` is software on core 1, and the HDMI interrupt cut into it on every line. A 64-byte USB packet takes about 45 us, so bytes were lost and answers went out too late.
- **What it does now:** With the fix for point 1, the HDMI interrupt has a lower priority than the USB timer and can no longer cut into a packet. This should solve it, but no test covers it, because the USB host itself is not simulated. The docks also have their own USB connection and work on a PC, so test them there first.
- **If it still fails:** run `jacc_pio_usb_init()` and `tuh_task()` on core 0, where the processor clocks can pause for a USB packet.
- **Speed:** the library moves at most one 64-byte packet per millisecond. Even when everything works, the console needs about 1 second to load a 40 KB game from a dock and about 5 seconds for a 256 KB game.
- **How it was found:** calculated, from the source code of the Pico-PIO-USB library. It must answer within 2 to 7 bit times, has room for 8 bytes, and gives up after 3 tries.

## Cartridge docks

### 7. NES dock: MMC1 games are read wrong
- **What goes wrong:** The MMC1 chip ignores a write that comes directly after another write. The firmware sends five writes in a row, so the chip never gets the bank number. Every 16 KB bank reads as the same one, and the save RAM is not switched on or off. The detection code reads in between, so the game is recognised and then read wrong.
- **Where:** `cart_dock/src/nes_reader.c`, `mmc1_reset()` and `mmc1_write_reg()`.
- **Fix:** call `hal->nes_prg_read(0x8000u)` before every `hal->nes_prg_write()` in both functions. Add the rule to the simulated MMC1 in `cart_dock/tests/test_cart_docks.c`, which does not know it today.
- **How it was found:** read in the code and on nesdev, where somebody also saw it in a bench test of a real chip. Not tried with a cartridge.

### 8. NES dock: saves of SNROM games may not be found
- **What goes wrong:** SNROM boards have a second switch for the save RAM: bit 4 of the CHR bank register. The firmware never sets it for these boards. If the bit happens to be 1 after power-on, the save cannot be read, and writing one back does nothing.
- **Where:** `cart_dock/src/nes_reader.c`, `nes_enable_wram()`, mapper 1.
- **Fix:** do point 7 first. Then, after the reset write, write 0x0C to `$8000` and 0x00 to `$A000`, `$C000` and `$E000`.
- **How it was found:** read in the code and on nesdev. Not tried with a cartridge.

### 9. SMS dock: /CE stays high when the bank registers are written
- **What goes wrong:** A real console holds `/CE` low for every memory access. The dock leaves it high from `$C000` up, where the bank registers are. A cartridge that looks at `/CE` would ignore every bank change, so only the first 32 KB would read right and its save could not be reached.
- **Where:** `cart_dock/src/dock_hal_rp2350.c`, `sms_assert_region_enables()`.
- **Fix:** call `gpio_put(SMS_PIN_CE_N, 0)` for every address. Keep `/MC-F` low from `$C000` up, as it is now.
- **How it was found:** read in the code and in the signal list on SMS Power. Nobody has shown which cartridges need it, so the effect is not proven.

## Too small to matter, do them when you have the file open
- `rp2350_console/src/main_console.c`, `pause_core1_ipc()`: when core 0 lets core 1 go on, also wait until `g_core1_ipc_paused` is false again. Otherwise a second pause right after the first can take the old answer while core 1 starts one more controller poll. The gap is a few instructions long and never showed in the simulation.
- `rp2350_console/src/esp32_ipc_client.c`, `esp_ipc_cmd()`: round the transfer lengths up to a multiple of 4 and make the two buffers fit, as Espressif asks. Today only padding can get lost.
- `esp32_coproc/sdkconfig.defaults.esp32`: replace `CONFIG_XTAL_FREQ_AUTO=y` with `CONFIG_XTAL_FREQ_40=y`. The module always has a 40 MHz crystal, so there is no need to guess it at every start.
- `cart_dock/src/dock_hal_rp2350.c`: wait 75 cycles (500 ns) instead of 55 before each read. The pull-ups on the data lines need up to about 110 ns to finish a weak "1" (5.5 V supply, 60 pF on the line), and a 250 ns ROM leaves 107 ns of today's 367.
- `cart_dock/src/dock_protocol.c`, `id.hw_rev`: it still reports NES Rev 0.3 and SMS Rev 0.4. The boards are now Rev 0.5 and Rev 0.6. Nothing depends on it.
- `rp2350_console/include/jes_board_rev04.h` still says Rev 0.7 and a pure 3.3 V bus. Only the comments are out of date.
- `rp2350_console/src/jes_selftest.c`: the label `U1B_Z80_3V3` is out of date. The Z80 runs at 5 V since console Rev 0.8. The test itself is still right.

## Where the documents promise more than the firmware does
- `README.md` names the mappers MMC5 and VRC. The firmware knows 0, 1, 2, 3, 4 and 7.
- `README.md` and `phase0-spec.md` say the Z80 gets its share on every scanline in co-op mode. The firmware does it every 8 lines.
- `phase0-spec.md` describes processor clocks from PIO, and picture and sound on core 1. Today core 0 does both in software. This becomes true with point 5.
