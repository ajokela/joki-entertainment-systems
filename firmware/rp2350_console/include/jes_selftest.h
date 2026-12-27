#ifndef JES_SELFTEST_H
#define JES_SELFTEST_H

#include "jes_board_rev04.h"
#include "jes_psram.h"
#include <stdbool.h>
#include <stdint.h>

/* ============================================================================
 * JES Phase 0 Rev 0.7 — Hardware Bring-Up & IC Soundness Self-Test Suite
 *
 * Verifies every critical IC on the console motherboard at bring-up:
 *   1. U10 MCP23S17-E/SS SPI register readback & POR-safe Hi-Z reset state
 *   2. U11 AP2171WG-7 J_ACC 5V Host power switch enable & overcurrent ~FLG
 *   3. U1A W65C02S6TPG-14 real 65C02 silicon fetch/ALU/write cycle test
 *   4. U1B Z84C00 CMOS Z80 3.3V silicon fetch/ALU/MREQ_QUAL/IORQ test
 *      (also proves U8 74LVC1G08 + U9 74LVC1G32 DRAM refresh filter works
 *       and catches fake/NMOS Z80 parts that fail at 3.3V!)
 *   5. Break-before-make dual-CPU bus contention isolation invariant
 * ============================================================================ */

typedef struct {
    bool mcp_spi_ok;
    bool ap2171_vbus_ok;
    bool cpu_65c02_ok;
    bool cpu_z80_3v3_ok;
    bool z80_io_ok;
    uint8_t  w65c02_observed_val;  /* Expected 0x5A written to $0200 */
    uint8_t  z80_observed_mem_val; /* Expected 0xC3 written to $C000 */
    uint8_t  z80_observed_io_val;  /* Expected 0xC3 written to port $7F */
    uint32_t w65c02_cycles;
    uint32_t z80_cycles;
} jes_selftest_report_t;

/*
 * Bus HAL callbacks allowing jes_selftest_run() to execute identically on:
 *   - Real RP2350B GPIO/PIO hardware (main_console.c bring-up mode)
 *   - Host verification harness backed by real cpu_65c02.c & cpu_z80.c
 */
typedef struct {
    void *ctx;
    /* Run one W65C02S PHI2 cycle, serving ROM reads from mem_read and logging writes */
    void (*step_65c02_cycle)(uint8_t (*mem_read)(uint16_t addr, void *mctx),
                             void (*mem_write)(uint16_t addr, uint8_t val, void *mctx),
                             void *mctx, void *ctx);
    /* Run one Z84C00 CLK cycle, serving MREQ_QUAL & IORQ reads/writes */
    void (*step_z80_cycle)(uint8_t (*mem_read)(uint16_t addr, void *mctx),
                           void (*mem_write)(uint16_t addr, uint8_t val, void *mctx),
                           uint8_t (*io_read)(uint8_t port, void *mctx),
                           void (*io_write)(uint8_t port, uint8_t val, void *mctx),
                           void *mctx, void *ctx);
    /* Notify HAL that MCP23S17 toggled CPU_RESB low->high */
    void (*on_cpu_reset)(void *ctx);
} jes_selftest_hal_t;

/* Execute full 5-stage IC bring-up test; returns true iff ALL ICs pass. */
bool jes_selftest_run(jes_mcp23s17_t *mcp,
                      const jes_selftest_hal_t *hal,
                      jes_selftest_report_t *out_report);

#define JES_SELFTEST_TEXT_SIZE 256u /* For the USB serial port */
#define JES_SELFTEST_LINE_SIZE 38u  /* For the menu: 37 characters, as many as fit on the screen */

/* Describe the result for the USB serial port and for the on-screen menu. Returns true iff everything passed. */
bool jes_selftest_describe(const jes_selftest_report_t *rep, const jes_psram_info_t *psram,
                           char text[JES_SELFTEST_TEXT_SIZE], char line[JES_SELFTEST_LINE_SIZE]);

/*
 * A text for everyone who opens the serial port. Whatever is written before a PC has opened it is lost, and the self-test
 * is long over by then. So the text waits here and goes out again each time the port is opened.
 */
#define JES_GREETING_DELAY_MS 200u /* Time for the terminal to get ready to read */

typedef struct {
    const char *text;
    uint32_t    sent;      /* Bytes sent since the port was opened. The caller adds what it has sent. */
    uint32_t    opened_ms;
    bool        open;
} jes_greeting_t;

/* How many bytes to send now, from &text[sent]. Never more than `room`. */
uint32_t jes_greeting_next(jes_greeting_t *g, bool port_open, uint32_t now_ms, uint32_t room);

#endif /* JES_SELFTEST_H */
