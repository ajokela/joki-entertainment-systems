/*
 * JES-01 Rev 0.7 — Hardware Bring-Up & IC Soundness Self-Test Suite
 */

#include "jes_selftest.h"
#include <stdio.h>
#include <string.h>

/* ============================================================================
 * Real 65C02 Machine-Code Silicon Test Program (loaded at $8000):
 *   $8000: A9 A5       LDA #$A5
 *   $8002: 49 FF       EOR #$FF        ; A = 0x5A (proves ALU + immediate fetch)
 *   $8004: 8D 00 02    STA $0200       ; Write 0x5A to $0200 (proves R/W + 16-bit addr)
 *   $8007: 4C 07 80    JMP $8007       ; Halt loop
 * Reset vector: $FFFC=$00, $FFFD=$80
 * ============================================================================ */
static const uint8_t k_test_65c02_rom[] = {
    0xA9, 0xA5,
    0x49, 0xFF,
    0x8D, 0x00, 0x02,
    0x4C, 0x07, 0x80,
};

typedef struct {
    bool    wrote_target;
    uint8_t target_val;
} test_65c02_ctx_t;

static uint8_t test_65c02_read(uint16_t addr, void *vctx) {
    (void)vctx;
    if (addr == 0xFFFCu) return 0x00u;
    if (addr == 0xFFFDu) return 0x80u;
    if (addr >= 0x8000u && addr < 0x8000u + sizeof(k_test_65c02_rom)) {
        return k_test_65c02_rom[addr - 0x8000u];
    }
    return 0xEAu; /* NOP */
}

static void test_65c02_write(uint16_t addr, uint8_t val, void *vctx) {
    test_65c02_ctx_t *c = (test_65c02_ctx_t *)vctx;
    if (addr == 0x0200u) {
        c->wrote_target = true;
        c->target_val = val;
    }
}

/* ============================================================================
 * Real Z84C00 (Z80) Machine-Code 3.3V Silicon Test Program (loaded at $0000):
 *   $0000: 3E 3C       LD A, 0x3C
 *   $0002: 2F          CPL             ; A = 0xC3 (proves ALU + opcodes at 3.3V)
 *   $0003: 32 00 C0    LD ($C000), A   ; Proves U8+U9 Z80_MREQ_QUAL_N & BUS_RW_N
 *   $0006: D3 7F       OUT ($7F), A    ; Proves Z80_IORQ_N & I/O bus write
 *   $0008: 18 FE       JR $0008        ; Halt loop
 * ============================================================================ */
static const uint8_t k_test_z80_rom[] = {
    0x3E, 0x3C,
    0x2F,
    0x32, 0x00, 0xC0,
    0xD3, 0x7F,
    0x18, 0xFE,
};

typedef struct {
    bool    wrote_mem;
    uint8_t mem_val;
    bool    wrote_io;
    uint8_t io_val;
} test_z80_ctx_t;

static uint8_t test_z80_mem_read(uint16_t addr, void *vctx) {
    (void)vctx;
    if (addr < sizeof(k_test_z80_rom)) {
        return k_test_z80_rom[addr];
    }
    return 0x00u; /* NOP */
}

static void test_z80_mem_write(uint16_t addr, uint8_t val, void *vctx) {
    test_z80_ctx_t *c = (test_z80_ctx_t *)vctx;
    if (addr == 0xC000u) {
        c->wrote_mem = true;
        c->mem_val = val;
    }
}

static uint8_t test_z80_io_read(uint8_t port, void *vctx) {
    (void)port;
    (void)vctx;
    return 0xFFu;
}

static void test_z80_io_write(uint8_t port, uint8_t val, void *vctx) {
    test_z80_ctx_t *c = (test_z80_ctx_t *)vctx;
    if (port == 0x7Fu) {
        c->wrote_io = true;
        c->io_val = val;
    }
}

static uint8_t mcp_read_reg_raw(jes_mcp23s17_t *m, uint8_t reg) {
    uint8_t tx[3] = { MCP23S17_OP_READ, reg, 0x00u };
    uint8_t rx[3] = { 0, 0, 0 };
    m->spi_xfer(tx, rx, 3u, m->ctx);
    return rx[2];
}

bool jes_selftest_run(jes_mcp23s17_t *mcp,
                      const jes_selftest_hal_t *hal,
                      jes_selftest_report_t *out_report) {
    jes_selftest_report_t r;
    memset(&r, 0, sizeof(r));

    /* Stage 1: Verify U10 MCP23S17-E/SS SPI register readback & safe POR state (Port A & Port B) */
    uint8_t iodira = mcp_read_reg_raw(mcp, MCP23S17_REG_IODIRA);
    uint8_t iodirb = mcp_read_reg_raw(mcp, MCP23S17_REG_IODIRB);
    uint8_t gppua  = mcp_read_reg_raw(mcp, MCP23S17_REG_GPPUA);
    r.mcp_spi_ok = (iodira == MCP_BIT_ACC_FAULT_N) &&
                   (iodirb == MCP_IODIRB_DEFAULT) &&
                   (gppua == MCP_BIT_ACC_FAULT_N);

    /* Stage 2: Verify U11 AP2171WG-7 J_ACC 5V Host Switch health safely (Cold-Socket CC Rd aware!
     * Never energize +5V_ACC unless a valid Rd sink is attached on CC1 or CC2!) */
    bool cold_fault = jes_mcp_poll_acc_fault(mcp);
    uint8_t gpiob = mcp_read_reg_raw(mcp, MCP23S17_REG_GPIOB);
    bool sink_attached = ((gpiob & MCP_BITB_ACC_CC1_SENSE) == 0u) ||
                         ((gpiob & MCP_BITB_ACC_CC2_SENSE) == 0u);
    bool faulted = cold_fault;
    if (!cold_fault && sink_attached) {
        jes_mcp_set_acc_vbus(mcp, true);
        if (mcp->delay_us) mcp->delay_us(5000u, mcp->ctx);
        faulted = jes_mcp_poll_acc_fault(mcp);
        jes_mcp_set_acc_vbus(mcp, false);
    }
    r.ap2171_vbus_ok = !faulted;

    /* Stage 3: Verify U1A W65C02S6TPG-14 real silicon (Z84C00 clocked into ~BUSACK=0 Hi-Z!) */
    jes_mcp_pulse_reset(mcp, 2000u);
    if (hal->on_cpu_reset) hal->on_cpu_reset(hal->ctx);
    jes_mcp_set_bus_owner(mcp, JES_BUS_OWNER_65C02);

    test_65c02_ctx_t c65;
    memset(&c65, 0, sizeof(c65));
    for (uint32_t cyc = 0; cyc < 64u && !c65.wrote_target; cyc++) {
        hal->step_65c02_cycle(test_65c02_read, test_65c02_write, &c65, hal->ctx);
        r.w65c02_cycles = cyc + 1u;
    }
    r.w65c02_observed_val = c65.target_val;
    r.cpu_65c02_ok = c65.wrote_target && (c65.target_val == 0x5Au);

    /* Stage 4: Verify U1B Z84C00 CMOS Z80 at 3.3V via independent Z80_RESB (GPB0) & BE_6502=0! */
    jes_mcp_set_bus_owner(mcp, JES_BUS_OWNER_NONE);
    jes_mcp_pulse_z80_reset(mcp, 2000u);
    if (hal->on_cpu_reset) hal->on_cpu_reset(hal->ctx);
    jes_mcp_set_bus_owner(mcp, JES_BUS_OWNER_Z80);

    test_z80_ctx_t cz80;
    memset(&cz80, 0, sizeof(cz80));
    for (uint32_t cyc = 0; cyc < 128u && !(cz80.wrote_mem && cz80.wrote_io); cyc++) {
        hal->step_z80_cycle(test_z80_mem_read, test_z80_mem_write,
                            test_z80_io_read, test_z80_io_write,
                            &cz80, hal->ctx);
        r.z80_cycles = cyc + 1u;
    }
    r.z80_observed_mem_val = cz80.mem_val;
    r.z80_observed_io_val  = cz80.io_val;
    r.cpu_z80_3v3_ok = cz80.wrote_mem && (cz80.mem_val == 0xC3u);
    r.z80_io_ok      = cz80.wrote_io && (cz80.io_val == 0xC3u);

    /* Park both CPUs cleanly (clocking Z84C00 into ~BUSACK=0 High-Z!) at end of self-test */
    jes_mcp_set_bus_owner(mcp, JES_BUS_OWNER_NONE);

    if (out_report) *out_report = r;
    return r.mcp_spi_ok && r.ap2171_vbus_ok && r.cpu_65c02_ok &&
           r.cpu_z80_3v3_ok && r.z80_io_ok;
}

bool jes_selftest_describe(const jes_selftest_report_t *rep, const jes_psram_info_t *psram,
                           char text[JES_SELFTEST_TEXT_SIZE], char line[JES_SELFTEST_LINE_SIZE]) {
    const struct { bool ok; const char *name; } parts[] = {
        { psram->memtest_ok,   " PSRAM"  },
        { rep->mcp_spi_ok,     " U10"    },
        { rep->ap2171_vbus_ok, " U11"    },
        { rep->cpu_65c02_ok,   " 65C02"  },
        { rep->cpu_z80_3v3_ok, " Z80"    },
        { rep->z80_io_ok,      " Z80-IO" },
    };
    bool ok = true;
    size_t n = (size_t)snprintf(line, JES_SELFTEST_LINE_SIZE, "CHECK:");
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        if (parts[i].ok) continue;
        ok = false;
        n += (size_t)snprintf(&line[n], JES_SELFTEST_LINE_SIZE - n, "%s", parts[i].name);
    }
    if (ok) snprintf(line, JES_SELFTEST_LINE_SIZE, "SELF-TEST: OK");

    n = 0u;
    if (!psram->memtest_ok) {
        n = (size_t)snprintf(text, JES_SELFTEST_TEXT_SIZE,
                             "[JES ERROR] U5 APS6404L QSPI PSRAM init failed (MFID=0x%02X KGD=0x%02X memtest=0)\r\n",
                             psram->mfid, psram->kgd);
    }
    snprintf(&text[n], JES_SELFTEST_TEXT_SIZE - n,
             "[JES SELFTEST] %s | U5_PSRAM=%d(ID=%02X/%02X) U10_MCP=%d U11_AP2171=%d "
             "U1A_65C02=%d(0x%02X) U1B_Z80_3V3=%d(0x%02X) Z80_IO=%d(0x%02X)\r\n",
             ok ? "PASS" : "CHECK",
             psram->memtest_ok, psram->mfid, psram->kgd,
             rep->mcp_spi_ok, rep->ap2171_vbus_ok,
             rep->cpu_65c02_ok, rep->w65c02_observed_val,
             rep->cpu_z80_3v3_ok, rep->z80_observed_mem_val,
             rep->z80_io_ok, rep->z80_observed_io_val);
    return ok;
}

uint32_t jes_greeting_next(jes_greeting_t *g, bool port_open, uint32_t now_ms, uint32_t room) {
    if (port_open && !g->open) {
        g->opened_ms = now_ms;
        g->sent = 0u;
    }
    g->open = port_open;
    if (!port_open || !g->text || (now_ms - g->opened_ms) < JES_GREETING_DELAY_MS) return 0u;
    uint32_t left = (uint32_t)strlen(g->text) - g->sent;
    return (left < room) ? left : room;
}
