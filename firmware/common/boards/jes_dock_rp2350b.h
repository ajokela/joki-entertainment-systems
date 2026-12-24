/*
 * JES Modular USB-C Cartridge Reader Docks (NES Rev 0.3 / SMS Rev 0.4)
 * Custom RP2350B Board Header
 *
 * Silicon: Raspberry Pi RP2350B (QFN-80, 48 GPIOs: GPIO0..GPIO47)
 * Flash:   Winbond W25Q128JVSIQ (16 MB QSPI Flash on QMI CS0n)
 * Crystal: Abracon ABM8-272-T3 (12.000 MHz, 10 pF)
 */

#ifndef _BOARDS_JES_DOCK_RP2350B_H
#define _BOARDS_JES_DOCK_RP2350B_H

// pico_board_cmake_set(PICO_PLATFORM, rp2350)

/* RP2350B has 48 user GPIOs (GPIO0..GPIO47); PICO_RP2350A MUST be 0 */
#ifndef PICO_RP2350A
#define PICO_RP2350A 0
#endif

/* 16 MB QSPI Flash (W25Q128JVSIQ). The SDK sizes the linker's flash region from the next line,
 * not from the define. */
// pico_cmake_set_default PICO_FLASH_SIZE_BYTES = (16 * 1024 * 1024)
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#endif

#ifndef PICO_BOOT_STAGE2_CHOOSE_W25Q080
#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1
#endif

#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif

/* Generous XOSC startup delay for 12 MHz ABM8-272-T3 */
#ifndef PICO_XOSC_STARTUP_DELAY_MULTIPLIER
#define PICO_XOSC_STARTUP_DELAY_MULTIPLIER 64
#endif

#ifndef PICO_RP2350_A2_SUPPORTED
#define PICO_RP2350_A2_SUPPORTED 1
#endif

#endif /* _BOARDS_JES_DOCK_RP2350B_H */
