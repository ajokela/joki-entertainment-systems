CC       := /usr/bin/clang
SDL_CFLAGS := $(shell sdl2-config --cflags)
SDL_LIBS   := $(shell sdl2-config --libs)
CFLAGS   := -O2 -Wall -Wextra -std=c11 -Ifirmware/chipset $(SDL_CFLAGS)

# The shared machine: jes_chipset.c and what it calls
MACHINE_SRCS := firmware/chipset/jes_chipset.c firmware/chipset/jes_micronix.c firmware/chipset/jes_netcard.c firmware/chipset/jes_term80.c
CHIPSET_SRCS := $(MACHINE_SRCS) firmware/chipset/cpu_65c02.c firmware/chipset/cpu_z80.c firmware/chipset/jes_osd.c
SIM_BIN      := sim/jes_sim

.PHONY: all roms sim run test fw-docks fw-console fw-esp32 fw-all enclosures clean

all: roms sim

roms:
	python3 roms/build_roms.py

sim: roms $(SIM_BIN)

$(SIM_BIN): sim/jes_sim_sdl.c $(CHIPSET_SRCS) firmware/chipset/jes_chipset.h firmware/chipset/jes_micronix.h firmware/chipset/jes_netcard.h firmware/chipset/jes_term80.h firmware/chipset/jes_osd.h firmware/chipset/cpu_65c02.h firmware/chipset/cpu_z80.h firmware/chipset/jes_bios_rom.h
	$(CC) $(CFLAGS) sim/jes_sim_sdl.c $(CHIPSET_SRCS) $(SDL_LIBS) -o $(SIM_BIN)

run: all
	./$(SIM_BIN)

test: roms
	$(CC) -O2 -Wall -Wextra -Werror -std=c11 -Ifirmware/cart_dock/include \
	  firmware/cart_dock/src/nes_reader.c firmware/cart_dock/src/sms_reader.c \
	  firmware/cart_dock/src/dock_protocol.c firmware/cart_dock/tests/test_cart_docks.c \
	  -o /tmp/jes_test_cart_docks && /tmp/jes_test_cart_docks && rm -f /tmp/jes_test_cart_docks
	$(CC) -O2 -Wall -Wextra -Werror -std=c11 \
	  -Ifirmware/rp2350_console/include -Ifirmware/chipset -Ifirmware/common \
	  -Ifirmware/cart_dock/include -Ifirmware/esp32_coproc/src \
	  firmware/rp2350_console/src/mcp23s17.c firmware/rp2350_console/src/jes_selftest.c \
	  firmware/rp2350_console/src/jes_hdmi_audio.c firmware/rp2350_console/src/jes_hdmi_lines.c \
	  firmware/rp2350_console/src/esp32_ipc_client.c \
	  firmware/rp2350_console/src/jacc_cart_bridge.c firmware/esp32_coproc/src/jes_esp_ipc.c \
	  firmware/cart_dock/src/dock_protocol.c firmware/cart_dock/src/nes_reader.c firmware/cart_dock/src/sms_reader.c \
	  $(MACHINE_SRCS) firmware/chipset/jes_osd.c firmware/chipset/cpu_65c02.c firmware/chipset/cpu_z80.c \
	  firmware/rp2350_console/tests/test_console_fw.c \
	  -o /tmp/jes_test_console_fw && /tmp/jes_test_console_fw && rm -f /tmp/jes_test_console_fw
	$(CC) -O2 -Wall -Wextra -Werror -std=c11 \
	  -Ifirmware/rp2350_console/include -Ifirmware/chipset -Ifirmware/common \
	  firmware/rp2350_console/src/mcp23s17.c $(MACHINE_SRCS) \
	  firmware/rp2350_console/tests/test_bus_loops.c \
	  -o /tmp/jes_test_bus_loops && /tmp/jes_test_bus_loops && rm -f /tmp/jes_test_bus_loops
	$(CC) -O2 -Wall -Wextra -Werror -std=c11 -pthread \
	  -Ifirmware/rp2350_console/include -Ifirmware/chipset -Ifirmware/common \
	  firmware/rp2350_console/src/jes_painter.c $(MACHINE_SRCS) \
	  firmware/rp2350_console/tests/test_painter.c \
	  -o /tmp/jes_test_painter && /tmp/jes_test_painter && rm -f /tmp/jes_test_painter
	$(CC) -O2 -Wall -Wextra -Werror -std=c11 \
	  -Ifirmware/rp2350_console/include -Ifirmware/chipset -Ifirmware/common -Ifirmware/esp32_coproc/src \
	  firmware/rp2350_console/src/esp32_ipc_client.c firmware/rp2350_console/src/jes_mnx_disk.c firmware/esp32_coproc/src/jes_esp_ipc.c \
	  $(MACHINE_SRCS) firmware/rp2350_console/tests/test_saves.c \
	  -o /tmp/jes_test_saves && /tmp/jes_test_saves && rm -f /tmp/jes_test_saves
	$(CC) -O2 -Wall -Wextra -Werror -std=c11 -Ifirmware/chipset \
	  firmware/chipset/jes_micronix.c firmware/chipset/jes_netcard.c firmware/rp2350_console/tests/test_netcard.c \
	  -o /tmp/jes_test_netcard && /tmp/jes_test_netcard && rm -f /tmp/jes_test_netcard
	$(CC) -O2 -Wall -Wextra -Werror -std=c11 -Ifirmware/chipset -Ifirmware/rp2350_console/tests \
	  firmware/chipset/jes_netwire.c firmware/chipset/jes_netcard.c firmware/rp2350_console/tests/test_netwire.c \
	  -o /tmp/jes_test_netwire && /tmp/jes_test_netwire && rm -f /tmp/jes_test_netwire
	/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 hardware/verify_all_ics.py
	/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 hardware/test_factory_files.py
	python3 enclosures/verify_cartridge_fit.py

# Cross-compile RP2350B NES & SMS Cartridge Dock UF2s (requires PICO_SDK_PATH)
fw-docks:
	@test -n "$$PICO_SDK_PATH" || (echo "Set PICO_SDK_PATH to your pico-sdk checkout"; exit 1)
	cmake -S firmware/cart_dock -B firmware/cart_dock/build -G Ninja -DCMAKE_POLICY_VERSION_MINIMUM=3.5
	cmake --build firmware/cart_dock/build

# Cross-compile RP2350B Console UF2 (requires PICO_SDK_PATH and PICO_PIO_USB_DIR)
fw-console: roms
	@test -n "$$PICO_SDK_PATH" || (echo "Set PICO_SDK_PATH to your pico-sdk checkout"; exit 1)
	@test -n "$$PICO_PIO_USB_DIR" || (echo "Set PICO_PIO_USB_DIR to your Pico-PIO-USB checkout"; exit 1)
	cmake -S firmware/rp2350_console -B firmware/rp2350_console/build -G Ninja -DCMAKE_POLICY_VERSION_MINIMUM=3.5
	cmake --build firmware/rp2350_console/build

# Cross-compile ESP32-WROOM-32E Bluepad32 firmware (requires activated ESP-IDF v5.5+ and BLUEPAD32_ROOT)
fw-esp32:
	@test -n "$$IDF_PATH" || (echo "Source ESP-IDF export.sh first (IDF_PATH unset)"; exit 1)
	@test -n "$$BLUEPAD32_ROOT" || (echo "Set BLUEPAD32_ROOT to your Bluepad32 checkout"; exit 1)
	cd firmware/esp32_coproc && idf.py build && idf.py merge-bin -o jes_esp32_coproc_merged.bin

fw-all: fw-docks fw-console fw-esp32

enclosures:
	python3 enclosures/build_enclosures.py

clean:
	rm -f $(SIM_BIN)
