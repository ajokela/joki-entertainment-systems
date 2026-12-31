# JES-01 firmware: what is still open (2026-12-31)

**None of these points stops the board order.** Each one is fixed in firmware, and the boards already have every connection the fixes need. The three that would have shown up on the first day (1, 2 and 3) were fixed on 2026-12-26: the HDMI picture that broke because of the sound packets, the Z80 programs that started wrong, and the self-test text that never appeared. They are tested in simulation only. The saved games (4), the game speed (5) and the NES dock (7 and 8) followed on the same day. Micronix (10) is new since 2026-12-31.

Nothing here was measured on a board, because none has been made yet. Points 5 and 6 are calculated, and the times in point 4 are estimates. The others were read in the code and in reference documents. Each point says which.

Paths are inside `firmware/` in the repo. Build everything with `make fw-all` before you flash.

## Before the first power-on: done

### 1. HDMI lost the picture because sound packets were on (fixed)
- **What went wrong:** One HDMI line lasts 31.75 us, which was 3810 clocks at the 120 MHz of that time. The interrupt that prepared the next line needed about 5000 instructions when it also built a sound packet, on almost every line. The monitor would have lost the picture, and core 1 would have had no time for anything else.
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

### 4. Saved games could get lost on the way to the microSD card (fixed, not tried with a real card)
- **What went wrong:** No wire tells the console that the ESP32 is ready, and the console sent each command only once. One that came too early was lost. In a simulation with estimated times, the game list stayed empty and every save failed. Most of the failed saves left a file that was cut short, because the old one was emptied first. The console ignored the result, so the player saw nothing.
- **It could also happen when loading:** if a save could not be read, the game started blank and later wrote that over the good save. The same was true for the save inside a cartridge in a dock.
- **What it does now:**
  - The console waits before each command and sends it again when there is no answer, with a longer pause each time. The ESP32 keeps its last answer, so nothing is done twice.
  - A new save goes to a second file (`.tmp`). The old one is only replaced when all parts have arrived and the checksum is right, and the result is read back. After a power cut, either the old or the new save is there, and it is whole.
  - If the card was taken out, the console looks for the game again before it saves, so the save cannot end up with another game.
  - When a save fails, the game stays open and the menu says `NOT SAVED: CHECK THE MICROSD CARD`. The player can try again or choose `LEAVE WITHOUT SAVING`. A game whose save cannot be read does not start. If the file is damaged for good, it has to be deleted on a PC.
- **Where:** `rp2350_console/src/esp32_ipc_client.c`, `main_console.c` and `jacc_cart_bridge.c`; `esp32_coproc/src/jes_esp_ipc.c`, `jes_esp_save.c` (new) and `main_esp32.c`; the rules are in `common/jes_ipc_proto.h`.
- **How it was tested:** `rp2350_console/tests/test_saves.c` runs the code of both chips with a link that loses and damages frames, and a simulated card that is taken out, swapped, full or broken, or loses power at any step of a save. The part of `main_esp32.c` that talks to the real card was only compiled.
- **Flash both chips together.** An older ESP32 firmware does not know the new save command, so every save would fail (with the message).
- **Look at this first on a real board:** save, take the card out and save again. The message must appear, and with the card back in, the next try must work.

### 5. Games ran too slow (NES and Master System fixed, not measured on a chip)
- **What went wrong:** Core 0 made the clocks of both processors in software, drew every line and made the sound. A game line lasts 63.6 us. Drawing alone took 9,400 to 27,700 instructions per line, more than the whole time there is. The processor loops were too slow as well, and some of their pulses were shorter than WDC allows at 3.3 V.
- **What it does now:**
  - Both cores draw. They take lines from one queue, and the drawing code needs 3,000 to 4,700 instructions per line. Sound takes 400 to 1,300 instead of 740 to 3,100.
  - The processor loops look memory up in a table of 2 KB blocks, and do not look at a signal when it cannot change. `~M1` is read over SPI only when an interrupt is possible.
  - Every clock pulse keeps the limits in the WDC and Zilog data sheets. The waiting times are counted so that a better compiler cannot make them too short.
  - The system clock is 144 MHz instead of 120. The chip is rated for 150.
  - When there is not enough time, the processors get fewer cycles and the picture and the music stay at full speed. NES and Master System programs count cycles, so they always get all of them.
- **What to expect:** calculated from the compiled code, with room for sound but not for slow reads from the PSRAM.

| Program | Time needed | Processor speed |
|---|---|---|
| NES (65C02 at 1.79 MHz) | 56 % | full |
| Master System (Z80 at 3.58 MHz) | 77 % | full |
| `.jez` games (Z80 at 4 MHz) | 84 % | full |
| `.jes` games (65C02 at 3.58 MHz) | 94 % | full, but close to the limit |
| TI-85 (Z80 at 6 MHz) | 119 % | about 80 % |
| Both processors (`Dual-CPU 6502+Z80 Co-Op.jes`) | 168 % | about half |
| Micronix (Z80 at 4 MHz), slow PSRAM reads included | 93 to 103 % | 3.9 to 4 MHz |

- **Where:** `rp2350_console/include/jes_bus_loops.h`, `jes_pace.h` and `jes_painter.h`, `rp2350_console/src/jes_painter.c` and `main_console.c`, `chipset/jes_draw.h`.
- **How it was tested:** `make test` runs both loops against models of the processor pins with the limits from the data sheets, once as fast as the chip could ever run them and once with random delays, and compares all memory with a second console. The drawing was compared with the old code on more than a million random lines. In the emulator, the program for both processors still moves in every frame at half speed.
- **Look at this first on a real board:** the hardware menu (Home button) shows `SPEED`, `CPU` and `TIME USED`. If `SPEED` is under 100 % in a NES or Master System game, this point is not done.
- **If more speed is needed:** let core 1 make the sound, which saves about 1,000 clocks per line, or copy small games from the PSRAM to the internal memory. After that, PIO state machines would have to make the clocks.

### 6. Docks and wired controllers on J_ACC: try them early
- **What went wrong:** The USB host for `J_ACC` is software on core 1, and the HDMI interrupt cut into it on every line. A 64-byte USB packet takes about 45 us, so bytes were lost and answers went out too late.
- **What it does now:** With the fix for point 1, the HDMI interrupt has a lower priority than the USB timer and can no longer cut into a packet. This should solve it, but no test covers it, because the USB host itself is not simulated. The docks also have their own USB connection and work on a PC, so test them there first.
- **If it still fails:** run `jacc_pio_usb_init()` and `tuh_task()` on core 0, where the processor clocks can pause for a USB packet.
- **Speed:** the library moves at most one 64-byte packet per millisecond. Even when everything works, the console needs about 1 second to load a 40 KB game from a dock and about 5 seconds for a 256 KB game.
- **How it was found:** calculated, from the source code of the Pico-PIO-USB library. It must answer within 2 to 7 bit times, has room for 8 bytes, and gives up after 3 tries.

## Cartridge docks

### 7. NES dock: MMC1 games were read wrong. Fixed, not tried with a cartridge
- **What went wrong:** The MMC1 chip ignores a write that comes directly after another write. The firmware sent five writes in a row, so the chip never got the bank number. Every 16 KB bank would have read as the same one.
- **What it does now:** `mmc1_write()` in `cart_dock/src/nes_reader.c` puts one read before every write. No board change is needed, because the RP2350 drives M2, R/W and /ROMSEL itself.
- **How it is tested:** the simulated MMC1 in `cart_dock/tests/test_cart_docks.c` now ignores such writes too. The old code fails there, the new code reads every bank right.
- **How it was found:** read in the code and on nesdev, where somebody also saw it in a bench test of a real chip.

### 8. NES dock: saves of SNROM games might not have been found. Fixed, not tried with a cartridge
- **What went wrong:** SNROM boards (Zelda, Metroid, Final Fantasy) have a second switch for the save RAM: bit 4 of the CHR bank register. The firmware never set it. If the bit happened to be 1 after power-on, the save could not be read, and writing one back did nothing.
- **What it does now:** `nes_enable_wram()` clears the bit in both CHR banks before it switches the save RAM on.
- **How it is tested:** two simulated SNROM cartridges start with the bit set. With only point 7 fixed, their saves are still not found.

### 9. SMS dock: /CE stays high when the bank registers are written
- **What goes wrong:** A real console holds `/CE` low for every memory access. The dock leaves it high from `$C000` up, where the bank registers are. A cartridge that looks at `/CE` would ignore every bank change, so only the first 32 KB would read right and its save could not be reached.
- **Where:** `cart_dock/src/dock_hal_rp2350.c`, `sms_assert_region_enables()`.
- **Fix:** call `gpio_put(SMS_PIN_CE_N, 0)` for every address. Keep `/MC-F` low from `$C000` up, as it is now.
- **How it was found:** read in the code and in the signal list on SMS Power. Nobody has shown which cartridges need it, so the effect is not proven.

## Micronix

### 10. Micronix runs from the microSD card (new, not tried on a board)
- **What it is:** Micronix is the Unix of the Morrow Decision I from 1983. The Z80 on the board runs it, and the firmware plays the rest of that computer: the memory switching of its processor card, the interrupts and serial ports, and the hard disk. No board change is needed. It is the same code that runs on [jes.quest](https://jes.quest/play/?cart=micronix).
- **How to use it:** `flashing-and-bringup.md`, step 3.
- **The hardest part:** a `HALT` instruction is a system call in Micronix, but the same byte can also be data. The board has no quick signal for that. So the firmware holds the clock high for 85 ns and looks whether `~MREQ` has gone away. After an instruction it has, after data it has not.
- **The disk:** the ESP32 reads and writes sectors in the `.mnx` file. 1.25 MB of PSRAM keep what was read. Every write goes to the card at once, but Micronix itself waits a while before it writes, so type `sync` before you leave. Leaving, a reset and a power cut are all the same to it.
- **The screen:** 80 columns and 24 lines at 640x480. There is not enough memory for such a picture, so core 1 draws each line just before the HDMI output needs it. The same text goes to the USB serial port, and what a PC sends there counts as typed.
- **The network:** Micronix finds a network card with eight sockets, as its own `NET.md` describes it. `netstat` and `rcp` came with Micronix. `ping`, `telnet` and `http` are new and need two small additions to the card, a ping and a name lookup. On the web page the card reaches the internet through the relay that the JES-68K already uses (`jes_netwire.c` does the TCP). **On the console it only reaches itself (127.0.0.1) for now.** The ESP32 has Wi-Fi, but its firmware does not carry network traffic yet.
- **Where:** `chipset/jes_micronix.c`, `jes_netcard.c` and `jes_term80.c` (`jes_netwire.c` is for the web page only); `rp2350_console/include/jes_bus_loops.h`, `src/jes_mnx_disk.c`, `jes_hdmi_lines.c` and `main_console.c`; `esp32_coproc/src/jes_esp_disk.c`.
- **How it was tested:** `make test` runs the bus loop against a model of the Z80 pins with the limits from the data sheet, the 80 columns through the model of the HDMI output, the disk with lost frames, card errors and a card that is taken out, and the network with a made-up relay that is slow, loses frames and hangs up. Outside of `make test`, Micronix 2.0 started on the same bus loop, compiled a C program with its own compiler and ran it.
- **The speed is calculated** from the compiled code. A slow read from the PSRAM was taken as 60 to 100 clocks. If that is too good, Micronix gets slower and nothing else happens, because it takes its time from the clock of the console.
- **Look at this first on a real board:** the start should reach the `#` in about 20 seconds. If it stops early, the 85 ns (`Z80_WHICH`) are the first thing to check with an oscilloscope: GPIO30 against the Z80 clock. The hardware menu shows `TIME USED`.
- **Flash both chips together.** An older ESP32 firmware does not show `.mnx` files.

## Too small to matter, do them when you have the file open
- `esp32_coproc/sdkconfig.defaults.esp32`: replace `CONFIG_XTAL_FREQ_AUTO=y` with `CONFIG_XTAL_FREQ_40=y`. The module always has a 40 MHz crystal, so there is no need to guess it at every start.
- `cart_dock/src/dock_hal_rp2350.c`: wait 75 cycles (500 ns) instead of 55 before each read. The pull-ups on the data lines need up to about 110 ns to finish a weak "1" (5.5 V supply, 60 pF on the line), and a 250 ns ROM leaves 107 ns of today's 367.
- `cart_dock/src/dock_protocol.c`, `id.hw_rev`: it still reports NES Rev 0.3 and SMS Rev 0.4. Both boards are now Rev 0.6. Nothing depends on it.
- `rp2350_console/include/jes_board_rev04.h` still says Rev 0.7 and a pure 3.3 V bus. Only the comments are out of date.
- `rp2350_console/src/jes_selftest.c`: the label `U1B_Z80_3V3` is out of date. The Z80 runs at 5 V since console Rev 0.8. The test itself is still right.

## Where the documents promise more than the firmware does
- `README.md` names the mappers MMC5 and VRC. The firmware knows 0, 1, 2, 3, 4 and 7.
- `README.md` and `phase0-spec.md` say the Z80 gets its share on every scanline in co-op mode. The firmware does it every 8 lines.
- `phase0-spec.md` describes processor clocks from PIO, and picture and sound on core 1. Today core 0 makes the clocks and the sound in software, and both cores draw the picture.
