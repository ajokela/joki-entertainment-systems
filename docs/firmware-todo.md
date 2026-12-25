# JES-01 firmware: what is still open (2026-12-23)

**None of these points stops the board order.** Each one is fixed in firmware, and the boards already have every connection the fixes need. Three of them show up on the first day: the HDMI picture breaks because sound packets are switched on (1), Z80 programs start wrong and a good Z80 can fail the self-test (2), and the self-test text never appears (3). Fix those three before the first power-on, or a good board will look like a bad one.

Nothing here was measured on a board, because none has been made yet. Points 1, 5 and 6 are calculated, point 2 is simulated, and point 4 rests on estimated times. The others were read in the code and in reference documents. Each point says which.

Paths are inside `firmware/` in the repo. Build everything with `make fw-all` before you flash.

## Before the first power-on

### 1. HDMI loses the picture because sound packets are on
- **What goes wrong:** One HDMI line lasts 31.75 us, which is 3810 clocks at 120 MHz. The interrupt that prepares the next line needs about 5200 instructions when it also builds a sound packet. It does that on almost every line, even in silence, because the main loop always keeps the sound buffer filled. The monitor loses the picture. Core 1 gets no time for anything else, so the controllers, the ESP32 link and the USB host stop, and core 0 hangs in `pause_core1_ipc()` at the next card scan or game start. It looks like a dead HDMI circuit.
- **Where:** `rp2350_console/src/hstx_hdmi.c`, `hstx_dma_irq_handler()` and `build_hdmi_scanline()`. The slow part is in `rp2350_console/src/jes_hdmi_audio.c`.
- **For the first picture:** set `emit_audio` to `false` in `build_hdmi_scanline()`. A line then needs 1500 to 2600 instructions. Nothing else waits for the sound buffer to empty.
- **Fix:** build the sound packets outside the interrupt, with lookup tables, into a queue of finished 44-word blocks. Send the pixels from the frame buffer with DMA control blocks and let the hardware double them, so that the interrupt only swaps pointers.
- **How it was found:** calculated. Two separate counts of the real code in an emulator gave 5178 and 5195 instructions.

### 2. The Z80 loses the first byte of every program
- **What goes wrong:** After a reset the firmware asks the Z80 for the bus and gives it 16 clocks with the data lines floating. The Z80 finishes its first instruction read before it lets go of the bus, so it takes the first byte from floating lines and later goes on at address 0001. Programs that start with a jump crash. Some others may run by luck. On console Rev 0.9 the pull-ups on the data lines turn that byte into `FF`, an `RST 38h` that sends the Z80 to address 0038 first. This hits `.sms`, `.jez`, the Z80 computer, the TI-85 and co-op games. The self-test can call a good Z80 bad for the same reason, so do not take that result at face value.
- **Where:** `rp2350_console/src/mcp23s17.c`, `jes_mcp_pulse_reset()` and `jes_mcp_pulse_z80_reset()`, which both call `jes_mcp_park_z80_busack()`. The floating clocks come from `hw_pulse_z80_clk()` in `main_console.c`.
- **Fix:** If the Z80 runs next, set `BE_6502` to 0 and `Z80_BUSRQ_N` to 1 before `Z80_RESB` goes high, and go straight into the bus loop without parking. If the 65C02 runs next, answer the park clocks from memory with `hw_step_z80_bus_tstate()` instead of `hw_pulse_z80_clk()`. The self-test (`jes_selftest.c`) needs the same change and must answer from its own test program, because it runs before `jes_mcp_set_z80_service_cb()` is called.
- **Also:** the simulated Z80 in `rp2350_console/tests/test_console_fw.c` gives up the bus without reading an instruction first, so the test does not see this. Make it read one.
- **How it was found:** simulated, with a transistor-level model of the older NMOS Z80 running this exact sequence. Zilog's manual agrees: a bus request is only honoured at the end of the current machine cycle.

### 3. The self-test result never appears
- **What goes wrong:** The self-test prints its line once, right after the start. Text for the USB serial port is thrown away until a PC has opened the port, so this line is always lost, and so is the PSRAM error message before it. The bring-up guide (section 1, step 4) tells you to read this line. Until this is fixed, a missing line says nothing about the board.
- **Where:** `rp2350_console/src/main_console.c`, `run_hw_bringup_selftest()`, and `rp2350_console/src/jes_usb_cdc.c`, `jes_cdc_out_chars()`.
- **Fix:** keep the result in a static variable, print it each time `tud_cdc_connected()` changes from false to true, and show it in the on-screen menu. In the first builds, also call `tud_task()` for up to 3 seconds to wait for a terminal before the test prints.
- **How it was found:** read in the code.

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

### 6. Docks and wired controllers on J_ACC hardly work
- **What goes wrong:** The USB host for `J_ACC` is software on core 1, and the HDMI interrupt cuts into it every 31.75 us for 12 us or more, even without sound. A 64-byte USB packet takes about 45 us, so an interrupt always falls inside it. Bytes are lost and the answer goes out too late. Docks and wired controllers will rarely connect, and reading a cartridge into the console fails. The docks have their own USB connection and still work on a PC, so test them there first.
- **Where:** `rp2350_console/src/jacc_pio_usb.c`, `jacc_pio_usb_init()`, called on core 1 by `core1_media_and_ipc_entry()` in `main_console.c`; `hstx_hdmi.c`, which gives the HDMI interrupt the highest priority.
- **Fix:** the full fix for point 1 also solves this if the interrupt gets well under 1 us. Otherwise run `jacc_pio_usb_init()` and `tuh_task()` on core 0, where the processor clocks can pause for a USB packet.
- **Also:** `jacc_pio_usb.c` prints its messages about plugged-in devices on core 1. When a terminal is open, the print routine then calls `tud_task()` there while core 0 calls it too, and TinyUSB does not protect itself against that. With the USB host on core 0 this is solved as well. With the fix from point 1, let core 0 print these messages.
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

- `rp2350_console/src/hstx_hdmi.c`, `jes_hstx_hdmi_init()`: set the eight HDMI pins to 12 mA (`gpio_set_drive_strength()`). At the 4 mA they start with, a weak chip gives 0.36 V where HDMI asks for at least 0.40 V. At 12 mA it is at least 0.44 V.
- `cart_dock/src/dock_hal_rp2350.c`: wait 75 cycles (500 ns) instead of 55 before each read. The pull-ups on the data lines need up to about 110 ns to finish a weak "1" (5.5 V supply, 60 pF on the line), and a 250 ns ROM leaves 107 ns of today's 367.
- `cart_dock/src/dock_protocol.c`, `id.hw_rev`: it still reports NES Rev 0.3 and SMS Rev 0.4. The boards are now Rev 0.5 and Rev 0.6. Nothing depends on it.
- `rp2350_console/include/jes_board_rev04.h` still says Rev 0.7 and a pure 3.3 V bus. Only the comments are out of date.
- `rp2350_console/src/jes_selftest.c`: the label `U1B_Z80_3V3` is out of date. The Z80 runs at 5 V since console Rev 0.8. The test itself is still right.

## Where the documents promise more than the firmware does
- `README.md` names the mappers MMC5 and VRC. The firmware knows 0, 1, 2, 3, 4 and 7.
- `README.md` and `phase0-spec.md` say the Z80 gets its share on every scanline in co-op mode. The firmware does it every 8 lines.
- `phase0-spec.md` describes processor clocks from PIO, and picture and sound on core 1. Today core 0 does both in software. This becomes true with point 5.
