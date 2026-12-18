#include "jes_board_rev04.h"

/*
 * Contention-Proof MCP23S17-E/SS Driver for JES Rev 0.4
 * Guarantees break-before-make switching between U1A (W65C02S) and U1B (Z84C00):
 * BE_6502 and Z80_BUSRQ_N are NEVER asserted simultaneously on the wire.
 */

static void mcp_write_reg(jes_mcp23s17_t *m, uint8_t reg, uint8_t val) {
    uint8_t tx[3] = { MCP23S17_OP_WRITE, reg, val };
    uint8_t rx[3] = { 0 };
    m->spi_xfer(tx, rx, 3u, m->ctx);
}

static uint8_t mcp_read_reg(jes_mcp23s17_t *m, uint8_t reg) {
    uint8_t tx[3] = { MCP23S17_OP_READ, reg, 0x00u };
    uint8_t rx[3] = { 0 };
    m->spi_xfer(tx, rx, 3u, m->ctx);
    return rx[2];
}

void jes_mcp_init(jes_mcp23s17_t *m,
                  void (*spi_xfer)(const uint8_t *, uint8_t *, size_t, void *),
                  void (*delay_us)(uint32_t, void *),
                  void *ctx) {
    m->spi_xfer = spi_xfer;
    m->delay_us = delay_us;
    m->ctx = ctx;
    m->olata = 0x00u; /* All outputs LOW: RESB=0, BE=0, BUSRQ=0, VBUS=0, LEDs=0 */
    m->owner = JES_BUS_OWNER_NONE;
    m->reset_released = false;
    m->acc_vbus_en = false;

    /* Pre-load OLATA = 0x00 BEFORE switching GPA0..6 from Hi-Z input to output! */
    mcp_write_reg(m, MCP23S17_REG_IOCON, 0x00u);
    mcp_write_reg(m, MCP23S17_REG_OLATA, 0x00u);
    mcp_write_reg(m, MCP23S17_REG_GPPUA, MCP_BIT_ACC_FAULT_N); /* Pull-up on GPA7 input */
    mcp_write_reg(m, MCP23S17_REG_IODIRA, MCP_BIT_ACC_FAULT_N); /* GPA0..6 OUT, GPA7 IN */
    mcp_write_reg(m, MCP23S17_REG_IODIRB, 0xFFu); /* Port B spare inputs */
}

void jes_mcp_set_bus_owner(jes_mcp23s17_t *m, jes_bus_owner_t owner) {
    if (m->owner == owner) return;

    /* STEP 1 (BREAK): Always tri-state BOTH CPUs first if any CPU currently owns bus */
    if (m->owner != JES_BUS_OWNER_NONE) {
        m->olata &= (uint8_t)~(MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N |
                               MCP_BIT_LED_6502 | MCP_BIT_LED_Z80);
        mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
        if (m->delay_us) m->delay_us(1u, m->ctx); /* >= 1us dead-time (>15x CMOS float time) */
        m->owner = JES_BUS_OWNER_NONE;
    }

    /* STEP 2 (MAKE): Enable exclusively the requested CPU + its dedicated status LED */
    if (owner == JES_BUS_OWNER_65C02) {
        m->olata |= (uint8_t)(MCP_BIT_BE_6502 | MCP_BIT_LED_6502);
        mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
        m->owner = JES_BUS_OWNER_65C02;
    } else if (owner == JES_BUS_OWNER_Z80) {
        m->olata |= (uint8_t)(MCP_BIT_Z80_BUSRQ_N | MCP_BIT_LED_Z80);
        mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
        m->owner = JES_BUS_OWNER_Z80;
    }
}

void jes_mcp_pulse_reset(jes_mcp23s17_t *m, uint32_t hold_us) {
    m->olata &= (uint8_t)~MCP_BIT_CPU_RESB;
    mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
    m->reset_released = false;
    if (m->delay_us && hold_us > 0) m->delay_us(hold_us, m->ctx);
    m->olata |= MCP_BIT_CPU_RESB;
    mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
    m->reset_released = true;
}

void jes_mcp_set_acc_vbus(jes_mcp23s17_t *m, bool enable) {
    if (enable) {
        m->olata |= (uint8_t)(MCP_BIT_ACC_VBUS_EN | MCP_BIT_LED_ACC);
    } else {
        m->olata &= (uint8_t)~(MCP_BIT_ACC_VBUS_EN | MCP_BIT_LED_ACC);
    }
    m->acc_vbus_en = enable;
    mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
}

bool jes_mcp_poll_acc_fault(jes_mcp23s17_t *m) {
    uint8_t gpa = mcp_read_reg(m, MCP23S17_REG_GPIOA);
    bool fault = ((gpa & MCP_BIT_ACC_FAULT_N) == 0u);
    if (fault && m->acc_vbus_en) {
        /* Immediate hardware overcurrent shutoff on J_ACC */
        jes_mcp_set_acc_vbus(m, false);
    }
    return fault;
}
