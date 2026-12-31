#include "jes_board_rev04.h"
#include <string.h>

#if defined(PICO_RP2350) || defined(PICO_ON_DEVICE)
#include "pico.h"
#endif
#ifndef __not_in_flash_func
#define __not_in_flash_func(fn) fn
#endif

/*
 * Contention-Proof MCP23S17-E/SS Driver for JES-01 Rev 0.7
 * Guarantees:
 *   1. Break-before-make switching between U1A (W65C02S) and U1B (Z84C00):
 *      BE_6502 and Z80_BUSRQ_N are NEVER asserted simultaneously on the wire.
 *   2. Z84C00 ~BUSACK High-Z clocking: whenever Z80_RESB rises 0->1 or switching
 *      Z80 -> NONE/65C02, Z80_CLK is pulsed (16..24 cycles) with BE_6502=0,
 *      D0..7 Hi-Z, and Z80_BUSRQ_N=0 while polling GPB1 (Z80_BUSAK_N == 0) before
 *      BE_6502 is ever asserted.
 *      The Z80 always reads one opcode after ~RESET before it honours ~BUSREQ. In these parking clocks that read
 *      comes from floating lines, so a Z80 that was only parked since its reset is reset once more when it gets the
 *      bus, this time with ~BUSREQ=1. The bus loop then serves its first opcode read at $0000 from memory.
 *   3. Independent W65C02S (GPA0), Z84C00 (GPB0), and open-drain ESP32 (GPB3) resets.
 *   4. USB-C J_ACC cold-socket CC1/CC2 Rd sink attach gating + instant ~FLG cutoff.
 *   5. Z84C00 ~NMI (GPB6) idles at 1. Its latch bit is 1 before the pin becomes an output and in
 *      every later OLATB write. Only jes_mcp_pulse_z80_nmi() takes it low.
 */

static void __not_in_flash_func(mcp_write_reg)(jes_mcp23s17_t *m, uint8_t reg, uint8_t val) {
    uint8_t tx[3] = { MCP23S17_OP_WRITE, reg, val };
    uint8_t rx[3] = { 0 };
    m->spi_xfer(tx, rx, 3u, m->ctx);
}

static uint8_t __not_in_flash_func(mcp_read_reg)(jes_mcp23s17_t *m, uint8_t reg) {
    uint8_t tx[3] = { MCP23S17_OP_READ, reg, 0x00u };
    uint8_t rx[3] = { 0 };
    m->spi_xfer(tx, rx, 3u, m->ctx);
    return rx[2];
}

void jes_mcp_init(jes_mcp23s17_t *m,
                  void (*spi_xfer)(const uint8_t *, uint8_t *, size_t, void *),
                  void (*delay_us)(uint32_t, void *),
                  void *ctx) {
    memset(m, 0, sizeof(*m));
    m->spi_xfer = spi_xfer;
    m->delay_us = delay_us;
    m->ctx = ctx;
    m->olata = 0x00u; /* All Port A outputs LOW: CPU_RESB=0, BE=0, BUSRQ_N=0, VBUS_EN=0, LEDs=0 */
    /* GPB0 Z80_RESB=0 (reset), GPB3 ESP_RST_N=0 (open-drain latch ready), GPB6 Z80_NMI_N=1 (idle) */
    m->olatb = MCP_BITB_Z80_NMI_N;
    m->iodirb = MCP_IODIRB_DEFAULT; /* GPB0 & GPB6 OUT, the rest IN (GPB3 Hi-Z!) */
    m->owner = JES_BUS_OWNER_NONE;
    m->reset_released = false;
    m->z80_reset_released = false;
    m->z80_busack_confirmed = false;
    m->acc_vbus_en = false;

    /* Pre-load OLATA/OLATB BEFORE switching output pins from Hi-Z input to output! After power-on OLATB is 0,
     * so the other order would pull Z80_NMI_N low for a moment. */
    mcp_write_reg(m, MCP23S17_REG_IOCON, 0x00u);
    mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
    mcp_write_reg(m, MCP23S17_REG_OLATB, m->olatb);
    mcp_write_reg(m, MCP23S17_REG_GPPUA, MCP_BIT_ACC_FAULT_N);
    /* Pull-ups on Z80_BUSAK_N & Z80_M1_N only; NEVER enable internal PU on CC1/CC2 (36k Rp) or ESP_RST_N! */
    mcp_write_reg(m, MCP23S17_REG_GPPUB, (uint8_t)(MCP_BITB_Z80_BUSAK_N | MCP_BITB_Z80_M1_N));
    mcp_write_reg(m, MCP23S17_REG_IODIRA, MCP_BIT_ACC_FAULT_N); /* GPA0..6 OUT, GPA7 IN */
    mcp_write_reg(m, MCP23S17_REG_IODIRB, m->iodirb);           /* GPB0 & GPB6 OUT, the rest IN */
}

void jes_mcp_set_z80_clock_cb(jes_mcp23s17_t *m,
                              void (*pulse_z80_clk)(uint32_t cycles, void *ctx)) {
    m->pulse_z80_clk = pulse_z80_clk;
}

void jes_mcp_set_z80_service_cb(jes_mcp23s17_t *m,
                                void (*service_z80_tstate)(void *ctx),
                                void *service_ctx) {
    m->service_z80_tstate = service_z80_tstate;
    m->service_z80_ctx    = service_ctx;
}

uint8_t __not_in_flash_func(jes_mcp_read_gpiob)(jes_mcp23s17_t *m) {
    return mcp_read_reg(m, MCP23S17_REG_GPIOB);
}

/*
 * Park Z84C00 into verified ~BUSACK = 0 High-Z (floating A0..15, D0..7, ~MREQ, ~IORQ, ~RD, and ~WR / BUS_RW_N).
 *   - If Z84C00 was actively executing (service_active_z80 && m->service_z80_tstate != NULL),
 *     we clock Z80_CLK through m->service_z80_tstate() while polling Z80_BUSAK_N == 0 so any
 *     remaining T-states of an in-flight read/write M-cycle are legitimately serviced on D0..7
 *     rather than latching Hi-Z garbage (FW-NEW-1)!
 *   - If Z84C00 was just released from ~RESET=0 (or no live bus service callback is registered),
 *     we clock 16..24 Hi-Z cycles via m->pulse_z80_clk while polling Z80_BUSAK_N == 0.
 */
static bool __not_in_flash_func(jes_mcp_park_z80_busack_ex)(jes_mcp23s17_t *m, bool service_active_z80) {
    /* 1. Guarantee BE_6502 = 0 and Z80_BUSRQ_N = 0 before clocking Z80_CLK */
    if ((m->olata & (MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N)) != 0u) {
        m->olata &= (uint8_t)~(MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N |
                               MCP_BIT_LED_6502 | MCP_BIT_LED_Z80);
        mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
        if (m->delay_us) m->delay_us(1u, m->ctx);
        m->owner = JES_BUS_OWNER_NONE;
    }

    /* 2. Ensure Z80_RESB == 1 so Z84C00 can honor Z80_BUSRQ_N == 0 and float BUS_RW_N */
    if (!m->z80_reset_released) {
        if (m->pulse_z80_clk) {
            m->pulse_z80_clk(4u, m->ctx);
            m->z80_busack_clocks += 4u;
        }
        m->olatb |= MCP_BITB_Z80_RESB;
        mcp_write_reg(m, MCP23S17_REG_OLATB, m->olatb);
        m->z80_reset_released = true;
        m->z80_start_over = true;
        service_active_z80 = false; /* Coming out of reset, not mid-instruction */
    }

    uint8_t gpiob = MCP_BITB_Z80_BUSAK_N;
    if (service_active_z80 && m->service_z80_tstate) {
        for (uint32_t step = 0u; step < 24u; step++) {
            m->service_z80_tstate(m->service_z80_ctx);
            m->z80_busack_clocks += 1u;
            gpiob = mcp_read_reg(m, MCP23S17_REG_GPIOB);
            if ((gpiob & MCP_BITB_Z80_BUSAK_N) == 0u) {
                break;
            }
        }
        if (m->delay_us) m->delay_us(1u, m->ctx);
    } else {
        if (m->pulse_z80_clk) {
            m->pulse_z80_clk(16u, m->ctx);
            m->z80_busack_clocks += 16u;
        }
        gpiob = mcp_read_reg(m, MCP23S17_REG_GPIOB);
        uint32_t extra = 0u;
        while ((gpiob & MCP_BITB_Z80_BUSAK_N) != 0u && extra < 8u) {
            if (m->pulse_z80_clk) {
                m->pulse_z80_clk(1u, m->ctx);
                m->z80_busack_clocks += 1u;
            }
            gpiob = mcp_read_reg(m, MCP23S17_REG_GPIOB);
            extra++;
        }
    }

    m->z80_busack_confirmed = ((gpiob & MCP_BITB_Z80_BUSAK_N) == 0u);
    return m->z80_busack_confirmed;
}

bool __not_in_flash_func(jes_mcp_park_z80_busack)(jes_mcp23s17_t *m) {
    return jes_mcp_park_z80_busack_ex(m, false);
}

/* Take ~RESET low on the Z80 alone and clock it (it needs >= 3 CLK cycles). BE_6502 must be 0 already. */
static void __not_in_flash_func(mcp_hold_z80_reset)(jes_mcp23s17_t *m) {
    m->olatb &= (uint8_t)~MCP_BITB_Z80_RESB;
    mcp_write_reg(m, MCP23S17_REG_OLATB, m->olatb);
    m->z80_reset_released = false;
    m->z80_busack_confirmed = false;
    if (m->pulse_z80_clk) {
        m->pulse_z80_clk(8u, m->ctx);
    }
}

/* End the Z80's reset with the Z80 as bus owner. ~BUSREQ goes to 1 before ~RESET does and no clock follows here, so
 * the first opcode read at $0000 happens in the bus loop. */
static void __not_in_flash_func(mcp_start_z80)(jes_mcp23s17_t *m) {
    m->olata |= (uint8_t)(MCP_BIT_Z80_BUSRQ_N | MCP_BIT_LED_Z80);
    mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
    m->olatb |= MCP_BITB_Z80_RESB;
    mcp_write_reg(m, MCP23S17_REG_OLATB, m->olatb);
    m->z80_reset_released = true;
    m->z80_start_over = false;
    m->owner = JES_BUS_OWNER_Z80;
}

void __not_in_flash_func(jes_mcp_set_bus_owner)(jes_mcp23s17_t *m, jes_bus_owner_t owner) {
    if (m->owner == owner) return;

    bool was_z80 = (m->owner == JES_BUS_OWNER_Z80);

    /* STEP 1 (BREAK): Always tri-state BOTH CPUs first if any CPU currently owns bus */
    if (m->owner != JES_BUS_OWNER_NONE) {
        m->olata &= (uint8_t)~(MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N |
                               MCP_BIT_LED_6502 | MCP_BIT_LED_Z80);
        mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
        if (m->delay_us) m->delay_us(1u, m->ctx); /* >= 1us dead-time (>15x CMOS float time) */
        m->owner = JES_BUS_OWNER_NONE;
    }

    /* Clock Z84C00 into ~BUSACK=0 High-Z whenever leaving Z80 (with full bus servicing!)
     * or before granting bus to 65C02 */
    if (was_z80 || (owner == JES_BUS_OWNER_65C02 && !m->z80_busack_confirmed)) {
        (void)jes_mcp_park_z80_busack_ex(m, was_z80);
    }

    /* STEP 2 (MAKE): Enable exclusively the requested CPU + its dedicated status LED */
    if (owner == JES_BUS_OWNER_65C02) {
        m->olata |= (uint8_t)(MCP_BIT_BE_6502 | MCP_BIT_LED_6502);
        mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
        m->owner = JES_BUS_OWNER_65C02;
    } else if (owner == JES_BUS_OWNER_Z80) {
        if (!m->z80_reset_released || m->z80_start_over) {
            mcp_hold_z80_reset(m);
            mcp_start_z80(m);
            return;
        }
        m->z80_busack_confirmed = false;
        m->olata |= (uint8_t)(MCP_BIT_Z80_BUSRQ_N | MCP_BIT_LED_Z80);
        mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
        m->owner = JES_BUS_OWNER_Z80;
    }
}

void jes_mcp_pulse_reset(jes_mcp23s17_t *m, uint32_t hold_us) {
    jes_bus_owner_t prev_owner = m->owner;
    if (prev_owner != JES_BUS_OWNER_NONE) {
        m->olata &= (uint8_t)~(MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N |
                               MCP_BIT_LED_6502 | MCP_BIT_LED_Z80);
        mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
        if (m->delay_us) m->delay_us(1u, m->ctx);
        m->owner = JES_BUS_OWNER_NONE;
    }

    m->olata &= (uint8_t)~MCP_BIT_CPU_RESB;
    m->olatb &= (uint8_t)~MCP_BITB_Z80_RESB;
    mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
    mcp_write_reg(m, MCP23S17_REG_OLATB, m->olatb);
    m->reset_released = false;
    m->z80_reset_released = false;
    m->z80_busack_confirmed = false;

    if (m->pulse_z80_clk) {
        m->pulse_z80_clk(8u, m->ctx);
    }
    if (m->delay_us && hold_us > 0u) m->delay_us(hold_us, m->ctx);

    m->olata |= MCP_BIT_CPU_RESB;
    mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
    m->reset_released = true;
    if (prev_owner == JES_BUS_OWNER_Z80) {
        mcp_start_z80(m);
        return;
    }

    /* The Z80 is not next: end its reset and immediately clock it into ~BUSACK=0 High-Z before restoring bus owner! */
    m->olatb |= MCP_BITB_Z80_RESB;
    mcp_write_reg(m, MCP23S17_REG_OLATB, m->olatb);
    m->z80_reset_released = true;
    m->z80_start_over = true;
    (void)jes_mcp_park_z80_busack(m);

    if (prev_owner != JES_BUS_OWNER_NONE) {
        jes_mcp_set_bus_owner(m, prev_owner);
    }
}

void jes_mcp_pulse_w65c02_reset(jes_mcp23s17_t *m, uint32_t hold_us) {
    m->olata &= (uint8_t)~MCP_BIT_CPU_RESB;
    mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
    m->reset_released = false;
    if (m->delay_us && hold_us > 0u) m->delay_us(hold_us, m->ctx);
    m->olata |= MCP_BIT_CPU_RESB;
    mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
    m->reset_released = true;
}

void jes_mcp_pulse_z80_reset(jes_mcp23s17_t *m, uint32_t hold_us) {
    jes_bus_owner_t prev_owner = m->owner;
    /* Tri-state W65C02S before asserting Z80_RESB=0 (Z84C00 drives BUS_RW_N=1 during ~RESET=0!) */
    if (prev_owner != JES_BUS_OWNER_NONE) {
        m->olata &= (uint8_t)~(MCP_BIT_BE_6502 | MCP_BIT_Z80_BUSRQ_N |
                               MCP_BIT_LED_6502 | MCP_BIT_LED_Z80);
        mcp_write_reg(m, MCP23S17_REG_OLATA, m->olata);
        if (m->delay_us) m->delay_us(1u, m->ctx);
        m->owner = JES_BUS_OWNER_NONE;
    }

    mcp_hold_z80_reset(m);
    if (m->delay_us && hold_us > 0u) m->delay_us(hold_us, m->ctx);

    if (prev_owner == JES_BUS_OWNER_Z80) {
        mcp_start_z80(m);
        return;
    }
    m->olatb |= MCP_BITB_Z80_RESB;
    mcp_write_reg(m, MCP23S17_REG_OLATB, m->olatb);
    m->z80_reset_released = true;
    m->z80_start_over = true;
    (void)jes_mcp_park_z80_busack(m);

    if (prev_owner != JES_BUS_OWNER_NONE) {
        jes_mcp_set_bus_owner(m, prev_owner);
    }
}

/*
 * One Z84C00 ~NMI. The Z80 reacts to the falling edge and needs only about 80 ns low. The two SPI writes are
 * microseconds apart, so no Z80 clocks have to be counted. The Z80 remembers the edge while its clock is stopped
 * or the bus is taken away, so this works at any point of a bus cycle and during a ~BUSREQ drain.
 */
void __not_in_flash_func(jes_mcp_pulse_z80_nmi)(jes_mcp23s17_t *m) {
    m->olatb &= (uint8_t)~MCP_BITB_Z80_NMI_N;
    mcp_write_reg(m, MCP23S17_REG_OLATB, m->olatb);
    m->olatb |= MCP_BITB_Z80_NMI_N;
    mcp_write_reg(m, MCP23S17_REG_OLATB, m->olatb);
}

void jes_mcp_pulse_esp_reset(jes_mcp23s17_t *m, uint32_t hold_us) {
    /* Open-drain emulated warm reset on GPB3: OLATB.3=0, drive IODIRB.3=0 for hold_us, restore IODIRB.3=1 */
    m->olatb &= (uint8_t)~MCP_BITB_ESP_RST_N;
    mcp_write_reg(m, MCP23S17_REG_OLATB, m->olatb);
    m->iodirb &= (uint8_t)~MCP_BITB_ESP_RST_N;
    mcp_write_reg(m, MCP23S17_REG_IODIRB, m->iodirb);
    if (m->delay_us) m->delay_us(hold_us > 0u ? hold_us : 5000u, m->ctx);
    m->iodirb |= MCP_BITB_ESP_RST_N;
    mcp_write_reg(m, MCP23S17_REG_IODIRB, m->iodirb);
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
    if (fault) {
        m->acc_fault_latched = true;
        m->acc_attach_cnt = 0u;
        if (m->acc_vbus_en) {
            /* Immediate hardware overcurrent shutoff on J_ACC */
            jes_mcp_set_acc_vbus(m, false);
        }
    }
    return fault;
}

bool jes_mcp_service_acc_port(jes_mcp23s17_t *m) {
    /* 1. Immediate overcurrent ~FLG check */
    if (jes_mcp_poll_acc_fault(m)) {
        return false;
    }

    /* 2. USB-C Cold-Socket CC1/CC2 Rd Sink Detection (0 = 5.1k Rd attached; 1 = Open / 5V Charger) */
    uint8_t gpiob = mcp_read_reg(m, MCP23S17_REG_GPIOB);
    bool sink_rd = ((gpiob & MCP_BITB_ACC_CC1_SENSE) == 0u) ||
                   ((gpiob & MCP_BITB_ACC_CC2_SENSE) == 0u);

    if (sink_rd) {
        m->acc_detach_cnt = 0u;
        if (!m->acc_vbus_en && !m->acc_fault_latched) {
            if (++m->acc_attach_cnt >= JES_ACC_DEBOUNCE_TICKS) {
                m->acc_attach_cnt = JES_ACC_DEBOUNCE_TICKS;
                jes_mcp_set_acc_vbus(m, true);
            }
        }
    } else {
        m->acc_attach_cnt = 0u;
        if (++m->acc_detach_cnt >= JES_ACC_DEBOUNCE_TICKS) {
            m->acc_detach_cnt = JES_ACC_DEBOUNCE_TICKS;
            m->acc_fault_latched = false; /* Clear fault latch once cable is unplugged */
            if (m->acc_vbus_en) {
                jes_mcp_set_acc_vbus(m, false);
            }
        }
    }
    return m->acc_vbus_en;
}

/* ============================================================================
 * Hardware Dual-CPU ~M1 INTACK Helper
 * ============================================================================ */

uint8_t __not_in_flash_func(jes_hw_z80_handle_iorq_read)(jes_mcp23s17_t *m, jes_system_t *sys, uint16_t addr) {
    uint8_t gpiob = mcp_read_reg(m, MCP23S17_REG_GPIOB);
    if ((gpiob & MCP_BITB_Z80_M1_N) == 0u) {
        /* Hardware-exact Z84C00 INTACK (~M1 == 0 && ~IORQ == 0 && ~WR == 1) */
        if (sys->cpu_mode == JES_CPU_MODE_MICRONIX) return jes_mnx_int_ack(sys->mnx); /* CALL nn, for IM 0 */
        sys->z80_int_pending = false;
        return 0xFFu; /* RST 38H vector for IM 0 / ignored in IM 1 */
    }
    /* Hardware-exact Z84C00 IN instruction (~M1 == 1 && ~IORQ == 0 && ~WR == 1) */
    return jes_z80_io_read(sys, addr);
}
