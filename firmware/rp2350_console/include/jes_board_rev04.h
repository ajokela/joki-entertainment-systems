#ifndef JES_BOARD_REV04_H
#define JES_BOARD_REV04_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "jes_chipset.h"
#include "jes_micronix.h"

/* ============================================================================
 * JES-01 Rev 0.7 Motherboard — Exact Verified Pin Map
 * Cross-checked against hardware/build_jes_phase0_pcb.py (Rev 0.7, 136x86mm)
 * (Header path retained as jes_board_rev04.h for #include compatibility.)
 * ============================================================================ */

/* Clock of the RP2350B, and the whole number of clocks that take at least `ns` */
#define JES_SYS_MHZ    144u
#define JES_CLOCKS(ns) (((ns) * JES_SYS_MHZ + 999u) / 1000u)
#define JES_BIT(pin)   (1u << (pin))

/* Shared Pure-3.3V Dual-CPU Bus (U1A W65C02S + U1B Z84C00 CMOS Z80) */
#define JES_PIN_CPU_D_BASE      0u   /* GPIO0..7   CPU_D0..CPU_D7 (PIO byte) */
#define JES_PIN_PSRAM_CS_N      8u   /* GPIO8      U5 APS6404L-3SQR 8MB QSPI PSRAM */
#define JES_PIN_CPU_PHI2        9u   /* GPIO9      W65C02S PHI2 clock (via R6 33R) */
#define JES_PIN_BUS_RW_N        10u  /* GPIO10     Shared 65C02 R/W & Z80 /WR */
#define JES_PIN_CPU_SYNC        11u  /* GPIO11     W65C02S SYNC (opcode fetch) */

/* RP2350B HSTX Straight-Line HDMI Differential Pairs (via 8x 270R) */
#define JES_PIN_HSTX_BASE       12u  /* GPIO12..19 CKN, CKP, D0N, D0P, D1N, D1P, D2N, D2P */

/* Dedicated USB-C 2.0 Host Accessories Bus (J_ACC, PIO-USB) */
#define JES_PIN_USB_HOST_DP     20u  /* GPIO20     J_ACC D+ (adjacent to D- for PIO-USB) */
#define JES_PIN_USB_HOST_DM     21u  /* GPIO21     J_ACC D- */

/* CPU Interrupts & Z80 Clock / Strobes */
#define JES_PIN_CPU_IRQB        22u  /* GPIO22     Shared /IRQ (65C02) & /INT (Z80) */
#define JES_PIN_CPU_NMIB        23u  /* GPIO23     65C02 /NMI only (3.3k PU). The Z80 /NMI is U10 GPB6 */
#define JES_PIN_Z80_CLK         24u  /* GPIO24     Z84C00 CLK (via R40 33R) */

/* SPI1 Bus (Shared between U10 MCP23S17-E/SS and U3 ESP32-WROOM-32E IPC, Mode 3) */
#define JES_PIN_EXP_CS_N        25u  /* GPIO25     U10 MCP23S17-E/SS ~CS */
#define JES_PIN_SPI1_SCK        26u  /* GPIO26     IPC_SPI_SCK */
#define JES_PIN_SPI1_MOSI       27u  /* GPIO27     IPC_SPI_MOSI */
#define JES_PIN_SPI1_MISO       28u  /* GPIO28     IPC_SPI_MISO */
#define JES_PIN_ESP_CS_N        29u  /* GPIO29     U3 ESP32 IPC_SPI_CSN (also enables its MISO buffer U16) */

/* Hardware-Filtered Z80 Bus Strobes (U8 74LVC1G08 + U9 74LVC1G32 filter DRAM refresh) */
#define JES_PIN_Z80_MREQ_QUAL_N 30u  /* GPIO30     Z80_MREQ_QUAL_N = /MREQ | (/RD & /WR) */
#define JES_PIN_Z80_IORQ_N      31u  /* GPIO31     Z80 /IORQ */

/* 16-Bit Shared CPU Address Bus */
#define JES_PIN_CPU_A_BASE      32u  /* GPIO32..47 CPU_A0..CPU_A15 (PIO halfword) */

/* ============================================================================
 * U10 MCP23S17-E/SS (POR Hi-Z Safe Control Expander, SPI1 Mode 3 @ 7.2MHz, Addr 0)
 * ============================================================================ */
#define MCP23S17_OP_WRITE       0x40u
#define MCP23S17_OP_READ        0x41u
#define MCP23S17_REG_IODIRA     0x00u
#define MCP23S17_REG_IODIRB     0x01u
#define MCP23S17_REG_IOCON      0x0Au
#define MCP23S17_REG_GPPUA      0x0Cu
#define MCP23S17_REG_GPPUB      0x0Du
#define MCP23S17_REG_GPIOA      0x12u
#define MCP23S17_REG_GPIOB      0x13u
#define MCP23S17_REG_OLATA      0x14u
#define MCP23S17_REG_OLATB      0x15u

/* Port A Bit Assignments (Pins 21..28) */
#define MCP_BIT_CPU_RESB        (1u << 0) /* Pin 21: 0=Reset W65C02S (U1A), 1=Run (10k PD) */
#define MCP_BIT_BE_6502         (1u << 1) /* Pin 22: 1=W65C02S Bus Enable (10k PD) */
#define MCP_BIT_Z80_BUSRQ_N     (1u << 2) /* Pin 23: 1=Z80 Run, 0=Z80 ~BUSREQ (10k PD) */
#define MCP_BIT_ACC_VBUS_EN     (1u << 3) /* Pin 24: U11 AP2171WG-7 5V Host EN (10k PD) */
#define MCP_BIT_LED_6502        (1u << 4) /* Pin 25: D3 Orange W65C02S Activity LED */
#define MCP_BIT_LED_Z80         (1u << 5) /* Pin 26: D4 Z84C00 Activity LED */
#define MCP_BIT_LED_ACC         (1u << 6) /* Pin 27: D5 Green USB-H Activity LED */
#define MCP_BIT_ACC_FAULT_N     (1u << 7) /* Pin 28 (INPUT): U11 AP2171WG-7 ~FLG (10k PU) */

/* Port B Bit Assignments (Pins 1..8, NEW in JES-01 Rev 0.6; GPB6 NEW in Rev 0.7; GPB7 not connected) */
#define MCP_BITB_Z80_RESB       (1u << 0) /* Pin 1 (OUTPUT): Z84C00 ~RESET (0=Reset, 1=Run, 10k PD) */
#define MCP_BITB_Z80_BUSAK_N    (1u << 1) /* Pin 2 (INPUT):  Z84C00 ~BUSACK (0=Z80 Hi-Z Confirmed, 10k PU) */
#define MCP_BITB_Z80_M1_N       (1u << 2) /* Pin 3 (INPUT):  Z84C00 ~M1 (0=Opcode Fetch / INTACK, 10k PU) */
#define MCP_BITB_ESP_RST_N      (1u << 3) /* Pin 4 (OD):     ESP32 EN warm-reset (IODIRB.3=1 Hi-Z; 0 for 5ms) */
#define MCP_BITB_ACC_CC1_SENSE  (1u << 4) /* Pin 5 (INPUT):  0=Rd Sink Attached, 1=Open/5V Charger (Rp=36k) */
#define MCP_BITB_ACC_CC2_SENSE  (1u << 5) /* Pin 6 (INPUT):  0=Rd Sink Attached, 1=Open/5V Charger (Rp=36k) */
#define MCP_BITB_Z80_NMI_N      (1u << 6) /* Pin 7 (OUTPUT): Z84C00 ~NMI (0=Asserted, idles at 1, 10k PU R72) */

/* Normal Port B IODIRB: GPB0 (Z80_RESB) & GPB6 (Z80_NMI_N) OUTPUT=0; the rest INPUT/Hi-Z=1
 * (GPB3 ESP_RST_N open-drain Hi-Z) */
#define MCP_IODIRB_DEFAULT      ((uint8_t)~(MCP_BITB_Z80_RESB | MCP_BITB_Z80_NMI_N))
#define JES_ACC_DEBOUNCE_TICKS  3u

/* Strict Break-Before-Make Dual-CPU Bus Owner */
typedef enum {
    JES_BUS_OWNER_NONE  = 0, /* Both W65C02S (BE=0) and Z84C00 (~BUSACK=0) tri-stated */
    JES_BUS_OWNER_65C02 = 1, /* BE_6502=1, Z80_BUSRQ_N=0 (~BUSACK=0 confirmed) */
    JES_BUS_OWNER_Z80   = 2, /* BE_6502=0, Z80_BUSRQ_N=1 */
} jes_bus_owner_t;

typedef struct {
    void (*spi_xfer)(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx);
    void (*delay_us)(uint32_t us, void *ctx);
    void (*pulse_z80_clk)(uint32_t cycles, void *ctx); /* Clocks Z80_CLK with RP2350B D0..7 Hi-Z */
    void (*service_z80_tstate)(void *ctx);             /* Full bus-servicing Z80 T-state for ~BUSREQ drain */
    void *ctx;
    void *service_z80_ctx;
    uint8_t olata;
    uint8_t olatb;
    uint8_t iodirb;
    jes_bus_owner_t owner;
    bool reset_released;      /* W65C02S CPU_RESB == 1 */
    bool z80_reset_released;  /* Z84C00  Z80_RESB == 1 */
    bool z80_busack_confirmed;
    bool z80_start_over;      /* The Z80 was only parked since its reset: reset it again before it gets the bus */
    bool acc_vbus_en;
    bool acc_fault_latched;
    uint8_t acc_attach_cnt;
    uint8_t acc_detach_cnt;
    uint32_t z80_busack_clocks;
} jes_mcp23s17_t;

void    jes_mcp_init(jes_mcp23s17_t *m,
                     void (*spi_xfer)(const uint8_t *, uint8_t *, size_t, void *),
                     void (*delay_us)(uint32_t, void *),
                     void *ctx);
void    jes_mcp_set_z80_clock_cb(jes_mcp23s17_t *m,
                                 void (*pulse_z80_clk)(uint32_t cycles, void *ctx));
void    jes_mcp_set_z80_service_cb(jes_mcp23s17_t *m,
                                   void (*service_z80_tstate)(void *ctx),
                                   void *service_ctx);
uint8_t jes_mcp_read_gpiob(jes_mcp23s17_t *m);
bool    jes_mcp_park_z80_busack(jes_mcp23s17_t *m);
void    jes_mcp_set_bus_owner(jes_mcp23s17_t *m, jes_bus_owner_t owner);
void    jes_mcp_pulse_reset(jes_mcp23s17_t *m, uint32_t hold_us);
void    jes_mcp_pulse_w65c02_reset(jes_mcp23s17_t *m, uint32_t hold_us);
void    jes_mcp_pulse_z80_reset(jes_mcp23s17_t *m, uint32_t hold_us);
void    jes_mcp_pulse_z80_nmi(jes_mcp23s17_t *m); /* One Z84C00 ~NMI on GPB6: low, then high again */
void    jes_mcp_pulse_esp_reset(jes_mcp23s17_t *m, uint32_t hold_us);
void    jes_mcp_set_acc_vbus(jes_mcp23s17_t *m, bool enable);
bool    jes_mcp_poll_acc_fault(jes_mcp23s17_t *m); /* Returns true & cuts VBUS on overcurrent */
bool    jes_mcp_service_acc_port(jes_mcp23s17_t *m); /* Cold-socket CC1/CC2 Rd attach gating + fault cutoff */

/* Hardware Dual-CPU Interrupt & ~M1 INTACK Helpers (inlined into SRAM bus loops & unit tests) */
static inline bool jes_hw_65c02_step_nmi(jes_system_t *sys, uint8_t *nmi_hold_cnt) {
    if (sys->nmi_delay > 0u) {
        if (--sys->nmi_delay == 0u) {
            if ((sys->ppu_status & 0x80u) || sys->native_unlocked) {
                sys->nmi_pending = true;
            }
        }
    }
    if (sys->nmi_pending) {
        sys->nmi_pending = false;
        /* WDC W65C02S spec requires /NMIB held LOW for >= 2 full PHI2 cycles: 3 low, then 1 to release.
         * The bus loop stops calling this once the count is 0, so the release has to be part of the count.
         * Otherwise the line stays low and the next NMI has no falling edge. */
        if (*nmi_hold_cnt < 4u) *nmi_hold_cnt = 4u;
    }
    bool nmi_low = (*nmi_hold_cnt > 1u);
    if (*nmi_hold_cnt > 0u) {
        (*nmi_hold_cnt)--;
    }
    return nmi_low;
}

static inline bool jes_hw_z80_irq_low(const jes_system_t *sys) {
    return sys->z80_int_pending ||
           (sys->cpu_mode == JES_CPU_MODE_SMS && sys->irq_line_low) ||
           (sys->cpu_mode == JES_CPU_MODE_MICRONIX && sys->mnx->int_line);
}

/* Send a pending Z80 NMI (Master System Pause button or co-op port $4136), one pulse per request */
static inline void jes_hw_z80_send_pending_nmi(jes_mcp23s17_t *m, jes_system_t *sys) {
    if (__builtin_expect(sys->z80_nmi_pending, 0)) {
        sys->z80_nmi_pending = false;
        jes_mcp_pulse_z80_nmi(m);
    }
}

uint8_t jes_hw_z80_handle_iorq_read(jes_mcp23s17_t *m, jes_system_t *sys, uint16_t addr);

/*
 * Persistent Physical Z84C00 M-Cycle State Machine (FW-NEW-1):
 *   - Persists prev_mreq_n / prev_iorq_n / driving_data across scanline slices so a multi-T-state
 *     Z80 read or write NEVER gets truncated mid-M-cycle or double-strobed at slice boundaries.
 *   - Tracks tstate_overrun when finishing an in-flight M-cycle past the scanline budget and
 *     subtracts it from the next slice's budget so cumulative Z80 clock frequency stays exact.
 */
typedef struct {
    bool     prev_mreq_n;
    bool     prev_iorq_n;
    bool     driving_data;
    uint8_t  latched_read;
    bool     int_low;       /* Level that the shared interrupt line was last set to for the Z80 */
    bool     int_seen;      /* It was low at some time in this slice or at the end of the last one */
    bool     int_ended;     /* Micronix: it went high again in this slice. The Z80 may still answer in the next one. */
    uint32_t tstate_overrun;
} jes_z80_bus_state_t;

static inline void jes_z80_bus_state_reset(jes_z80_bus_state_t *st) {
    st->prev_mreq_n    = true;
    st->prev_iorq_n    = true;
    st->driving_data   = false;
    st->latched_read   = 0xFFu;
    st->int_low        = true;
    st->int_seen       = true;
    st->int_ended      = false;
    st->tstate_overrun = 0u;
}

/*
 * An interrupt acknowledge looks like a port read, and only ~M1 tells them apart. ~M1 is on U10, and reading it takes 4 us:
 * more than ten instructions. But the Z80 acknowledges only an interrupt that it saw, so while the line has been high for a
 * whole slice, every read is a port read.
 */
static inline void jes_hw_z80_begin_slice(jes_z80_bus_state_t *st) {
    st->int_seen = st->int_low;
}

/* Returns the level for the interrupt line, true = low, and remembers it */
static inline bool jes_hw_z80_note_int(jes_z80_bus_state_t *st, const jes_system_t *sys) {
    bool low = jes_hw_z80_irq_low(sys);
    st->int_low = low;
    if (low) st->int_seen = true;
    return low;
}

static inline uint32_t jes_hw_z80_budget_for_slice(jes_z80_bus_state_t *st, uint32_t requested_tstates) {
    if (st->tstate_overrun >= requested_tstates) {
        st->tstate_overrun -= requested_tstates;
        return 0u;
    }
    uint32_t target = requested_tstates - st->tstate_overrun;
    st->tstate_overrun = 0u;
    return target;
}

static inline void jes_hw_z80_record_slice_end(jes_z80_bus_state_t *st,
                                               uint32_t target_tstates,
                                               uint32_t executed_tstates) {
    if (executed_tstates > target_tstates) {
        st->tstate_overrun += (executed_tstates - target_tstates);
    }
}

/* Returns true if the current rising-edge strobe begins a Z80 write (caller must float D0..7 BEFORE sampling!) */
static inline bool jes_hw_z80_is_write_edge(const jes_z80_bus_state_t *st,
                                            bool mreq_n,
                                            bool iorq_n,
                                            bool wr_n) {
    return ((!mreq_n && st->prev_mreq_n) || (!iorq_n && st->prev_iorq_n)) && !wr_n;
}

/* Evaluates Z84C00 strobes while Z80_CLK == 1; sets st->driving_data & st->latched_read */
static inline void jes_hw_z80_on_clk_high(jes_z80_bus_state_t *st,
                                          jes_mcp23s17_t *mcp,
                                          jes_system_t *sys,
                                          bool mreq_n,
                                          bool iorq_n,
                                          bool wr_n,
                                          uint16_t addr,
                                          uint8_t write_data) {
    if (!mreq_n && st->prev_mreq_n) {
        if (wr_n) {
            st->latched_read = jes_z80_mem_read(sys, addr);
            st->driving_data = true;
        } else {
            st->driving_data = false;
            jes_z80_mem_write(sys, addr, write_data);
        }
    } else if (!iorq_n && st->prev_iorq_n) {
        if (wr_n) {
            st->latched_read = st->int_seen ? jes_hw_z80_handle_iorq_read(mcp, sys, addr) : jes_z80_io_read(sys, addr);
            st->driving_data = true;
        } else {
            st->driving_data = false;
            jes_z80_io_write(sys, addr, write_data);
        }
    } else if (mreq_n && iorq_n) {
        st->driving_data = false;
    }
    st->prev_mreq_n = mreq_n;
    st->prev_iorq_n = iorq_n;
}

/* Evaluates Z84C00 strobes after Z80_CLK == 0 settle; returns true iff M-cycle is completely idle */
static inline bool jes_hw_z80_on_clk_low_check_idle(jes_z80_bus_state_t *st,
                                                    bool post_mreq_n,
                                                    bool post_iorq_n) {
    if (post_mreq_n && post_iorq_n) {
        st->driving_data = false;
        st->prev_mreq_n  = true;
        st->prev_iorq_n  = true;
        return true;
    }
    return false;
}

#endif /* JES_BOARD_REV04_H */
