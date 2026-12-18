CC       := /usr/bin/clang
SDL_CFLAGS := $(shell sdl2-config --cflags)
SDL_LIBS   := $(shell sdl2-config --libs)
CFLAGS   := -O2 -Wall -Wextra -std=c11 -Ifirmware/chipset $(SDL_CFLAGS)

CHIPSET_SRCS := firmware/chipset/jes_chipset.c firmware/chipset/cpu_65c02.c firmware/chipset/cpu_z80.c
SIM_BIN      := sim/jes_sim

.PHONY: all roms sim run clean

all: roms sim

roms:
	python3 roms/build_roms.py

sim: roms $(SIM_BIN)

$(SIM_BIN): sim/jes_sim_sdl.c $(CHIPSET_SRCS) firmware/chipset/jes_chipset.h firmware/chipset/cpu_65c02.h firmware/chipset/cpu_z80.h firmware/chipset/jes_bios_rom.h
	$(CC) $(CFLAGS) sim/jes_sim_sdl.c $(CHIPSET_SRCS) $(SDL_LIBS) -o $(SIM_BIN)

run: all
	./$(SIM_BIN)

clean:
	rm -f $(SIM_BIN)
