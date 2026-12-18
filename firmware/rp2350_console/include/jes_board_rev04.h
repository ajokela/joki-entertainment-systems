#ifndef JES_BOARD_REV04_H
#define JES_BOARD_REV04_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* ============================================================================
 * JES Phase 0 Rev 0.4 Motherboard — Exact Verified Pin Map
 * Cross-checked against hardware/build_jes_phase0_pcb.py (Rev 0.4, 136x86mm)
 * ============================================================================ */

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

/* Shared Dual-CPU Interrupts & Z80 Clock / Strobes */
#define JES_PIN_CPU_IRQB        22u  /* GPIO22     Shared /IRQ (65C02) & /INT (Z80) */
#define JES_PIN_CPU_NMIB        23u  /* GPIO23     Shared /NMI */
#define JES_PIN_Z80_CLK         24u  /* GPIO24     Z84C00 CLK (via R40 33R) */

/* SPI1 Bus (Shared between U10 MCP23S17-E/SS and U3 ESP32-WROOM-32E IPC) */
#define JES_PIN_EXP_CS_N        25u  /* GPIO25     U10 MCP23S17-E/SS ~CS */
#define JES_PIN_SPI1_SCK        26u  /* GPIO26     IPC_SPI_SCK */
#define JES_PIN_SPI1_MOSI       27u  /* GPIO27     IPC_SPI_MOSI */
#define JES_PIN_SPI1_MISO       28u  /* GPIO28     IPC_SPI_MISO */
#define JES_PIN_ESP_CS_N        29u  /* GPIO29     U3 ESP32 IPC_SPI_CSN */

/* Hardware-Filtered Z80 Bus Strobes (U8 74LVC1G08 + U9 74LVC1G32 filter DRAM refresh) */
#define JES_PIN_Z80_MREQ_QUAL_N 30u  /* GPIO30     Z80_MREQ_QUAL_N = /MREQ | (/RD & /WR) */
#define JES_PIN_Z80_IORQ_N      31u  /* GPIO31     Z80 /IORQ */

/* 16-Bit Shared CPU Address Bus */
#define JES_PIN_CPU_A_BASE      32u  /* GPIO32..47 CPU_A0..CPU_A15 (PIO halfword) */

/* ============================================================================
 * U10 MCP23S17-E/SS (POR Hi-Z Safe Control Expander, SPI1 @ 10MHz, Addr 0)
 * ============================================================================ */
#define MCP23S17_OP_WRITE       0x40u
#define MCP23S17_OP_READ        0x41u
#define MCP23S17_REG_IODIRA     0x00u
#define MCP23S17_REG_IODIRB     0x01u
#define MCP23S17_REG_IOCON      0x0Au
#define MCP23S17_REG_GPPUA      0x0Cu
#define MCP23S17_REG_GPIOA      0x12u
#define MCP23S17_REG_OLATA      0x14u

/* Port A Bit Assignments (Matches hardware/build_jes_phase0_pcb.py U10 Pins 21..28) */
#define MCP_BIT_CPU_RESB        (1u << 0) /* Pin 21: 0=Reset both CPUs, 1=Run (10k PD) */
#define MCP_BIT_BE_6502         (1u << 1) /* Pin 22: 1=W65C02S Bus Enable (10k PD) */
#define MCP_BIT_Z80_BUSRQ_N     (1u << 2) /* Pin 23: 1=Z80 Run, 0=Z80 Hi-Z (10k PD) */
#define MCP_BIT_ACC_VBUS_EN     (1u << 3) /* Pin 24: U11 AP2171WG-7 5V Host EN (10k PD) */
#define MCP_BIT_LED_6502        (1u << 4) /* Pin 25: D3 Amber W65C02S Activity LED */
#define MCP_BIT_LED_Z80         (1u << 5) /* Pin 26: D4 Cyan Z84C00 Activity LED */
#define MCP_BIT_LED_ACC         (1u << 6) /* Pin 27: D5 Green USB-H Activity LED */
#define MCP_BIT_ACC_FAULT_N     (1u << 7) /* Pin 28 (INPUT): U11 AP2171WG-7 ~FLG (10k PU) */

/* Strict Break-Before-Make Dual-CPU Bus Owner */
typedef enum {
    JES_BUS_OWNER_NONE  = 0, /* Both W65C02S and Z84C00 tri-stated */
    JES_BUS_OWNER_65C02 = 1, /* BE_6502=1, Z80_BUSRQ_N=0 */
    JES_BUS_OWNER_Z80   = 2, /* BE_6502=0, Z80_BUSRQ_N=1 */
} jes_bus_owner_t;

typedef struct {
    void (*spi_xfer)(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx);
    void (*delay_us)(uint32_t us, void *ctx);
    void *ctx;
    uint8_t olata;
    jes_bus_owner_t owner;
    bool reset_released;
    bool acc_vbus_en;
} jes_mcp23s17_t;

void jes_mcp_init(jes_mcp23s17_t *m,
                  void (*spi_xfer)(const uint8_t *, uint8_t *, size_t, void *),
                  void (*delay_us)(uint32_t, void *),
                  void *ctx);
void jes_mcp_set_bus_owner(jes_mcp23s17_t *m, jes_bus_owner_t owner);
void jes_mcp_pulse_reset(jes_mcp23s17_t *m, uint32_t hold_us);
void jes_mcp_set_acc_vbus(jes_mcp23s17_t *m, bool enable);
bool jes_mcp_poll_acc_fault(jes_mcp23s17_t *m); /* Returns true & cuts VBUS on overcurrent */

#endif /* JES_BOARD_REV04_H */
