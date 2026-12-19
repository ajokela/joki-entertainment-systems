/*
 * JES Phase 0 Rev 0.4 — RP2350B Dual-Core Console Main Firmware
 *
 * Core 0 (Real-Time Physical CPU Bus Engine):
 *   - Arbitrates physical U1A (W65C02S) and U1B (Z84C00 CMOS Z80) via U10 (MCP23S17-E/SS)
 *   - Runs all 4 silicon modes (NES 65C02, JES Native 9-Bit, Z80/SMS Solo, Dual-CPU Co-Op)
 *   - Services every memory & I/O bus transaction directly through portable firmware/chipset/jes_chipset.c
 *
 * Core 1 (Video / Audio / Wireless IPC / J_ACC Accessories):
 *   - Renders 256x240 scanlines -> RP2350B HSTX 640x480p60 HDMI
 *   - Polls ESP32-WROOM-32E over SPI1 for 4x Bluetooth gamepads & microSD ROM streaming
 *   - Monitors J_ACC AP2171WG-7 overcurrent & drives PIO-USB Host for Cart Docks / USB gamepads
 */

#include "jes_board_rev04.h"
#include "jes_selftest.h"
#include "jes_chipset.h"
#include "jes_bios_rom.h"
#include "jes_ipc_proto.h"
#include "jacc_cart_bridge.h"
#include <stdio.h>

#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "hardware/pio.h"
#include "hardware/clocks.h"
#include "jes_dual_cpu_bus.pio.h"

extern void     jes_hstx_hdmi_init(void);
extern void     jes_hstx_submit_scanline(uint16_t nes_y, const uint32_t *argb_256);
extern uint32_t jes_hstx_current_scanline(void);

static jes_system_t   g_sys;
static jes_mcp23s17_t g_mcp;
static uint32_t       g_scanline_argb[JES_SCREEN_W];

/* Backing ROM arenas (mapped into APS6404L 8MB QSPI PSRAM XIP window on Rev 0.4 hardware) */
static uint8_t *const g_prg_arena = (uint8_t *)0x11000000u; /* 2 MB PRG window in QSPI PSRAM */
static uint8_t *const g_chr_arena = (uint8_t *)0x11200000u; /* 512 KB CHR window in QSPI PSRAM */

static void spi1_mcp_xfer(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx) {
    (void)ctx;
    gpio_put(JES_PIN_EXP_CS_N, 0);
    spi_write_read_blocking(spi1, tx, rx, len);
    gpio_put(JES_PIN_EXP_CS_N, 1);
}

static void mcp_delay_us(uint32_t us, void *ctx) {
    (void)ctx;
    /* W65C02S needs >= 2 PHI2 edges and Z84C00 needs >= 3 CLK edges while RESB=0. */
    if (!g_mcp.reset_released && us >= 100u) {
        for (int i = 0; i < 8; i++) {
            gpio_put(JES_PIN_CPU_PHI2, 1);
            gpio_put(JES_PIN_Z80_CLK, 1);
            busy_wait_us_32(1);
            gpio_put(JES_PIN_CPU_PHI2, 0);
            gpio_put(JES_PIN_Z80_CLK, 0);
            busy_wait_us_32(1);
        }
        us = (us > 16u) ? (us - 16u) : 0u;
    }
    if (us > 0u) busy_wait_us_32(us);
}

static inline void set_data_bus_out(uint8_t val) {
    for (uint u = 0; u < 8; u++) {
        gpio_set_dir(JES_PIN_CPU_D_BASE + u, GPIO_OUT);
        gpio_put(JES_PIN_CPU_D_BASE + u, (val >> u) & 1u);
    }
}

static inline void set_data_bus_in(void) {
    for (uint u = 0; u < 8; u++) {
        gpio_set_dir(JES_PIN_CPU_D_BASE + u, GPIO_IN);
    }
}

static inline uint16_t read_addr_bus(void) {
    return (uint16_t)((gpio_get_all64() >> JES_PIN_CPU_A_BASE) & 0xFFFFu);
}

static inline uint8_t read_data_bus(void) {
    return (uint8_t)(gpio_get_all() & 0xFFu);
}

/* Execute `cycles` single-stepped PHI2 cycles on physical U1A (W65C02S) */
static void run_physical_65c02_cycles(uint32_t cycles) {
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_65C02);
    for (uint32_t c = 0; c < cycles; c++) {
        /* Drive active-low /NMI and /IRQ pins from chipset state */
        gpio_put(JES_PIN_CPU_NMIB, g_sys.nmi_pending ? 0 : 1);
        gpio_put(JES_PIN_CPU_IRQB, g_sys.irq_line_low ? 0 : 1);
        if (g_sys.nmi_pending) g_sys.nmi_pending = false;

        gpio_put(JES_PIN_CPU_PHI2, 0);
        set_data_bus_in();
        busy_wait_at_least_cycles(12);

        uint16_t addr = read_addr_bus();
        bool is_read  = gpio_get(JES_PIN_BUS_RW_N);
        bool is_sync  = gpio_get(JES_PIN_CPU_SYNC);

        if (is_read) {
            uint8_t val = jes_bus_read(&g_sys, addr, is_sync);
            set_data_bus_out(val);
            gpio_put(JES_PIN_CPU_PHI2, 1);
            busy_wait_at_least_cycles(24);
        } else {
            gpio_put(JES_PIN_CPU_PHI2, 1);
            busy_wait_at_least_cycles(20);
            uint8_t val = read_data_bus();
            jes_bus_write(&g_sys, addr, val);
        }
    }
    gpio_put(JES_PIN_CPU_PHI2, 0);
    set_data_bus_in();
}

/* Execute `tstates` clocked cycles on physical U1B (Z84C00 CMOS Z80) */
static void run_physical_z80_tstates(uint32_t tstates) {
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_Z80);
    bool prev_mreq = true, prev_iorq = true;
    for (uint32_t t = 0; t < tstates; t++) {
        gpio_put(JES_PIN_CPU_NMIB, g_sys.z80_nmi_pending ? 0 : 1);
        gpio_put(JES_PIN_CPU_IRQB, g_sys.z80_int_pending ? 0 : 1);

        gpio_put(JES_PIN_Z80_CLK, 1);
        busy_wait_at_least_cycles(16);

        bool mreq_n = gpio_get(JES_PIN_Z80_MREQ_QUAL_N);
        bool iorq_n = gpio_get(JES_PIN_Z80_IORQ_N);
        bool wr_n   = gpio_get(JES_PIN_BUS_RW_N);

        if (!mreq_n && prev_mreq) {
            uint16_t addr = read_addr_bus();
            if (wr_n) {
                set_data_bus_out(jes_z80_mem_read(&g_sys, addr));
            } else {
                set_data_bus_in();
                jes_z80_mem_write(&g_sys, addr, read_data_bus());
            }
        } else if (!iorq_n && prev_iorq) {
            uint16_t port = read_addr_bus();
            if (wr_n) {
                set_data_bus_out(jes_z80_io_read(&g_sys, port));
            } else {
                set_data_bus_in();
                jes_z80_io_write(&g_sys, port, read_data_bus());
            }
        } else if (mreq_n && iorq_n) {
            set_data_bus_in();
        }
        prev_mreq = mreq_n;
        prev_iorq = iorq_n;

        gpio_put(JES_PIN_Z80_CLK, 0);
        busy_wait_at_least_cycles(16);
    }
    set_data_bus_in();
}

static void selftest_hw_65c02_step(uint8_t (*mem_read)(uint16_t, void *),
                                   void (*mem_write)(uint16_t, uint8_t, void *),
                                   void *mctx, void *ctx) {
    (void)ctx;
    gpio_put(JES_PIN_CPU_NMIB, 1);
    gpio_put(JES_PIN_CPU_IRQB, 1);
    gpio_put(JES_PIN_CPU_PHI2, 0);
    set_data_bus_in();
    busy_wait_at_least_cycles(20);

    uint16_t addr = read_addr_bus();
    bool is_read  = gpio_get(JES_PIN_BUS_RW_N);
    if (is_read) {
        set_data_bus_out(mem_read(addr, mctx));
        gpio_put(JES_PIN_CPU_PHI2, 1);
        busy_wait_at_least_cycles(30);
    } else {
        gpio_put(JES_PIN_CPU_PHI2, 1);
        busy_wait_at_least_cycles(24);
        mem_write(addr, read_data_bus(), mctx);
    }
    gpio_put(JES_PIN_CPU_PHI2, 0);
    set_data_bus_in();
}

static void selftest_hw_z80_step(uint8_t (*mem_read)(uint16_t, void *),
                                 void (*mem_write)(uint16_t, uint8_t, void *),
                                 uint8_t (*io_read)(uint8_t, void *),
                                 void (*io_write)(uint8_t, uint8_t, void *),
                                 void *mctx, void *ctx) {
    (void)ctx;
    gpio_put(JES_PIN_CPU_NMIB, 1);
    gpio_put(JES_PIN_CPU_IRQB, 1);
    gpio_put(JES_PIN_Z80_CLK, 1);
    busy_wait_at_least_cycles(20); /* ~3.58 MHz safe 3.3V Z84C00 timing */

    bool mreq_n = gpio_get(JES_PIN_Z80_MREQ_QUAL_N);
    bool iorq_n = gpio_get(JES_PIN_Z80_IORQ_N);
    bool wr_n   = gpio_get(JES_PIN_BUS_RW_N);
    if (!mreq_n) {
        uint16_t addr = read_addr_bus();
        if (wr_n) set_data_bus_out(mem_read(addr, mctx));
        else { set_data_bus_in(); mem_write(addr, read_data_bus(), mctx); }
    } else if (!iorq_n) {
        uint8_t port = (uint8_t)(read_addr_bus() & 0xFFu);
        if (wr_n) set_data_bus_out(io_read(port, mctx));
        else { set_data_bus_in(); io_write(port, read_data_bus(), mctx); }
    } else {
        set_data_bus_in();
    }
    gpio_put(JES_PIN_Z80_CLK, 0);
    busy_wait_at_least_cycles(20);
}

static bool run_hw_bringup_selftest(void) {
    jes_selftest_hal_t hal = {
        .ctx = NULL,
        .step_65c02_cycle = selftest_hw_65c02_step,
        .step_z80_cycle   = selftest_hw_z80_step,
        .on_cpu_reset     = NULL,
    };
    jes_selftest_report_t rep;
    bool ok = jes_selftest_run(&g_mcp, &hal, &rep);
    printf("[JES SELFTEST] %s | U10_MCP=%d U11_AP2171=%d U1A_65C02=%d(0x%02X) U1B_Z80_3V3=%d(0x%02X) Z80_IO=%d(0x%02X)\n",
           ok ? "PASS" : "CHECK",
           rep.mcp_spi_ok, rep.ap2171_vbus_ok,
           rep.cpu_65c02_ok, rep.w65c02_observed_val,
           rep.cpu_z80_3v3_ok, rep.z80_observed_mem_val,
           rep.z80_io_ok, rep.z80_observed_io_val);
    return rep.ap2171_vbus_ok;
}

static void core1_media_and_ipc_entry(void) {
    jes_hstx_hdmi_init();
    while (true) {
        /* Poll AP2171WG-7 J_ACC overcurrent fault via MCP23S17 */
        (void)jes_mcp_poll_acc_fault(&g_mcp);
        /* Poll ESP32-WROOM-32E SPI1 IPC for 4x Bluepad32 controllers */
        uint8_t tx[12] = { JES_IPC_MAGIC0, JES_IPC_MAGIC1, JES_IPC_CMD_POLL_PADS, 0 };
        uint8_t rx[sizeof(jes_ipc_pad_state_t) + 12];
        gpio_put(JES_PIN_ESP_CS_N, 0);
        spi_write_read_blocking(spi1, tx, rx, sizeof(tx));
        gpio_put(JES_PIN_ESP_CS_N, 1);
        sleep_ms(4);
    }
}

int main(void) {
    /* 151.2 MHz system clock (6x 25.2 MHz CEA-861 HDMI pixel clock!) */
    set_sys_clock_khz(151200, true);
    stdio_init_all();

    /* Configure SPI1 for U10 MCP23S17 (10 MHz) and U3 ESP32 IPC */
    spi_init(spi1, 10000000);
    gpio_set_function(JES_PIN_SPI1_SCK,  GPIO_FUNC_SPI);
    gpio_set_function(JES_PIN_SPI1_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(JES_PIN_SPI1_MISO, GPIO_FUNC_SPI);
    gpio_init(JES_PIN_EXP_CS_N); gpio_set_dir(JES_PIN_EXP_CS_N, GPIO_OUT); gpio_put(JES_PIN_EXP_CS_N, 1);
    gpio_init(JES_PIN_ESP_CS_N); gpio_set_dir(JES_PIN_ESP_CS_N, GPIO_OUT); gpio_put(JES_PIN_ESP_CS_N, 1);

    /* Initialize POR-safe MCP23S17 bus arbiter (keeps both CPUs in reset & tri-stated) */
    jes_mcp_init(&g_mcp, spi1_mcp_xfer, mcp_delay_us, NULL);

    /* Configure shared dual-CPU bus GPIOs */
    for (uint u = 0; u < 8; u++)  { gpio_init(JES_PIN_CPU_D_BASE + u); gpio_set_dir(JES_PIN_CPU_D_BASE + u, GPIO_IN); }
    for (uint u = 0; u < 16; u++) { gpio_init(JES_PIN_CPU_A_BASE + u); gpio_set_dir(JES_PIN_CPU_A_BASE + u, GPIO_IN); }
    gpio_init(JES_PIN_CPU_PHI2);        gpio_set_dir(JES_PIN_CPU_PHI2, GPIO_OUT); gpio_put(JES_PIN_CPU_PHI2, 0);
    gpio_init(JES_PIN_Z80_CLK);         gpio_set_dir(JES_PIN_Z80_CLK, GPIO_OUT);  gpio_put(JES_PIN_Z80_CLK, 0);
    gpio_init(JES_PIN_CPU_IRQB);        gpio_set_dir(JES_PIN_CPU_IRQB, GPIO_OUT); gpio_put(JES_PIN_CPU_IRQB, 1);
    gpio_init(JES_PIN_CPU_NMIB);        gpio_set_dir(JES_PIN_CPU_NMIB, GPIO_OUT); gpio_put(JES_PIN_CPU_NMIB, 1);
    gpio_init(JES_PIN_BUS_RW_N);        gpio_set_dir(JES_PIN_BUS_RW_N, GPIO_IN);
    gpio_init(JES_PIN_CPU_SYNC);        gpio_set_dir(JES_PIN_CPU_SYNC, GPIO_IN);
    gpio_init(JES_PIN_Z80_MREQ_QUAL_N); gpio_set_dir(JES_PIN_Z80_MREQ_QUAL_N, GPIO_IN);
    gpio_init(JES_PIN_Z80_IORQ_N);      gpio_set_dir(JES_PIN_Z80_IORQ_N, GPIO_IN);

    /* Run quick non-destructive hardware IC bring-up self-test (logs over USB-CDC) */
    if (run_hw_bringup_selftest()) {
        jes_mcp_set_acc_vbus(&g_mcp, true); /* Power J_ACC 5V 1A host rail safely */
    }

    /* Initialize portable JES chipset + embedded 32KB W65C02S Boot Menu BIOS */
    jes_init(&g_sys, g_prg_arena, g_chr_arena);
    jes_load_bios(&g_sys, k_jes_bios_rom, sizeof(k_jes_bios_rom));

    /* Launch Core 1 HSTX HDMI & ESP32 IPC engine */
    multicore_launch_core1(core1_media_and_ipc_entry);

    /* Hold reset, grant bus to W65C02S for Boot BIOS, release CPU_RESB! */
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_65C02);
    jes_mcp_pulse_reset(&g_mcp, 5000u);

    /* Main 60 Hz scanline-synchronized dual-CPU execution loop */
    while (true) {
        jes_begin_frame(&g_sys);
        for (uint16_t y = 0; y < 262u; y++) {
            bool turbo = (g_sys.sys_ctrl & JES_SYS_TURBO_3M58) != 0;
            if (g_sys.cpu_mode == JES_CPU_MODE_6502_SOLO) {
                run_physical_65c02_cycles(turbo ? 228u : 114u);
            } else if (g_sys.cpu_mode == JES_CPU_MODE_Z80_SOLO || g_sys.cpu_mode == JES_CPU_MODE_SMS) {
                run_physical_z80_tstates(g_sys.cpu_mode == JES_CPU_MODE_SMS ? 228u : 254u);
            } else {
                /* Asymmetric Dual-CPU Co-Op: time-slice W65C02S + Z84C00 every scanline! */
                run_physical_65c02_cycles(228u);
                if (g_sys.z80_ctrl & JES_Z80_RUN) {
                    run_physical_z80_tstates(254u);
                }
            }
            if (y < JES_SCREEN_H) {
                jes_render_scanline(&g_sys, y, g_scanline_argb);
                jes_hstx_submit_scanline(y, g_scanline_argb);
            }
            jes_end_scanline(&g_sys, y);
        }
    }
    return 0;
}
