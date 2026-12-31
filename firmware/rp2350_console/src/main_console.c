/*
 * JES-01 Rev 0.7 — RP2350B Dual-Core Console Main Firmware
 *
 * Dual-PLL Integer-Exact Clock Tree (from 12.000 MHz ABM8-272-T3 Y1):
 *   pll_sys = 288.000 MHz -> clk_sys = 144.000 MHz (PIO-USB exact 12x 12 Mbps, QMI PSRAM 72 MHz)
 *                         -> clk_usb =  48.000 MHz (J_USB native Device CDC debug console)
 *   pll_usb = 126.000 MHz -> clk_hstx = 126.000 MHz (252 Mbps/lane DDR = exact 25.200 MHz CEA-861)
 *
 * Core 0 (Real-Time Physical Dual-CPU Bus Engine & Chipset):
 *   - Arbitrates physical U1A (W65C02S) and U1B (Z84C00 CMOS Z80) via U10 (MCP23S17-E/SS)
 *     with verified Z84C00 ~BUSACK=0 High-Z clocking, independent resets, and hardware ~M1 INTACK
 *   - Services every memory & I/O bus transaction directly through firmware/chipset/jes_chipset.c
 *   - Renders 256x240 video into SRAM RGB565 framebuffer & 48 kHz stereo audio into HDMI ringbuffer
 *   - Handles BIOS ROM launch, 8/16/32 KB .sav persistence, Home-button Hardware OSD,
 *     Select+Start reset, and J_ACC NES/SMS Cartridge Reader Dock hot-loading
 *
 * Core 1 (HDMI Video+Audio / ESP32 Bluepad32 IPC / J_ACC PIO-USB Host):
 *   - Runs 640x480p60 HDMI + 48 kHz L-PCM Audio Data Islands. The DMA plays a ring of 32 prepared lines by itself
 *   - Polls U3 (ESP32-WROOM-32E) over mutex-guarded SPI1 (Mode 3) for 4x BT gamepads + keyboard
 *   - Runs serialized TinyUSB Host (PIO-USB GPIO20/21); Core 0 exclusively owns U10 MCP23S17!
 */

#include "jes_board_rev04.h"
#include "jes_psram.h"
#include "jes_selftest.h"
#include "jes_chipset.h"
#include "jes_bios_rom.h"
#include "jes_osd.h"
#include "jes_pace.h"
#include "jes_painter.h"
#include "jes_ipc_proto.h"
#include "esp32_ipc_client.h"
#include "jes_micronix.h"
#include "jes_mnx_disk.h"
#include "jes_term80.h"
#include "jacc_cart_bridge.h"
#include "jacc_pio_usb.h"

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/mutex.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "hardware/pio.h"
#include "hardware/pll.h"
#include "hardware/clocks.h"
#include "hardware/structs/sio.h"
#include "tusb.h"

/* HSTX HDMI Video + 48 kHz Audio interface (src/hstx_hdmi.c) */
extern void      jes_hstx_hdmi_init(void);
extern uint32_t  jes_hstx_push_audio(const int16_t *stereo_lr, uint32_t frames);
extern uint32_t  jes_hstx_audio_level(void);
extern uint16_t *jes_hstx_framebuffer_rgb565(void);
extern void      jes_hstx_set_aspect_4_3(bool wide_4_3);
extern uint32_t  jes_hstx_frame_count(void);
extern void      jes_hstx_show_terminal(const jes_term80_t *terminal);
extern void      jes_usb_cdc_stdio_init(void);
extern void      jes_usb_cdc_set_greeting(const char *text);
extern void      jes_usb_cdc_task(void);

static jes_system_t       g_sys;
static jes_mcp23s17_t     g_mcp;
static esp_ipc_client_t   g_esp;
static jacc_cart_client_t g_jacc;
static jes_osd_state_t    g_osd;
static mutex_t            g_spi1_lock;
static bool               g_psram_ok = false;
static jes_micronix_t     g_mnx;      /* The computer for Micronix, its terminal and its disk */
static jes_term80_t       g_term80;
static jes_mnx_disk_t     g_mnx_disk;
static char               g_selftest_text[JES_SELFTEST_TEXT_SIZE]; /* For the USB serial port */
static char               g_selftest_line[JES_SELFTEST_LINE_SIZE]; /* For the on-screen menu */

/* Diagnostic SRAM fallback arenas if U5 QSPI PSRAM fails bring-up self-test (prevents BusFault) */
static uint8_t s_fallback_prg[32768];
static uint8_t s_fallback_chr[8192];

static jes_pace_t    g_pace;    /* Fewer processor cycles when a frame gets too long */
static jes_painter_t g_painter; /* Hands the picture lines to core 1 */
static int16_t  g_audio_frame[(JES_AUDIO_RATE / 60u) * 2u];
static int16_t  g_audio_slice[50u * 2u]; /* 16 slices * 50 frames = exact 800 frames/60Hz */

/* Cross-core shared controller, BT keyboard SPSC queue & Core 1 pause serialization */
#define HW_KBD_RING_SZ 128u
static volatile jes_ipc_pad_state_t g_live_pads;
static volatile uint8_t  g_bt_kbd_ring[HW_KBD_RING_SZ];
static volatile uint8_t  g_bt_kbd_head       = 0u;
static volatile uint8_t  g_bt_kbd_tail       = 0u;
static volatile bool     g_core1_started     = false;
static volatile bool     g_core1_pause_ipc   = false; /* Serializes SPI1 bulk IO & TinyUSB tuh_task() */
static volatile bool     g_core1_ipc_paused  = false;
static uint32_t          g_core1_pause_depth = 0u;

static int      g_active_rom_idx    = -1; /* -1 = BIOS menu, >=0 = microSD ROM, -2 = J_ACC physical cart */
static jes_dir_entry_t g_active_game;      /* What the microSD game was in the list: the number alone could mean another one later */
static uint32_t g_saved_crc         = 0u; /* Checksum of the WRAM as it was loaded or last saved */
static bool     g_pending_launch    = false;
static uint8_t  g_pending_rom_idx   = 0u;
static bool     g_prev_home_combo   = false;
static bool     g_prev_theme_combo  = false;
static bool     g_esp_was_online    = false;
static bool     g_sd_was_present    = false;
static uint32_t g_next_sd_retry_ms  = 0u;
static uint8_t  g_reset_hold_frames = 0u;
static uint8_t  g_65c02_nmi_hold    = 0u;
static jes_z80_bus_state_t g_z80_bus = {
    .prev_mreq_n    = true,
    .prev_iorq_n    = true,
    .driving_data   = false,
    .latched_read   = 0xFFu,
    .tstate_overrun = 0u,
};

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
 *   pll_sys = 288 MHz -> clk_sys = 144 MHz (the chip is rated for 150), clk_usb = 48 MHz
 *   pll_usb = 126 MHz -> clk_hstx = 126 MHz (25.2 MHz CEA-861 HDMI pixel clock)
 * ============================================================================ */
static void configure_jes_clocks(void) {
    /* 1. Move clk_sys & clk_peri temporarily to XOSC (12 MHz) while re-locking pll_sys */
    clock_configure(clk_sys,
                    CLOCKS_CLK_SYS_CTRL_SRC_VALUE_CLK_REF,
                    0,
                    12 * MHZ,
                    12 * MHZ);

    /* 2. Lock pll_sys = 288.000 MHz (12 MHz * 120 = 1440 MHz VCO, postdiv1=5, postdiv2=1) */
    pll_init(pll_sys, 1, 1440 * MHZ, 5, 1);

    /* 3. clk_sys = 144.000 MHz (288 / 2), clk_peri = 144.000 MHz */
    clock_configure(clk_sys,
                    CLOCKS_CLK_SYS_CTRL_SRC_VALUE_CLKSRC_CLK_SYS_AUX,
                    CLOCKS_CLK_SYS_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS,
                    288 * MHZ,
                    JES_SYS_MHZ * MHZ);
    clock_configure(clk_peri,
                    0,
                    CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS,
                    JES_SYS_MHZ * MHZ,
                    JES_SYS_MHZ * MHZ);

    /* 4. Re-route clk_usb = 48.000 MHz from pll_sys (288 MHz / 6 = exact 48.000 MHz!) */
    clock_configure(clk_usb,
                    0,
                    CLOCKS_CLK_USB_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS,
                    288 * MHZ,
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
 * Fast Masked SIO Physical Bus Helpers (GPIO0..7 = D0..D7, GPIO32..47 = A0..A15)
 * ============================================================================ */
#define BUS_KEEP(x)       __extension__ ({ uint32_t k_ = (x); __asm ("" : "+r" (k_)); k_; })
#define BUS_KEEP_PTR(x)   __extension__ ({ const uintptr_t *k_ = (x); __asm ("" : "+r" (k_)); k_; })
#define BUS_IN()          (g_sio->gpio_in)
/* GPIO32..47 are bits 0..15. Only narrow writes are special on this chip, a read of 16 bits is fine. In C the compiler
 * would clear the upper half once more. */
#define BUS_ADDR()        __extension__ ({ uint32_t a_; __asm volatile ("ldrh %0, [%1, %2]" : "=l" (a_) \
                              : "l" (g_sio), "i" (SIO_GPIO_HI_IN_OFFSET)); a_; })
#define BUS_SET(m)        (g_sio->gpio_set = (m))
#define BUS_CLR(m)        (g_sio->gpio_clr = (m))
#define BUS_DATA_OUT(x, all8) do { g_sio->gpio_togl = (x); g_sio->gpio_oe_set = (all8); } while (0)
#define BUS_DATA_IN(all8) (g_sio->gpio_oe_clr = (all8))
#define BUS_DATA_LEVEL(v) (g_sio->gpio_togl = (g_sio->gpio_out ^ (uint32_t)(v)) & 0xFFu)
#define BUS_READY(x, n)   __asm volatile ("" : "+r" (x))
#define BUS_LATER(x, n)   __asm volatile ("" : "+r" (x))
#define BUS_HERE(x)       __asm volatile ("" : "+r" (x))
/* Reads of a register that does nothing. Each takes a clock. A NOP may take none: the processor can drop it. */
#define BUS_WAIT(n)       do { uint32_t t_; __asm volatile (".rept %c1\n ldr %0, [%2]\n .endr" \
                               : "=&l" (t_) : "i" (n), "l" (&g_sio->cpuid)); } while (0)
#define BUS_BEGIN         sio_hw_t *const g_sio = __extension__ ({ sio_hw_t *s_ = sio_hw; __asm ("" : "+r" (s_)); s_; })
#include "jes_bus_loops.h"

static inline void set_data_bus_out(uint8_t val) {
    sio_hw->gpio_togl = (sio_hw->gpio_out ^ (uint32_t)val) & 0xFFu;
    sio_hw->gpio_oe_set = 0xFFu;
}

static inline void set_data_bus_in(void) {
    sio_hw->gpio_oe_clr = 0xFFu;
}

static inline uint16_t read_addr_bus(void) {
    /* GPIO32..47 map directly to bits 0..15 of sio_hw->gpio_hi_in (1-cycle load!) */
    return (uint16_t)(sio_hw->gpio_hi_in & 0xFFFFu);
}

static inline uint8_t read_data_bus(void) {
    return (uint8_t)(sio_hw->gpio_in & 0xFFu);
}

/* ============================================================================
 * Mutex-Guarded Shared SPI1 Transport (Mode 3: U10 MCP23S17 + U3 ESP32 IPC)
 *
 * A mutex and not a critical_section, because interrupts must stay on during a transfer: one 32-byte ESP32
 * packet takes 36 us at 7.2 MHz, and the USB host on Core 1 cannot wait that long.
 * No interrupt handler may use SPI1.
 * ============================================================================ */
static void spi1_mcp_xfer(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx) {
    (void)ctx;
    mutex_enter_blocking(&g_spi1_lock);
    gpio_put(JES_PIN_EXP_CS_N, 0);
    spi_write_read_blocking(spi1, tx, rx, len);
    gpio_put(JES_PIN_EXP_CS_N, 1);
    mutex_exit(&g_spi1_lock);
}

static void spi1_esp_xfer(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx) {
    (void)ctx;
    mutex_enter_blocking(&g_spi1_lock);
    gpio_put(JES_PIN_ESP_CS_N, 0);
    spi_write_read_blocking(spi1, tx, rx, len);
    gpio_put(JES_PIN_ESP_CS_N, 1);
    mutex_exit(&g_spi1_lock);
}

static void bus_delay_us(uint32_t us, void *ctx) {
    (void)ctx;
    if (us > 0u) busy_wait_us_32(us);
}

/* Clock Z84C00 with RP2350B D0..7 guaranteed Hi-Z (used for ~RESET=0 & ~BUSACK=0 parking) */
static void hw_pulse_z80_clk(uint32_t cycles, void *ctx) {
    (void)ctx;
    set_data_bus_in();
    for (uint32_t i = 0; i < cycles; i++) {
        sio_hw->gpio_set = 1u << JES_PIN_Z80_CLK;
        busy_wait_at_least_cycles(JES_CLOCKS(200u));
        sio_hw->gpio_clr = 1u << JES_PIN_Z80_CLK;
        busy_wait_at_least_cycles(JES_CLOCKS(200u));
    }
}

static void mcp_delay_us(uint32_t us, void *ctx) {
    (void)ctx;
    /* W65C02S needs >= 2 PHI2 edges while CPU_RESB=0. */
    if (!g_mcp.reset_released && us >= 100u) {
        set_data_bus_in();
        for (int i = 0; i < 8; i++) {
            gpio_put(JES_PIN_CPU_PHI2, 1);
            busy_wait_us_32(1);
            gpio_put(JES_PIN_CPU_PHI2, 0);
            busy_wait_us_32(1);
        }
        us = (us > 16u) ? (us - 16u) : 0u;
    }
    if (us > 0u) busy_wait_us_32(us);
}

/* Re-entrant Core 1 pause: serializes BOTH SPI1 bulk transfers AND TinyUSB Host tuh_task() */
static void pause_core1_ipc(bool pause) {
    if (!g_core1_started) return;
    if (pause) {
        if (g_core1_pause_depth++ == 0u) {
            /* Right after another pause, core 1 may not have gone on yet. Its old answer does not count for this one. */
            while (g_core1_ipc_paused) {
                tight_loop_contents();
            }
            g_core1_pause_ipc = true;
            __dmb();
            while (!g_core1_ipc_paused) {
                tight_loop_contents();
            }
        }
    } else {
        if (g_core1_pause_depth > 0u && --g_core1_pause_depth == 0u) {
            __dmb();
            g_core1_pause_ipc = false;
        }
    }
}

/* Run `cycles` cycles on physical U1A (W65C02S6TPG-14) from SRAM, or fewer when there is no time for all. The sound chip
 * counts all of them. */
static void __no_inline_not_in_flash_func(run_physical_65c02_cycles)(uint32_t cycles, bool turbo) {
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_65C02);
    jes_bus_run_65c02(&g_sys, &g_65c02_nmi_hold, &g_pending_launch, jes_pace_cycles(&g_pace, 0u, cycles));
    jes_audio_tick_cpu_cycles(&g_sys, cycles, turbo);
}

/* Drop a 65C02 NMI that is still going out and let CPU_NMIB go high again. Once the count is 0 the bus loop leaves the
 * line alone. If it stayed low, the next program's first NMI could have no falling edge. */
static void clear_65c02_nmi(void) {
    g_65c02_nmi_hold = 0u;
    sio_hw->gpio_set = 1u << JES_PIN_CPU_NMIB;
}

/* One T-state of physical U1B from SRAM, with all bus accesses (normal execution and ~BUSREQ drain) */
static bool __no_inline_not_in_flash_func(hw_step_z80_bus_tstate)(void) {
    return jes_bus_step_z80(&g_mcp, &g_sys, &g_z80_bus);
}

/* Callback invoked by jes_mcp_set_bus_owner() while Z80_BUSRQ_N == 0 to finish any in-flight
 * Z84C00 M-cycle with legitimate D0..7 reads/writes until Z80_BUSAK_N == 0 (FW-NEW-1)! */
static void __not_in_flash_func(hw_z80_drain_service_cb)(void *ctx) {
    (void)ctx;
    bool prev_active = g_sys.z80_bus_active;
    g_sys.z80_bus_active = true;
    (void)hw_step_z80_bus_tstate();
    g_sys.z80_bus_active = prev_active;
}

/* Execute `tstates` clocked cycles on physical U1B (Z84C0010PEG, 5 V) from SRAM */
static void __no_inline_not_in_flash_func(run_physical_z80_tstates)(uint32_t tstates) {
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_Z80);
    if (g_sys.z80_reset_req) {
        g_sys.z80_reset_req = false;
        jes_z80_bus_state_reset(&g_z80_bus);
        set_data_bus_in();
        /* Independent Z84C00 reset on U10 GPB0 — never resets W65C02S! The Z80 owns the bus here, so it starts at $0000
         * with its first opcode read in the loop below. */
        jes_mcp_pulse_z80_reset(&g_mcp, 50u);
    }
    g_sys.z80_bus_active = true;
    jes_bus_slice_z80(&g_mcp, &g_sys, &g_z80_bus, tstates, hw_step_z80_bus_tstate);
    if (!g_z80_bus.driving_data) {
        set_data_bus_in();
    }
    g_sys.z80_bus_active = false;
}

/* The same for Micronix, which has its own memory, traps and ports */
static void __no_inline_not_in_flash_func(run_physical_micronix)(uint32_t tstates) {
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_Z80);
    g_sys.z80_bus_active = true;
    jes_bus_slice_micronix(&g_mcp, &g_sys, &g_z80_bus, tstates, hw_step_z80_bus_tstate);
    g_sys.z80_bus_active = false;
}

/* The disk of Micronix. The Z80 has no clock meanwhile and waits. */
static bool hw_mnx_disk_cb(void *user, bool write, uint32_t sector, uint8_t *buf) {
    (void)user;
    pause_core1_ipc(true);
    const bool ok = jes_mnx_disk_access(&g_mnx_disk, write, sector, buf);
    pause_core1_ipc(false);
    return ok;
}

/* Micronix has a picture of its own, without the frame buffer. Everything else needs that, the menu too. */
static void show_terminal(bool on) {
    static bool shown = false;
    if (on == shown) return;
    jes_painter_finish(&g_painter);
    jes_hstx_show_terminal(on ? &g_term80 : NULL);
    shown = on;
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
    busy_wait_at_least_cycles(JES_CLOCKS(150u));

    uint16_t addr = read_addr_bus();
    bool is_read  = gpio_get(JES_PIN_BUS_RW_N);
    if (is_read) {
        set_data_bus_out(mem_read(addr, mctx));
        gpio_put(JES_PIN_CPU_PHI2, 1);
        busy_wait_at_least_cycles(JES_CLOCKS(200u));
        gpio_put(JES_PIN_CPU_PHI2, 0);
        busy_wait_at_least_cycles(JES_CLOCKS(25u)); /* > 10 ns t_DHR hold */
        set_data_bus_in();
    } else {
        gpio_put(JES_PIN_CPU_PHI2, 1);
        busy_wait_at_least_cycles(JES_CLOCKS(167u));
        uint8_t val = read_data_bus();
        gpio_put(JES_PIN_CPU_PHI2, 0);
        mem_write(addr, val, mctx);
    }
}

static void selftest_hw_z80_step(uint8_t (*mem_read)(uint16_t, void *),
                                 void (*mem_write)(uint16_t, uint8_t, void *),
                                 uint8_t (*io_read)(uint8_t, void *),
                                 void (*io_write)(uint8_t, uint8_t, void *),
                                 void *mctx, void *ctx) {
    (void)ctx;
    gpio_put(JES_PIN_CPU_IRQB, 1);
    gpio_put(JES_PIN_Z80_CLK, 1);
    busy_wait_at_least_cycles(JES_CLOCKS(200u));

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
    busy_wait_at_least_cycles(JES_CLOCKS(200u));
}

static void run_hw_bringup_selftest(const jes_psram_info_t *psram) {
    jes_selftest_hal_t hal = {
        .ctx = NULL,
        .step_65c02_cycle = selftest_hw_65c02_step,
        .step_z80_cycle   = selftest_hw_z80_step,
        .on_cpu_reset     = NULL,
    };
    jes_selftest_report_t rep;
    (void)jes_selftest_run(&g_mcp, &hal, &rep);
    (void)jes_selftest_describe(&rep, psram, g_selftest_text, g_selftest_line);
    jes_usb_cdc_set_greeting(g_selftest_text);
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

static size_t active_wram_save_size(const jes_system_t *sys) {
    if (sys->cpu_mode == JES_CPU_MODE_SMS) {
        for (size_t i = 16384u; i < 32768u; i++) {
            if (sys->wram[i] != 0u) return 32768u;
        }
        for (size_t i = 8192u; i < 16384u; i++) {
            if (sys->wram[i] != 0u) return 16384u;
        }
    }
    return 8192u;
}

/* Checksum of the part of the WRAM that the save of the active game can hold. While it is the same there is nothing to write,
 * and a missing card is no problem. */
static uint32_t wram_crc(void) {
    uint32_t n = (g_sys.cpu_mode == JES_CPU_MODE_SMS) ? 32768u : 8192u;
    if (g_active_rom_idx == -2) n = g_jacc.cart_info.sram_size;
    return jes_ipc_crc32(0u, g_sys.wram, (n > 32768u) ? 32768u : n);
}

/* True when nothing gets lost if the game ends now */
static bool save_active_wram_hw(void) {
    if (g_sys.cpu_mode == JES_CPU_MODE_Z80_SBC || g_sys.cpu_mode == JES_CPU_MODE_TI85 ||
        g_sys.cpu_mode == JES_CPU_MODE_MICRONIX) return true;
    if (g_active_rom_idx == -1) return true;
    const uint32_t crc = wram_crc();
    if (crc == g_saved_crc) return true;

    bool saved = false;
    if (g_active_rom_idx >= 0) {
        const size_t sav_sz = active_wram_save_size(&g_sys);
        uint8_t rom_idx = (uint8_t)g_active_rom_idx;
        pause_core1_ipc(true);
        for (int attempt = 0; attempt < 2 && !saved; attempt++) {
            saved = esp_ipc_find_rom(&g_esp, &g_active_game, &rom_idx) &&
                    esp_ipc_write_sav(&g_esp, rom_idx, g_sys.wram, sav_sz);
        }
        pause_core1_ipc(false);
        if (saved) g_active_rom_idx = g_osd.active_rom_idx = (int)rom_idx;
    } else if (g_jacc.cart_info.sram_size == 0u) {
        return true; /* This cartridge cannot save */
    } else if (jacc_pio_usb_dock_connected()) {
        pause_core1_ipc(true);
        saved = jacc_sync_sram_to_cartridge(&g_jacc, &g_sys);
        pause_core1_ipc(false);
    }
    if (saved) g_saved_crc = crc;
    else printf("[JES] The game could not be saved\n");
    return saved;
}

/* Tell the player in the hardware menu, which works even when the game does not */
static void open_menu_with(const char *notice, bool save_failed) {
    g_osd.open         = true;
    g_osd.cursor       = 0;
    g_osd.prev_buttons = g_sys.pad_buttons[0];
    g_osd.notice       = notice;
    g_osd.save_failed  = save_failed;
}

static void close_menu(void) {
    g_osd.open        = false;
    g_osd.notice      = NULL;
    g_osd.save_failed = false;
}

/* Save the game. When that fails, open the menu and return false: the game must go on, it has the only copy. */
static bool save_or_tell(void) {
    if (save_active_wram_hw()) return true;
    open_menu_with((g_active_rom_idx == -2) ? "NOT SAVED: CHECK CARTRIDGE AND DOCK" : "NOT SAVED: CHECK THE MICROSD CARD", true);
    return false;
}

/* Back to the ROM selector, without saving */
static void boot_to_bios_menu_hw(void) {
    g_active_rom_idx = -1;
    g_osd.active_rom_idx = -1;
    clear_65c02_nmi();
    jes_z80_bus_state_reset(&g_z80_bus);
    set_data_bus_in();

    pause_core1_ipc(true);
    if (!esp_ipc_scan_and_load_dir(&g_esp, &g_sys)) g_sd_was_present = false; /* The main loop tries again */
    pause_core1_ipc(false);

    jes_load_bios(&g_sys, k_jes_bios_rom, sizeof(k_jes_bios_rom));
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_65C02);
    jes_mcp_pulse_reset(&g_mcp, 5000u);
}

static void launch_sdcard_rom_hw(uint8_t rom_idx) {
    if (!g_psram_ok) {
        printf("[JES] Cannot stage ROM: U5 QSPI PSRAM unavailable.\n");
        return;
    }

    const jes_dir_entry_t game = g_sys.rom_dir[rom_idx];
    esp_ipc_sav_t sav = ESP_IPC_SAV_NONE;
    pause_core1_ipc(true);
    bool ok = esp_ipc_load_rom(&g_esp, &g_sys, rom_idx, g_rom_stage_buf, JES_PSRAM_STAGE_SIZE);
    if (ok && g_sys.cpu_mode == JES_CPU_MODE_MICRONIX) {
        jes_mnx_disk_start(&g_mnx_disk, g_mnx.cylinders * g_mnx.heads * g_mnx.sectors);
        jes_mnx_set_time(&g_mnx, 0u); /* The console has no clock with a battery */
    } else if (ok && g_sys.cpu_mode != JES_CPU_MODE_Z80_SBC && g_sys.cpu_mode != JES_CPU_MODE_TI85) {
        memset(g_sys.wram, 0, sizeof(g_sys.wram));
        size_t max_sav = (g_sys.cpu_mode == JES_CPU_MODE_SMS) ? 32768u : 8192u;
        sav = esp_ipc_load_sav(&g_esp, rom_idx, g_sys.wram, max_sav);
    }
    pause_core1_ipc(false);

    if (!ok) {
        printf("[JES] Failed to load microSD ROM index %u\n", rom_idx);
        boot_to_bios_menu_hw();
        open_menu_with("THE GAME COULD NOT BE READ", false);
        return;
    }
    if (sav == ESP_IPC_SAV_FAILED) {
        /* There may be a good save. A game that starts without it would write a blank one over it. */
        printf("[JES] Failed to read the save of microSD ROM index %u\n", rom_idx);
        boot_to_bios_menu_hw();
        open_menu_with("NOT STARTED: SAVE COULD NOT BE READ", false);
        return;
    }

    g_active_game = game;
    g_active_rom_idx = (int)rom_idx;
    g_osd.active_rom_idx = (int)rom_idx;
    g_saved_crc = wram_crc();
    clear_65c02_nmi();
    g_sys.z80_reset_req = false;
    jes_z80_bus_state_reset(&g_z80_bus);
    set_data_bus_in();
    jes_bus_owner_t owner = (g_sys.cpu_mode == JES_CPU_MODE_Z80_SOLO ||
                             g_sys.cpu_mode == JES_CPU_MODE_SMS ||
                             g_sys.cpu_mode == JES_CPU_MODE_Z80_SBC ||
                             g_sys.cpu_mode == JES_CPU_MODE_TI85 ||
                             g_sys.cpu_mode == JES_CPU_MODE_MICRONIX)
                          ? JES_BUS_OWNER_Z80
                          : JES_BUS_OWNER_65C02;
    jes_mcp_set_bus_owner(&g_mcp, owner);
    jes_mcp_pulse_reset(&g_mcp, 5000u);
}

/* False when the menu has to stay open */
static bool launch_jacc_cartridge_hw(void) {
    if (!g_psram_ok || !jacc_pio_usb_dock_connected()) return true;
    if (!save_or_tell()) return false;

    const jacc_cart_client_t before = g_jacc;
    pause_core1_ipc(true);
    jacc_client_init(&g_jacc, jacc_pio_usb_cdc_transport());
    bool loaded = jacc_load_inserted_cartridge(&g_jacc, &g_sys, g_rom_stage_buf, JES_PSRAM_STAGE_SIZE);
    pause_core1_ipc(false);

    if (loaded) {
        g_active_rom_idx = -2;
        g_osd.active_rom_idx = -2;
        g_saved_crc = wram_crc();
        clear_65c02_nmi();
        g_sys.z80_reset_req = false;
        jes_z80_bus_state_reset(&g_z80_bus);
        set_data_bus_in();
        jes_bus_owner_t owner = (g_sys.cpu_mode == JES_CPU_MODE_SMS)
                              ? JES_BUS_OWNER_Z80
                              : JES_BUS_OWNER_65C02;
        jes_mcp_set_bus_owner(&g_mcp, owner);
        jes_mcp_pulse_reset(&g_mcp, 5000u);
        printf("[J_ACC] Launched physical cartridge directly onto silicon!\n");
    } else {
        printf("[J_ACC] Cartridge probe/dump failed.\n");
        if (g_jacc.staged) boot_to_bios_menu_hw(); /* The game before is no longer whole. It was saved above. */
        else g_jacc = before;                      /* It goes on, and may be from a cartridge itself */
        open_menu_with("CARTRIDGE COULD NOT BE READ", false);
        return false;
    }
    return true;
}

/* ============================================================================
 * Core 1: HSTX HDMI+Audio, Picture Lines, ESP32 Bluepad32 Polling & PIO-USB
 * ============================================================================ */
static void core1_media_and_ipc_entry(void) {
    jes_hstx_hdmi_init();
    jacc_pio_usb_init();
    __dmb();
    g_core1_started = true;

    uint32_t last_poll_ms = 0u;
    uint8_t  last_kbd_seq = 0u;
    while (true) {
        /* Pause BEFORE jacc_pio_usb_task() so Core 0 and Core 1 NEVER call tuh_task() concurrently! */
        if (g_core1_pause_ipc) {
            __dmb();
            g_core1_ipc_paused = true;
            sleep_us(200);
            continue;
        }
        g_core1_ipc_paused = false;
        __dmb();

        (void)jes_painter_work(&g_painter); /* One picture line at most, then the USB host gets its turn */
        jacc_pio_usb_task();

        uint32_t now_ms = to_ms_since_boot(get_absolute_time());
        if ((now_ms - last_poll_ms) >= 4u) {
            last_poll_ms = now_ms;
            /* 1-transaction CRC-16 poll of ESP32 Bluepad32 gamepads + BT HID keyboard.
             * NOTE (FW-NEW-4): Core 1 NEVER accesses g_mcp; Core 0 owns U10 MCP23S17 exclusively! */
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
    /* 1. Exact integer dual-PLL clocks: clk_sys=144MHz, clk_usb=48MHz, clk_hstx=126MHz */
    configure_jes_clocks();

    /* Initialize native USB-C Device CDC stdio driver (RHPort 0 / J_USB) */
    jes_usb_cdc_stdio_init();

    /* 2. Initialize U5 8 MB QSPI PSRAM (APS6404L-3SQR-SN on GPIO8 = QMI CS1n) */
    jes_psram_info_t psram_info;
    g_psram_ok = jes_psram_init(JES_SYS_MHZ * MHZ, &psram_info);

    /* 3. Configure shared dual-CPU bus GPIOs BEFORE U10 reset/BUSACK clocking */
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

    /* 4. Configure shared SPI1 in SPI Mode 3 (CPOL=1, CPHA=1) @ 7.2 MHz for U10 MCP23S17 + U3 ESP32.
     * Asking for 7.5 MHz gives 7.2 MHz from the 144 MHz clock. Not faster: the ESP32 puts out its data up to
     * 44 ns after the clock edge (native pins), U16 adds 5 ns, and half a clock is 69 ns (50 ns at 10 MHz). */
    mutex_init(&g_spi1_lock);
    gpio_init(JES_PIN_EXP_CS_N); gpio_set_dir(JES_PIN_EXP_CS_N, GPIO_OUT); gpio_put(JES_PIN_EXP_CS_N, 1);
    gpio_init(JES_PIN_ESP_CS_N); gpio_set_dir(JES_PIN_ESP_CS_N, GPIO_OUT); gpio_put(JES_PIN_ESP_CS_N, 1);
    spi_init(spi1, 7500000);
    spi_set_format(spi1, 8, SPI_CPOL_1, SPI_CPHA_1, SPI_MSB_FIRST);
    gpio_set_function(JES_PIN_SPI1_SCK,  GPIO_FUNC_SPI);
    gpio_set_function(JES_PIN_SPI1_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(JES_PIN_SPI1_MISO, GPIO_FUNC_SPI);

    /* Initialize POR-safe MCP23S17 bus arbiter (J_ACC starts COLD: ACC_VBUS_EN = 0!) & ESP32 IPC */
    jes_mcp_init(&g_mcp, spi1_mcp_xfer, mcp_delay_us, NULL);
    jes_mcp_set_z80_clock_cb(&g_mcp, hw_pulse_z80_clk);
    esp_ipc_transport_t esp_io = { .spi_xfer = spi1_esp_xfer, .delay_us = bus_delay_us, .ctx = NULL };
    esp_ipc_init(&g_esp, esp_io);

    /* 5. Run non-destructive bring-up self-test (keeps J_ACC cold!). Its result goes to every terminal that opens the
     * USB serial port, and into the on-screen menu. */
    run_hw_bringup_selftest(&psram_info);

    /* 6. Initialize portable JES chipset, shared OSD & Boot Menu BIOS */
    jes_init(&g_sys,
             g_psram_ok ? g_prg_arena : s_fallback_prg,
             g_psram_ok ? g_chr_arena : s_fallback_chr);
    jes_painter_init(&g_painter, &g_sys, jes_hstx_framebuffer_rgb565());
    jes_pace_init(&g_pace);
    /* Register live Z80 bus-servicing ~BUSREQ drain hook AFTER g_sys memory arenas are valid */
    jes_mcp_set_z80_service_cb(&g_mcp, hw_z80_drain_service_cb, NULL);
    jes_osd_init(&g_osd, true);
    g_osd.status = g_selftest_line;
    g_sys.launch_cb = on_bios_launch_cb;
    g_sys.launch_user_data = NULL;
    g_sys.uart_tx_cb = hw_sbc_uart_tx_cb;
    g_sys.uart_tx_user_data = NULL;
    if (g_psram_ok) { /* Without it no .mnx file is accepted */
        jes_mnx_disk_init(&g_mnx_disk, &g_esp, (void *)JES_PSRAM_DISK_ADDR, JES_PSRAM_DISK_SIZE);
        jes_attach_micronix(&g_sys, &g_mnx, &g_term80, (uint8_t *)JES_PSRAM_MNX_ADDR, hw_mnx_disk_cb);
    }

    /* Initial microSD ROM directory probe (auto-rescanned below once ESP32 + SD mount complete!) */
    if (esp_ipc_scan_and_load_dir(&g_esp, &g_sys)) {
        g_esp_was_online = true;
        g_sd_was_present = true;
    } else {
        g_esp_was_online = false;
        g_sd_was_present = false;
    }
    jes_load_bios(&g_sys, k_jes_bios_rom, sizeof(k_jes_bios_rom));

    /* 7. Launch Core 1 HSTX HDMI+Audio, ESP32 Bluepad32 IPC & J_ACC PIO-USB Host */
    multicore_launch_core1(core1_media_and_ipc_entry);
    while (!g_core1_started) {
        jes_usb_cdc_task();
    }

    /* 8. Grant bus to W65C02S (with Z84C00 verified in ~BUSACK=0 High-Z!) and boot the BIOS Menu! */
    jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_65C02);
    jes_mcp_pulse_reset(&g_mcp, 5000u);

    uint32_t last_hdmi_frame = jes_hstx_frame_count();

    /* 9. Main 60 Hz frame-locked dual-CPU execution loop */
    while (true) {
        /* Sync game frame pacing cleanly to the 60 Hz HSTX HDMI vertical refresh. The USB serial port gets its turn at
         * least once, even when a game needs longer than a frame. */
        do {
            jes_usb_cdc_task();
        } while (jes_hstx_frame_count() == last_hdmi_frame);
        last_hdmi_frame = jes_hstx_frame_count();

        /* Service J_ACC USB-C cold-socket CC1/CC2 Rd attach gating & AP2171WG-7 ~FLG cutoff on Core 0
         * (60 Hz * 3 ticks = 50 ms debounce; gives Core 0 100% exclusive ownership of g_mcp!) */
        (void)jes_mcp_service_acc_port(&g_mcp);

        /* Pull latest Bluetooth (ESP32) + Wired HID (J_ACC) controller & keyboard states */
        jes_ipc_pad_state_t pads = g_live_pads;

        /* Cold-boot & SD hot-insert auto-scan (FW-NEW-3): ONLY latch g_esp_was_online / g_sd_was_present
         * once esp_ipc_scan_and_load_dir() succeeds, with a 500 ms retry throttle on transient busy/fail! */
        bool esp_now_online = g_esp.esp_online;
        bool sd_now_present = (pads.sys_flags & JES_IPC_SYS_SD_PRESENT) != 0u;
        if (!esp_now_online) {
            g_esp_was_online = false;
            g_sd_was_present = false;
        } else if (!sd_now_present) {
            g_sd_was_present = false;
        }

        if ((!g_esp_was_online && esp_now_online) ||
            (g_active_rom_idx == -1 && !g_sd_was_present && sd_now_present)) {
            uint32_t now_ms = to_ms_since_boot(get_absolute_time());
            if ((int32_t)(now_ms - g_next_sd_retry_ms) >= 0) {
                pause_core1_ipc(true);
                bool scanned = esp_ipc_scan_and_load_dir(&g_esp, &g_sys);
                pause_core1_ipc(false);
                if (scanned) {
                    g_esp_was_online = true;
                    g_sd_was_present = sd_now_present;
                    if (g_active_rom_idx == -1) {
                        clear_65c02_nmi();
                        jes_load_bios(&g_sys, k_jes_bios_rom, sizeof(k_jes_bios_rom));
                        jes_mcp_set_bus_owner(&g_mcp, JES_BUS_OWNER_65C02);
                        jes_mcp_pulse_w65c02_reset(&g_mcp, 2000u);
                    }
                } else if (!sd_now_present) {
                    /* ESP32 is online with empty microSD slot: wait quietly for hot-insert */
                    g_esp_was_online = true;
                } else {
                    g_next_sd_retry_ms = now_ms + 500u;
                }
            }
        }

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
        if ((g_sys.cpu_mode == JES_CPU_MODE_Z80_SBC || g_sys.cpu_mode == JES_CPU_MODE_MICRONIX) && tud_cdc_connected()) {
            while (tud_cdc_available() > 0u && jes_keyboard_has_room(&g_sys)) { /* The rest of a long paste waits */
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
            const bool open = !g_osd.open;
            close_menu();
            g_osd.open = open;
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
            if (save_or_tell()) {
                close_menu();
                boot_to_bios_menu_hw();
            }
            continue;
        }

        if (g_osd.open) {
            /* Both static-CMOS CPUs remain frozen with zero state loss while OSD is displayed */
            jes_osd_action_t act = jes_osd_handle_buttons(&g_osd, g_sys.pad_buttons[0]);
            if (act == JES_OSD_ACT_RESUME) {
                close_menu();
            } else if (act == JES_OSD_ACT_RETURN_OR_RESCAN) {
                if (g_osd.save_failed || save_or_tell()) { /* The player was told, and chose LEAVE WITHOUT SAVING */
                    close_menu();
                    boot_to_bios_menu_hw();
                }
            } else if (act == JES_OSD_ACT_LOAD_CART) {
                if (launch_jacc_cartridge_hw()) close_menu();
            } else if (act == JES_OSD_ACT_SOFT_RESET) {
                clear_65c02_nmi();
                jes_z80_bus_state_reset(&g_z80_bus);
                set_data_bus_in();
                jes_reset(&g_sys, false);
                if (g_sys.cpu_mode == JES_CPU_MODE_MICRONIX) jes_mnx_set_time(&g_mnx, 0u);
                jes_mcp_pulse_reset(&g_mcp, 5000u);
                close_menu();
            } else if (act == JES_OSD_ACT_SAVE_WRAM) {
                if (save_or_tell()) close_menu();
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

            show_terminal(false);
            jes_osd_render_rgb565(&g_osd, &g_sys, jes_hstx_framebuffer_rgb565());
            memset(g_audio_frame, 0, sizeof(g_audio_frame));
            (void)jes_hstx_push_audio(g_audio_frame, JES_AUDIO_RATE / 60u);
            continue;
        }

        /* Execute one full 262-scanline NTSC frame on physical silicon */
        const bool micronix = g_sys.cpu_mode == JES_CPU_MODE_MICRONIX;
        show_terminal(micronix);
        uint32_t frame_start_us = time_us_32();
        jes_begin_frame(&g_sys);
        bool turbo = g_sys.native_unlocked && ((g_sys.sys_ctrl & JES_SYS_TURBO_3M58) != 0);
        const bool counts_cycles = micronix || g_sys.cpu_mode == JES_CPU_MODE_SMS || /* Waiting for the disk is no reason */
                                   (g_sys.cpu_mode == JES_CPU_MODE_6502_SOLO && !g_sys.native_unlocked); /* and NES */
        if (counts_cycles) jes_pace_init(&g_pace);

        /* Pre-cushion 48 kHz HDMI audio ringbuffer (>= 256 stereo frames = 5.3 ms) */
        while (jes_hstx_audio_level() < 256u) {
            jes_audio_render_samples(&g_sys, g_audio_slice, 50u, turbo);
            (void)jes_hstx_push_audio(g_audio_slice, 50u);
        }

        uint32_t coop_z80_pending_ts = 0u;
        for (uint16_t y = 0; y < 262u; y++) {
            if (micronix) {
                jes_mnx_poll(&g_mnx, time_us_32());
                run_physical_micronix(254u);
            } else if (g_sys.cpu_mode == JES_CPU_MODE_6502_SOLO) {
                run_physical_65c02_cycles(turbo ? 227u : 114u, turbo);
            } else if (g_sys.cpu_mode == JES_CPU_MODE_Z80_SOLO ||
                       g_sys.cpu_mode == JES_CPU_MODE_SMS ||
                       g_sys.cpu_mode == JES_CPU_MODE_Z80_SBC ||
                       g_sys.cpu_mode == JES_CPU_MODE_TI85) {
                uint32_t ts = (g_sys.cpu_mode == JES_CPU_MODE_TI85) ? 382u
                            : (g_sys.cpu_mode == JES_CPU_MODE_SMS)  ? 228u : 254u;
                run_physical_z80_tstates(jes_pace_cycles(&g_pace, 1u, ts));
                if (g_sys.cpu_mode == JES_CPU_MODE_Z80_SOLO) {
                    jes_audio_tick_cpu_cycles(&g_sys, 114u, false);
                }
            } else {
                /* Asymmetric Dual-CPU Co-Op: run W65C02S per scanline and batch Z84C00 slices
                 * every 8 scanlines (plus y=239 & y=261), cutting SPI1 MCP23S17 bus-handoff
                 * overhead 8x while preserving scanline-group coherence! */
                run_physical_65c02_cycles(227u, true);
                if ((g_sys.z80_ctrl & JES_Z80_RUN) != 0u) {
                    coop_z80_pending_ts += 254u;
                }
                if (coop_z80_pending_ts > 0u &&
                    (((y & 7u) == 7u) || (y == 261u) ||
                     g_sys.z80_reset_req || ((g_sys.z80_ctrl & JES_Z80_RUN) == 0u))) {
                    run_physical_z80_tstates(jes_pace_cycles(&g_pace, 1u, coop_z80_pending_ts));
                    coop_z80_pending_ts = 0u;
                }
            }

            if (g_pending_launch) break;

            if (!micronix) jes_painter_line(&g_painter, y);
            jes_end_scanline(&g_sys, y);

            /* 16 slices * 50 stereo frames = exact 800 samples/frame (48.000 kHz / 60.00 Hz)
             * with 1.04 ms mid-frame APU/PSG register resolution + zero-underrun safety guard! */
            if ((y & 15u) == 15u) {
                jes_audio_render_samples(&g_sys, g_audio_slice, 50u, turbo);
                (void)jes_hstx_push_audio(g_audio_slice, 50u);
                while (jes_hstx_audio_level() < 128u) {
                    jes_audio_render_samples(&g_sys, g_audio_slice, 50u, turbo);
                    (void)jes_hstx_push_audio(g_audio_slice, 50u);
                }
            }
        }

        /* Average over about 16 frames, for the menu */
        uint32_t frame_us = time_us_32() - frame_start_us;
        g_osd.frame_us = (g_osd.frame_us == 0u) ? frame_us : (g_osd.frame_us * 15u + frame_us + 8u) / 16u;
        jes_pace_frame(&g_pace, frame_us, !counts_cycles);
        g_osd.cpu_percent = (g_pace.speed * 100u + JES_PACE_FULL / 2u) / JES_PACE_FULL;

        if (g_pending_launch) {
            g_pending_launch = false;
            g_osd.frame_us = 0u;
            jes_pace_init(&g_pace);
            jes_painter_finish(&g_painter);
            launch_sdcard_rom_hw(g_pending_rom_idx);
        }
    }

    return 0;
}
