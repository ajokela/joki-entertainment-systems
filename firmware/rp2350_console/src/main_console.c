/*
 * JES Phase 0 Rev 0.5 — RP2350B Dual-Core Console Main Firmware
 *
 * Dual-PLL Integer-Exact Clock Tree (from 12.000 MHz ABM8-272-T3 Y1):
 *   pll_sys = 240.000 MHz -> clk_sys = 120.000 MHz (PIO-USB exact 10x 12 Mbps, QMI PSRAM 60 MHz)
 *                         -> clk_usb =  48.000 MHz (J_USB native Device CDC debug console)
 *   pll_usb = 126.000 MHz -> clk_hstx = 126.000 MHz (252 Mbps/lane DDR = exact 25.200 MHz CEA-861)
 *
 * Core 0 (Real-Time Physical Dual-CPU Bus Engine & Chipset):
 *   - Arbitrates physical U1A (W65C02S) and U1B (Z84C00 CMOS Z80) via U10 (MCP23S17-E/SS)
 *   - Services every memory & I/O bus transaction directly through firmware/chipset/jes_chipset.c
 *   - Renders 256x240 video into SRAM RGB565 framebuffer & 48 kHz stereo audio into HDMI ringbuffer
 *   - Handles BIOS ROM launch, .sav persistence, Home-button Hardware OSD, Select+Start reset,
 *     and J_ACC NES/SMS Cartridge Reader Dock hot-loading
 *
 * Core 1 (HDMI Video+Audio / ESP32 Bluepad32 IPC / J_ACC PIO-USB Host):
 *   - Runs 640x480p60 HDMI + 48 kHz L-PCM Audio Data Islands via HSTX DMA IRQ
 *   - Polls U3 (ESP32-WROOM-32E) over spinlock-guarded SPI1 for 4x Bluetooth gamepads
 *   - Monitors U11 (AP2171WG-7) J_ACC overcurrent fault & runs TinyUSB Host (PIO-USB GPIO20/21)
 */

#include "jes_board_rev04.h"
#include "jes_psram.h"
#include "jes_selftest.h"
#include "jes_chipset.h"
#include "jes_bios_rom.h"
#include "jes_osd.h"
#include "jes_ipc_proto.h"
#include "esp32_ipc_client.h"
#include "jacc_cart_bridge.h"
#include "jacc_pio_usb.h"

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/critical_section.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "hardware/pio.h"
#include "hardware/pll.h"
#include "hardware/clocks.h"
#include "tusb.h"
#include "jes_dual_cpu_bus.pio.h"

/* HSTX HDMI Video + 48 kHz Audio interface (src/hstx_hdmi.c) */
extern void      jes_hstx_hdmi_init(void);
extern void      jes_hstx_submit_scanline(uint16_t nes_y, const uint32_t *argb_256);
extern uint32_t  jes_hstx_push_audio(const int16_t *stereo_lr, uint32_t frames);
extern uint16_t *jes_hstx_framebuffer_rgb565(void);
extern void      jes_hstx_set_aspect_4_3(bool wide_4_3);
extern uint32_t  jes_hstx_frame_count(void);
extern void      jes_usb_cdc_stdio_init(void);

static jes_system_t       g_sys;
static jes_mcp23s17_t     g_mcp;
static esp_ipc_client_t   g_esp;
static jacc_cart_client_t g_jacc;
static jes_osd_state_t    g_osd;
static critical_section_t g_spi1_lock;

static uint32_t g_scanline_argb[JES_SCREEN_W];
static int16_t  g_audio_frame[(JES_AUDIO_RATE / 60u) * 2u];

/* Cross-core shared controller, BT keyboard SPSC queue & system status (Core 1 -> Core 0) */
#define HW_KBD_RING_SZ 128u
static volatile jes_ipc_pad_state_t g_live_pads;
static volatile uint8_t g_bt_kbd_ring[HW_KBD_RING_SZ];
static volatile uint8_t g_bt_kbd_head = 0u;
static volatile uint8_t g_bt_kbd_tail = 0u;
static volatile bool g_core1_pause_ipc = false; /* Core 0 pauses Core 1 SPI1 polls during bulk SD reads */
static volatile bool g_core1_ipc_paused = false;

static int      g_active_rom_idx   = -1; /* -1 = BIOS menu, >=0 = microSD ROM, -2 = J_ACC physical cart */
static bool     g_pending_launch   = false;
static uint8_t  g_pending_rom_idx  = 0u;
static bool     g_prev_home_combo  = false;
static bool     g_prev_theme_combo = false;
static uint8_t  g_reset_hold_frames = 0u;

/* Optional J_USB Device CDC mirror for RetroShield Z80 SBC UART TX */
static void hw_sbc_uart_tx_cb(uint8_t ch, void *user_data) {
    (void)user_data;
    if (tud_cdc_connected() && tud_cdc_write_available() > 0u) {
        tud_cdc_write_char((char)ch);
        if (ch == '\n' || ch == '\r' || tud_cdc_write_available() < 16u) {
            tud_cdc_write_flush();
        }
    }
}

/* 8 MB APS6404L PSRAM arenas (XIP M1 cached window 0x11000000..0x117FFFFF) */
static uint8_t *const g_prg_arena     = (uint8_t *)JES_PSRAM_PRG_ADDR;
static uint8_t *const g_chr_arena     = (uint8_t *)JES_PSRAM_CHR_ADDR;
static uint8_t *const g_rom_stage_buf = (uint8_t *)JES_PSRAM_STAGE_ADDR;

/* ============================================================================
 * Dual-PLL Integer-Exact Clock Tree Initialization
 *   pll_sys = 240 MHz -> clk_sys = 120 MHz, clk_usb = 48 MHz
 *   pll_usb = 126 MHz -> clk_hstx = 126 MHz (25.2 MHz CEA-861 HDMI pixel clock)
 * ============================================================================ */
static void configure_jes_clocks(void) {
    /* 1. Move clk_sys & clk_peri temporarily to XOSC (12 MHz) while re-locking pll_sys */
    clock_configure(clk_sys,
                    CLOCKS_CLK_SYS_CTRL_SRC_VALUE_CLK_REF,
                    0,
                    12 * MHZ,
                    12 * MHZ);

    /* 2. Lock pll_sys = 240.000 MHz (12 MHz * 100 = 1200 MHz VCO, postdiv1=5, postdiv2=1) */
    pll_init(pll_sys, 1, 1200 * MHZ, 5, 1);

    /* 3. clk_sys = 120.000 MHz (240 / 2), clk_peri = 120.000 MHz */
    clock_configure(clk_sys,
                    CLOCKS_CLK_SYS_CTRL_SRC_VALUE_CLKSRC_CLK_SYS_AUX,
                    CLOCKS_CLK_SYS_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS,
                    240 * MHZ,
                    120 * MHZ);
    clock_configure(clk_peri,
                    0,
                    CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS,
                    120 * MHZ,
                    120 * MHZ);

    /* 4. Re-route clk_usb = 48.000 MHz from pll_sys (240 MHz / 5 = exact 48.000 MHz!) */
    clock_configure(clk_usb,
                    0,
                    CLOCKS_CLK_USB_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS,
                    240 * MHZ,
                    48 * MHZ);

    /* 5. Re-lock pll_usb = 126.000 MHz (12 MHz * 63 = 756 MHz VCO, postdiv1=6, postdiv2=1) */
    pll_init(pll_usb, 1, 756 * MHZ, 6, 1);

    /* 6. Drive clk_hstx = 126.000 MHz from pll_usb (exact 252 Mbps/lane DDR = 25.200 MHz!) */
    clock_configure(clk_hstx,
                    0,
                    CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLKSRC_PLL_USB,
                    126 * MHZ,
                    126 * MHZ);
}

/* ============================================================================
 * Spinlock-Guarded Shared SPI1 Transport (U10 MCP23S17 + U3 ESP32-WROOM-32E)
 * ============================================================================ */
static void spi1_mcp_xfer(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx) {
    (void)ctx;
    critical_section_enter_blocking(&g_spi1_lock);
    gpio_put(JES_PIN_EXP_CS_N, 0);
    spi_write_read_blocking(spi1, tx, rx, len);
    gpio_put(JES_PIN_EXP_CS_N, 1);
    critical_section_exit(&g_spi1_lock);
}

static void spi1_esp_xfer(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx) {
    (void)ctx;
    critical_section_enter_blocking(&g_spi1_lock);
    gpio_put(JES_PIN_ESP_CS_N, 0);
    spi_write_read_blocking(spi1, tx, rx, len);
    gpio_put(JES_PIN_ESP_CS_N, 1);
    critical_section_exit(&g_spi1_lock);
}

static void bus_delay_us(uint32_t us, void *ctx) {
    (void)ctx;
    if (us > 0u) busy_wait_us_32(us);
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

static void pause_core1_ipc(bool pause) {
    g_core1_pause_ipc = pause;
    if (pause) {
        while (!g_core1_ipc_paused) {
            tight_loop_contents();
        }
    }
}

/* ============================================================================
 * Fast Masked SIO Physical Bus Helpers (GPIO0..7 = D0..D7, GPIO32..47 = A0..A15)
 * ============================================================================ */
static inline void set_data_bus_out(uint8_t val) {
    gpio_put_masked(0xFFu, (uint32_t)val);
    gpio_set_dir_masked(0xFFu, 0xFFu);
}

static inline void set_data_bus_in(void) {
    gpio_set_dir_masked(0xFFu, 0x00u);
}

static inline uint16_t read_addr_bus(void) {
    return (uint16_t)((gpio_get_all64() >> JES_PIN_CPU_A_BASE) & 0xFFFFu);
}

static inline uint8_t read_data_bus(void) {
    return (uint8_t)(gpio_get_all() & 0xFFu);
}

/* Execute `cycles` single-stepped PHI2 cycles on physical U1A (W65C02S) */
static void run_physical_65c02_cycles(uint32_t cycles, bool turbo) {
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_65C02);
    for (uint32_t c = 0; c < cycles; c++) {
        gpio_put(JES_PIN_CPU_NMIB, g_sys.nmi_pending ? 0 : 1);
        gpio_put(JES_PIN_CPU_IRQB, g_sys.irq_line_low ? 0 : 1);
        if (g_sys.nmi_pending) g_sys.nmi_pending = false;

        gpio_put(JES_PIN_CPU_PHI2, 0);
        set_data_bus_in();
        busy_wait_at_least_cycles(10); /* ~83 ns setup at 120 MHz */

        uint16_t addr = read_addr_bus();
        bool is_read  = gpio_get(JES_PIN_BUS_RW_N);
        bool is_sync  = gpio_get(JES_PIN_CPU_SYNC);

        if (is_read) {
            uint8_t val = jes_bus_read(&g_sys, addr, is_sync);
            set_data_bus_out(val);
            gpio_put(JES_PIN_CPU_PHI2, 1);
            busy_wait_at_least_cycles(18);
        } else {
            gpio_put(JES_PIN_CPU_PHI2, 1);
            busy_wait_at_least_cycles(16);
            uint8_t val = read_data_bus();
            jes_bus_write(&g_sys, addr, val);
        }
        if (g_pending_launch) break;
    }
    gpio_put(JES_PIN_CPU_PHI2, 0);
    set_data_bus_in();
    jes_audio_tick_cpu_cycles(&g_sys, cycles, turbo);
}

/* Execute `tstates` clocked cycles on physical U1B (Z84C00 CMOS Z80) */
static uint8_t g_z80_prev_mreq_val = 0u;
static uint8_t g_z80_last_mreq_val = 0u;

static void run_physical_z80_tstates(uint32_t tstates) {
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_Z80);
    bool prev_mreq = true, prev_iorq = true;
    for (uint32_t t = 0; t < tstates; t++) {
        gpio_put(JES_PIN_CPU_NMIB, g_sys.z80_nmi_pending ? 0 : 1);
        gpio_put(JES_PIN_CPU_IRQB, g_sys.z80_int_pending ? 0 : 1);

        gpio_put(JES_PIN_Z80_CLK, 1);
        busy_wait_at_least_cycles(14);

        bool mreq_n = gpio_get(JES_PIN_Z80_MREQ_QUAL_N);
        bool iorq_n = gpio_get(JES_PIN_Z80_IORQ_N);
        bool wr_n   = gpio_get(JES_PIN_BUS_RW_N);

        if (!mreq_n && prev_mreq) {
            uint16_t addr = read_addr_bus();
            if (wr_n) {
                uint8_t val = jes_z80_mem_read(&g_sys, addr);
                g_z80_prev_mreq_val = g_z80_last_mreq_val;
                g_z80_last_mreq_val = val;
                set_data_bus_out(val);
            } else {
                set_data_bus_in();
                jes_z80_mem_write(&g_sys, addr, read_data_bus());
            }
        } else if (!iorq_n && prev_iorq) {
            /* Distinguish Z84C00 IM 1 INTACK (/M1+/IORQ low, /WR high without preceding IN/OUT fetch)
             * from real IN/OUT instructions (whose 2-byte fetch always leaves DB/D3/ED in prev_mreq_val). */
            bool is_io_op = (g_z80_prev_mreq_val == 0xDBu ||
                             g_z80_prev_mreq_val == 0xD3u ||
                             g_z80_prev_mreq_val == 0xEDu);
            if (wr_n && g_sys.z80_int_pending && !is_io_op) {
                set_data_bus_out(0xFFu); /* RST 38H vector for IM 0 / ignored in IM 1 */
                g_sys.z80_int_pending = false;
            } else {
                uint16_t port = read_addr_bus();
                g_z80_prev_mreq_val = 0u;
                if (wr_n) {
                    set_data_bus_out(jes_z80_io_read(&g_sys, port));
                } else {
                    set_data_bus_in();
                    jes_z80_io_write(&g_sys, port, read_data_bus());
                }
            }
        } else if (mreq_n && iorq_n) {
            set_data_bus_in();
        }
        prev_mreq = mreq_n;
        prev_iorq = iorq_n;

        gpio_put(JES_PIN_Z80_CLK, 0);
        busy_wait_at_least_cycles(14);
    }
    set_data_bus_in();
}

/* ============================================================================
 * Hardware Bring-Up IC Self-Test (MCP23S17 + AP2171 + PSRAM + 65C02 + 3.3V Z80)
 * ============================================================================ */
static void selftest_hw_65c02_step(uint8_t (*mem_read)(uint16_t, void *),
                                   void (*mem_write)(uint16_t, uint8_t, void *),
                                   void *mctx, void *ctx) {
    (void)ctx;
    gpio_put(JES_PIN_CPU_NMIB, 1);
    gpio_put(JES_PIN_CPU_IRQB, 1);
    gpio_put(JES_PIN_CPU_PHI2, 0);
    set_data_bus_in();
    busy_wait_at_least_cycles(18);

    uint16_t addr = read_addr_bus();
    bool is_read  = gpio_get(JES_PIN_BUS_RW_N);
    if (is_read) {
        set_data_bus_out(mem_read(addr, mctx));
        gpio_put(JES_PIN_CPU_PHI2, 1);
        busy_wait_at_least_cycles(24);
    } else {
        gpio_put(JES_PIN_CPU_PHI2, 1);
        busy_wait_at_least_cycles(20);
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
    busy_wait_at_least_cycles(16);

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
    busy_wait_at_least_cycles(16);
}

static bool run_hw_bringup_selftest(const jes_psram_info_t *psram) {
    jes_selftest_hal_t hal = {
        .ctx = NULL,
        .step_65c02_cycle = selftest_hw_65c02_step,
        .step_z80_cycle   = selftest_hw_z80_step,
        .on_cpu_reset     = NULL,
    };
    jes_selftest_report_t rep;
    bool ok = jes_selftest_run(&g_mcp, &hal, &rep);
    printf("[JES SELFTEST] %s | U5_PSRAM=%d(ID=%02X/%02X) U10_MCP=%d U11_AP2171=%d "
           "U1A_65C02=%d(0x%02X) U1B_Z80_3V3=%d(0x%02X) Z80_IO=%d(0x%02X)\n",
           (ok && psram->memtest_ok) ? "PASS" : "CHECK",
           psram->memtest_ok ? 1 : 0, psram->mfid, psram->kgd,
           rep.mcp_spi_ok, rep.ap2171_vbus_ok,
           rep.cpu_65c02_ok, rep.w65c02_observed_val,
           rep.cpu_z80_3v3_ok, rep.z80_observed_mem_val,
           rep.z80_io_ok, rep.z80_observed_io_val);
    return rep.ap2171_vbus_ok;
}

/* ============================================================================
 * ROM Boot, Save Persistence, BIOS Launcher & J_ACC Cartridge Actions
 * ============================================================================ */
static void on_bios_launch_cb(jes_system_t *sys, uint8_t rom_index, void *user_data) {
    (void)sys;
    (void)user_data;
    if (rom_index < g_sys.bios_rom_count) {
        g_pending_launch = true;
        g_pending_rom_idx = rom_index;
    }
}

static void save_active_wram_hw(void) {
    if (g_sys.cpu_mode == JES_CPU_MODE_Z80_SBC ||
        g_sys.cpu_mode == JES_CPU_MODE_TI85) return;
    if (g_active_rom_idx >= 0) {
        pause_core1_ipc(true);
        (void)esp_ipc_write_sav(&g_esp, (uint8_t)g_active_rom_idx, g_sys.wram);
        pause_core1_ipc(false);
    } else if (g_active_rom_idx == -2 && jacc_pio_usb_dock_connected()) {
        (void)jacc_sync_sram_to_cartridge(&g_jacc, &g_sys);
    }
}

static void boot_to_bios_menu_hw(void) {
    save_active_wram_hw();
    g_active_rom_idx = -1;
    g_osd.active_rom_idx = -1;

    pause_core1_ipc(true);
    (void)esp_ipc_scan_and_load_dir(&g_esp, &g_sys);
    pause_core1_ipc(false);

    jes_load_bios(&g_sys, k_jes_bios_rom, sizeof(k_jes_bios_rom));
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_65C02);
    jes_mcp_pulse_reset(&g_mcp, 5000u);
}

static void launch_sdcard_rom_hw(uint8_t rom_idx) {
    pause_core1_ipc(true);
    bool ok = esp_ipc_load_rom(&g_esp, &g_sys, rom_idx, g_rom_stage_buf, JES_PSRAM_STAGE_SIZE);
    if (ok && g_sys.cpu_mode != JES_CPU_MODE_Z80_SBC && g_sys.cpu_mode != JES_CPU_MODE_TI85) {
        memset(g_sys.wram, 0, sizeof(g_sys.wram));
        (void)esp_ipc_load_sav(&g_esp, rom_idx, g_sys.wram);
    }
    pause_core1_ipc(false);

    if (!ok) {
        printf("[JES] Failed to load microSD ROM index %u\n", rom_idx);
        return;
    }

    g_active_rom_idx = (int)rom_idx;
    g_osd.active_rom_idx = (int)rom_idx;
    g_z80_prev_mreq_val = 0u;
    g_z80_last_mreq_val = 0u;
    jes_bus_owner_t owner = (g_sys.cpu_mode == JES_CPU_MODE_Z80_SOLO ||
                             g_sys.cpu_mode == JES_CPU_MODE_SMS ||
                             g_sys.cpu_mode == JES_CPU_MODE_Z80_SBC ||
                             g_sys.cpu_mode == JES_CPU_MODE_TI85)
                          ? JES_BUS_OWNER_Z80
                          : JES_BUS_OWNER_65C02;
    jes_mcp_set_bus_owner(&g_mcp, owner);
    jes_mcp_pulse_reset(&g_mcp, 5000u);
}

static void launch_jacc_cartridge_hw(void) {
    if (!jacc_pio_usb_dock_connected()) return;
    save_active_wram_hw();

    jacc_client_init(&g_jacc, jacc_pio_usb_cdc_transport());
    if (jacc_load_inserted_cartridge(&g_jacc, &g_sys, g_rom_stage_buf, JES_PSRAM_STAGE_SIZE)) {
        g_active_rom_idx = -2;
        g_osd.active_rom_idx = -2;
        jes_bus_owner_t owner = (g_sys.cpu_mode == JES_CPU_MODE_SMS)
                              ? JES_BUS_OWNER_Z80
                              : JES_BUS_OWNER_65C02;
        jes_mcp_set_bus_owner(&g_mcp, owner);
        jes_mcp_pulse_reset(&g_mcp, 5000u);
        printf("[J_ACC] Launched physical cartridge directly onto silicon!\n");
    } else {
        printf("[J_ACC] Cartridge probe/dump failed.\n");
    }
}

/* ============================================================================
 * Core 1: HSTX HDMI+Audio, ESP32 Bluepad32 Polling, AP2171 Fault & PIO-USB Host
 * ============================================================================ */
static void core1_media_and_ipc_entry(void) {
    jes_hstx_hdmi_init();
    jacc_pio_usb_init();

    uint32_t last_poll_ms = 0u;
    uint8_t  last_kbd_seq = 0u;
    while (true) {
        jacc_pio_usb_task();

        if (g_core1_pause_ipc) {
            g_core1_ipc_paused = true;
            sleep_us(200);
            continue;
        }
        g_core1_ipc_paused = false;

        uint32_t now_ms = to_ms_since_boot(get_absolute_time());
        if ((now_ms - last_poll_ms) >= 4u) {
            last_poll_ms = now_ms;
            /* Check AP2171WG-7 J_ACC overcurrent fault */
            (void)jes_mcp_poll_acc_fault(&g_mcp);

            /* 1-transaction CRC-16 poll of ESP32 Bluepad32 gamepads + BT HID keyboard */
            jes_ipc_pad_state_t pads;
            if (esp_ipc_poll_pads(&g_esp, &pads)) {
                g_live_pads = pads;
                if (pads.kbd_count > 0u && pads.kbd_seq != last_kbd_seq) {
                    last_kbd_seq = pads.kbd_seq;
                    uint8_t cnt = (pads.kbd_count > JES_IPC_KBD_MAX_BYTES)
                                ? JES_IPC_KBD_MAX_BYTES : pads.kbd_count;
                    for (uint8_t i = 0; i < cnt; i++) {
                        uint8_t next = (uint8_t)((g_bt_kbd_head + 1u) & (HW_KBD_RING_SZ - 1u));
                        if (next != g_bt_kbd_tail) {
                            g_bt_kbd_ring[g_bt_kbd_head] = pads.kbd_bytes[i];
                            g_bt_kbd_head = next;
                        }
                    }
                }
            }
        }
    }
}

/* ============================================================================
 * Core 0 Entrypoint
 * ============================================================================ */
int main(void) {
    /* 1. Exact integer dual-PLL clocks: clk_sys=120MHz, clk_usb=48MHz, clk_hstx=126MHz */
    configure_jes_clocks();

    /* Initialize native USB-C Device CDC stdio driver (RHPort 0 / J_USB) */
    jes_usb_cdc_stdio_init();

    /* 2. Initialize U5 8 MB QSPI PSRAM (APS6404L-3SQR-SN on GPIO8 = QMI CS1n) */
    jes_psram_info_t psram_info;
    (void)jes_psram_init(120 * MHZ, &psram_info);

    /* 3. Configure shared SPI1 for U10 MCP23S17 (10 MHz) and U3 ESP32 IPC */
    critical_section_init(&g_spi1_lock);
    spi_init(spi1, 10000000);
    gpio_set_function(JES_PIN_SPI1_SCK,  GPIO_FUNC_SPI);
    gpio_set_function(JES_PIN_SPI1_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(JES_PIN_SPI1_MISO, GPIO_FUNC_SPI);
    gpio_init(JES_PIN_EXP_CS_N); gpio_set_dir(JES_PIN_EXP_CS_N, GPIO_OUT); gpio_put(JES_PIN_EXP_CS_N, 1);
    gpio_init(JES_PIN_ESP_CS_N); gpio_set_dir(JES_PIN_ESP_CS_N, GPIO_OUT); gpio_put(JES_PIN_ESP_CS_N, 1);

    /* Initialize POR-safe MCP23S17 bus arbiter & ESP32 IPC client */
    jes_mcp_init(&g_mcp, spi1_mcp_xfer, mcp_delay_us, NULL);
    esp_ipc_transport_t esp_io = { .spi_xfer = spi1_esp_xfer, .delay_us = bus_delay_us, .ctx = NULL };
    esp_ipc_init(&g_esp, esp_io);

    /* 4. Configure shared dual-CPU bus GPIOs (GPIO0..7 D, GPIO32..47 A) */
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

    /* 5. Run non-destructive bring-up self-test (logs over USB-CDC) */
    if (run_hw_bringup_selftest(&psram_info)) {
        jes_mcp_set_acc_vbus(&g_mcp, true); /* Power J_ACC 5V 1A host rail safely */
    }

    /* 6. Initialize portable JES chipset, shared OSD & Boot Menu BIOS */
    jes_init(&g_sys, g_prg_arena, g_chr_arena);
    jes_osd_init(&g_osd, true);
    g_sys.launch_cb = on_bios_launch_cb;
    g_sys.launch_user_data = NULL;
    g_sys.uart_tx_cb = hw_sbc_uart_tx_cb;
    g_sys.uart_tx_user_data = NULL;

    /* Initial microSD ROM directory fetch from ESP32 before launching Core 1 */
    (void)esp_ipc_scan_and_load_dir(&g_esp, &g_sys);
    jes_load_bios(&g_sys, k_jes_bios_rom, sizeof(k_jes_bios_rom));

    /* 7. Launch Core 1 HSTX HDMI+Audio, ESP32 Bluepad32 IPC & J_ACC PIO-USB Host */
    multicore_launch_core1(core1_media_and_ipc_entry);

    /* 8. Grant bus to W65C02S and release CPU_RESB to boot the BIOS Menu! */
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_65C02);
    jes_mcp_pulse_reset(&g_mcp, 5000u);

    uint32_t last_hdmi_frame = jes_hstx_frame_count();

    /* 9. Main 60 Hz frame-locked dual-CPU execution loop */
    while (true) {
        /* Sync game frame pacing cleanly to the 60 Hz HSTX HDMI vertical refresh */
        while (jes_hstx_frame_count() == last_hdmi_frame) {
            tud_task();
            tight_loop_contents();
        }
        last_hdmi_frame = jes_hstx_frame_count();

        /* Pull latest Bluetooth (ESP32) + Wired HID (J_ACC) controller & keyboard states */
        jes_ipc_pad_state_t pads = g_live_pads;
        uint16_t hid_p0 = jacc_pio_usb_hid_buttons();
        for (int p = 0; p < 4; p++) {
            g_sys.pad_buttons[p] = pads.pad_buttons[p];
        }
        g_sys.pad_buttons[0] |= hid_p0;

        bool bt_kbd  = (pads.sys_flags & JES_IPC_SYS_KBD_PRESENT) != 0u;
        bool usb_kbd = jacc_pio_usb_kbd_connected();
        g_sys.kbd_connected = bt_kbd || usb_kbd;
        g_sys.kbd_mods      = (uint8_t)(pads.kbd_mods | jacc_pio_usb_kbd_mods());

        /* Drain Bluetooth HID, Wired J_ACC USB HID, and J_USB CDC serial keys into chipset FIFO */
        while (g_bt_kbd_head != g_bt_kbd_tail) {
            uint8_t ch = g_bt_kbd_ring[g_bt_kbd_tail];
            g_bt_kbd_tail = (uint8_t)((g_bt_kbd_tail + 1u) & (HW_KBD_RING_SZ - 1u));
            (void)jes_keyboard_push_ascii(&g_sys, ch);
        }
        uint8_t usb_ch = 0u;
        while (jacc_pio_usb_pop_key(&usb_ch)) {
            (void)jes_keyboard_push_ascii(&g_sys, usb_ch);
        }
        if (g_sys.cpu_mode == JES_CPU_MODE_Z80_SBC && tud_cdc_connected()) {
            while (tud_cdc_available() > 0u) {
                char c = (char)tud_cdc_read_char();
                if (c == '\n') c = '\r'; /* Normalize LF -> CR for RetroShield BASIC/Monitor */
                (void)jes_keyboard_push_ascii(&g_sys, (uint8_t)c);
            }
        }

        bool usb_home = false, usb_rst = false, usb_theme = false;
        jacc_pio_usb_take_hotkeys(&usb_home, &usb_rst, &usb_theme);

        bool theme_now = (pads.sys_flags & JES_IPC_SYS_THEME_COMBO) != 0u;
        if ((theme_now && !g_prev_theme_combo) || usb_theme) {
            jes_sbc_term_cycle_theme(&g_sys);
        }
        g_prev_theme_combo = theme_now;

        g_osd.dock_present = jacc_pio_usb_dock_connected();
        g_osd.bt_connected = pads.bt_connected;
        g_osd.bt_pairing   = (pads.sys_flags & JES_IPC_SYS_BT_PAIRING) != 0u;

        /* Edge-detect Home button (or F11 on BT/USB keyboard) -> toggle Hardware System Menu */
        bool home_now = (pads.sys_flags & JES_IPC_SYS_HOME_COMBO) != 0u;
        if ((home_now && !g_prev_home_combo) || usb_home) {
            g_osd.open = !g_osd.open;
            g_osd.cursor = 0;
            g_osd.prev_buttons = g_sys.pad_buttons[0];
        }
        g_prev_home_combo = home_now;

        /* Hardware Reset Trap: ESP32 RESET_COMBO, F12/Ctrl+Alt+Del, or Select+Start held 0.75s */
        const uint16_t sel_start = JES_BTN_SELECT | JES_BTN_START;
        bool hard_reset = ((pads.sys_flags & JES_IPC_SYS_RESET_COMBO) != 0u) || usb_rst;
        if (g_active_rom_idx != -1 && ((g_sys.pad_buttons[0] & sel_start) == sel_start)) {
            if (++g_reset_hold_frames >= 45u) hard_reset = true;
        } else {
            g_reset_hold_frames = 0u;
        }
        if (hard_reset && g_active_rom_idx != -1) {
            g_reset_hold_frames = 0u;
            g_osd.open = false;
            boot_to_bios_menu_hw();
            continue;
        }

        if (g_osd.open) {
            /* Both static-CMOS CPUs remain frozen with zero state loss while OSD is displayed */
            jes_osd_action_t act = jes_osd_handle_buttons(&g_osd, g_sys.pad_buttons[0]);
            if (act == JES_OSD_ACT_RESUME) {
                g_osd.open = false;
            } else if (act == JES_OSD_ACT_RETURN_OR_RESCAN) {
                boot_to_bios_menu_hw();
                g_osd.open = false;
            } else if (act == JES_OSD_ACT_LOAD_CART) {
                launch_jacc_cartridge_hw();
                g_osd.open = false;
            } else if (act == JES_OSD_ACT_SOFT_RESET) {
                jes_reset(&g_sys, false);
                jes_mcp_pulse_reset(&g_mcp, 5000u);
                g_osd.open = false;
            } else if (act == JES_OSD_ACT_SAVE_WRAM) {
                save_active_wram_hw();
                g_osd.open = false;
            } else if (act == JES_OSD_ACT_TOGGLE_ASPECT) {
                g_osd.wide_4_3 = !g_osd.wide_4_3;
                jes_hstx_set_aspect_4_3(g_osd.wide_4_3);
            } else if (act == JES_OSD_ACT_BT_PAIR_OR_QUIT) {
                bool pairing_now = false;
                pause_core1_ipc(true);
                (void)esp_ipc_set_bt_pair(&g_esp, g_osd.bt_pairing ? 0u : 1u, &pairing_now);
                pause_core1_ipc(false);
                g_osd.bt_pairing = pairing_now;
            }

            jes_osd_render_rgb565(&g_osd, &g_sys, jes_hstx_framebuffer_rgb565());
            memset(g_audio_frame, 0, sizeof(g_audio_frame));
            (void)jes_hstx_push_audio(g_audio_frame, JES_AUDIO_RATE / 60u);
            continue;
        }

        /* Execute one full 262-scanline NTSC frame on physical silicon */
        jes_begin_frame(&g_sys);
        bool turbo = g_sys.native_unlocked && ((g_sys.sys_ctrl & JES_SYS_TURBO_3M58) != 0);

        for (uint16_t y = 0; y < 262u; y++) {
            if (g_sys.cpu_mode == JES_CPU_MODE_6502_SOLO) {
                run_physical_65c02_cycles(turbo ? 227u : 114u, turbo);
            } else if (g_sys.cpu_mode == JES_CPU_MODE_Z80_SOLO ||
                       g_sys.cpu_mode == JES_CPU_MODE_SMS ||
                       g_sys.cpu_mode == JES_CPU_MODE_Z80_SBC ||
                       g_sys.cpu_mode == JES_CPU_MODE_TI85) {
                uint32_t ts = (g_sys.cpu_mode == JES_CPU_MODE_TI85) ? 382u
                            : (g_sys.cpu_mode == JES_CPU_MODE_SMS)  ? 228u : 254u;
                run_physical_z80_tstates(ts);
                if (g_sys.cpu_mode == JES_CPU_MODE_Z80_SOLO) {
                    jes_audio_tick_cpu_cycles(&g_sys, 114u, false);
                }
            } else {
                /* Asymmetric Dual-CPU Co-Op: time-slice W65C02S + Z84C00 every scanline */
                run_physical_65c02_cycles(227u, true);
                if (g_sys.z80_ctrl & JES_Z80_RUN) {
                    run_physical_z80_tstates(254u);
                }
            }

            if (g_pending_launch) break;

            if (y < JES_SCREEN_H) {
                jes_render_scanline(&g_sys, y, g_scanline_argb);
                jes_hstx_submit_scanline(y, g_scanline_argb);
            }
            jes_end_scanline(&g_sys, y);
        }

        if (g_pending_launch) {
            g_pending_launch = false;
            launch_sdcard_rom_hw(g_pending_rom_idx);
        }

        /* Render 800 frames (16.67 ms @ 48 kHz) of 11-channel / PSG stereo audio into HDMI */
        jes_audio_render_samples(&g_sys, g_audio_frame, JES_AUDIO_RATE / 60u, turbo);
        (void)jes_hstx_push_audio(g_audio_frame, JES_AUDIO_RATE / 60u);
    }

    return 0;
}
