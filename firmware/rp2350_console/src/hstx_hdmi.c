/*
 * JES-01 Rev 0.7 — RP2350B HSTX 640x480p60 CEA-861 HDMI Video + 48 kHz Audio Engine
 *
 * Pin Mapping (Zero-via straight-line differential pairs on Rev 0.7 PCB):
 *   GPIO12 = HSTX_CKN   GPIO13 = HSTX_CKP
 *   GPIO14 = HSTX_D0N   GPIO15 = HSTX_D0P
 *   GPIO16 = HSTX_D1N   GPIO17 = HSTX_D1P
 *   GPIO18 = HSTX_D2N   GPIO19 = HSTX_D2P
 *
 * Clocking:
 *   clk_hstx = 126.000 MHz (driven from pll_usb = 126 MHz, completely decoupled
 *   from clk_sys = 144 MHz / clk_usb = 48 MHz!) -> 252 Mbps/lane DDR = 25.200 MHz
 *   exact CEA-861 pixel clock for 640x480p60 and exact N=6144/CTS=25200 48 kHz audio.
 *
 * DMA:
 *   One channel sends data to the HSTX FIFO. A second one loads the next control block into it whenever it finishes. The
 *   blocks form a ring of 32 lines that plays without the CPU (jes_hdmi_lines.c). DMA_IRQ_0 comes every 4 lines and
 *   prepares the lines that have become free, sound packets included. It has up to 28 lines (0.9 ms) to do that, so it
 *   runs at a low priority: the USB host for J_ACC on the same core interrupts it, never the other way round.
 */

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("no-tree-loop-distribute-patterns")
#endif

#include "jes_board_rev04.h"
#include "jes_chipset.h"
#include "jes_hdmi_audio.h"
#include "jes_hdmi_lines.h"
#include "pico/stdlib.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "hardware/structs/bus_ctrl.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include <string.h>

/* Below the USB host's 1 ms timer (0x80). Only the main loop of core 1 waits for this interrupt. */
#define HDMI_IRQ_PRIORITY 0xC0u

/* 256x240 RGB565 framebuffer (120 KB in RP2350B SRAM) */
static uint16_t g_fb_rgb565[JES_SCREEN_H][JES_SCREEN_W] __attribute__((aligned(4)));

/* Lock-free 48 kHz stereo audio ringbuffer */
static jes_hdmi_audio_ring_t g_audio_ring;

/* The ring of prepared lines, and the two DMA channels that play it */
static jes_hdmi_lines_t g_lines;
static uint g_dma_data;
static uint g_dma_loader;

_Static_assert(sizeof(jes_hdmi_seg_t) == 16u, "A control block must fit the four AL3 registers of a DMA channel");

void jes_hstx_set_aspect_4_3(bool wide_4_3) {
    g_lines.wide_4_3 = wide_4_3;
}

uint16_t *jes_hstx_framebuffer_rgb565(void) {
    return &g_fb_rgb565[0][0];
}

uint32_t jes_hstx_frame_count(void) {
    return g_lines.frames;
}

/* Returns when all prepared lines belong to a frame of the new kind, after one to two frames */
static void show_now(jes_hdmi_show_t what) {
    g_lines.show = what;
    const uint32_t before = g_lines.frames;
    while (g_lines.frames - before < 2u) {
        tight_loop_contents();
    }
}

/* Show this terminal, or the frame buffer again (NULL). Core 0 only, and only when nobody draws. The lines of the terminal
 * are made in the frame buffer, so nobody may draw there until the terminal is gone. It is black then. */
void jes_hstx_show_terminal(const jes_term80_t *terminal) {
    if (terminal == g_lines.terminal) return;
    if (terminal != NULL) {
        g_lines.terminal = terminal;
        __dmb();
        show_now(JES_HDMI_TERMINAL);
        memset(g_fb_rgb565[JES_HDMI_TERMINAL_ROWS], 0, sizeof(g_fb_rgb565) - JES_HDMI_TERMINAL_ROWS * sizeof(g_fb_rgb565[0]));
    } else {
        show_now(JES_HDMI_BLACK);
        g_lines.terminal = NULL;
        memset(g_fb_rgb565, 0, JES_HDMI_TERMINAL_ROWS * sizeof(g_fb_rgb565[0]));
        __dmb();
        show_now(JES_HDMI_PICTURE); /* A black frame is made of the last row, so nobody may draw until it is over */
    }
}

uint32_t jes_hstx_push_audio(const int16_t *stereo_lr, uint32_t frames) {
    return jes_hdmi_audio_ring_push(&g_audio_ring, stereo_lr, frames);
}

uint32_t jes_hstx_audio_level(void) {
    return jes_hdmi_audio_ring_level(&g_audio_ring);
}

static void __isr __not_in_flash_func(hstx_dma_irq_handler)(void) {
    dma_hw->ints0 = 1u << g_dma_data;
    jes_hdmi_lines_refill(&g_lines, dma_hw->ch[g_dma_loader].read_addr);
}

static uint32_t hstx_block_ctrl(enum dma_channel_transfer_size size, uint dreq, uint chain_to, bool irq) {
    dma_channel_config c = dma_channel_get_default_config(g_dma_data);
    channel_config_set_transfer_data_size(&c, size);
    channel_config_set_dreq(&c, dreq);
    channel_config_set_chain_to(&c, chain_to);
    channel_config_set_irq_quiet(&c, !irq);
    channel_config_set_high_priority(&c, true);
    return channel_config_get_ctrl_value(&c);
}

void jes_hstx_hdmi_init(void) {
    memset(g_fb_rgb565, 0, sizeof(g_fb_rgb565));
    jes_hdmi_audio_ring_init(&g_audio_ring);

    /* Configure RP2350B HSTX TMDS encoder for RGB565 -> 3x 10-bit TMDS lanes */
    hstx_ctrl_hw->expand_tmds =
        (4u << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB) | (8u  << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB) |
        (5u << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB) | (3u  << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB) |
        (4u << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB) | (29u << HSTX_CTRL_EXPAND_TMDS_L0_ROT_LSB);

    /* A 32-bit word holds two pixels, the lower half first */
    hstx_ctrl_hw->expand_shift =
        (2u  << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB) |
        (16u << HSTX_CTRL_EXPAND_SHIFT_ENC_SHIFT_LSB) |
        (1u  << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB) |
        (0u  << HSTX_CTRL_EXPAND_SHIFT_RAW_SHIFT_LSB);

    hstx_ctrl_hw->csr = 0;
    hstx_ctrl_hw->csr =
        HSTX_CTRL_CSR_EXPAND_EN_BITS |
        (5u << HSTX_CTRL_CSR_CLKDIV_LSB) |
        (5u << HSTX_CTRL_CSR_N_SHIFTS_LSB) |
        (2u << HSTX_CTRL_CSR_SHIFT_LSB) |
        HSTX_CTRL_CSR_EN_BITS;

    /* Exact Rev 0.7 HSTX pin polarity map:
     *   GPIO12=CKN, GPIO13=CKP, GPIO14=D0N, GPIO15=D0P, GPIO16=D1N, GPIO17=D1P, GPIO18=D2N, GPIO19=D2P */
    hstx_ctrl_hw->bit[0] = HSTX_CTRL_BIT0_CLK_BITS | HSTX_CTRL_BIT0_INV_BITS; /* GPIO12 CKN */
    hstx_ctrl_hw->bit[1] = HSTX_CTRL_BIT0_CLK_BITS;                            /* GPIO13 CKP */
    for (uint lane = 0; lane < 3; lane++) {
        uint bit_n = 2u + lane * 2u;
        uint bit_p = 3u + lane * 2u;
        uint32_t sel = ((lane * 10u) << HSTX_CTRL_BIT0_SEL_P_LSB) |
                       ((lane * 10u + 1u) << HSTX_CTRL_BIT0_SEL_N_LSB);
        hstx_ctrl_hw->bit[bit_n] = sel | HSTX_CTRL_BIT0_INV_BITS;
        hstx_ctrl_hw->bit[bit_p] = sel;
    }

    for (uint pin = JES_PIN_HSTX_BASE; pin < JES_PIN_HSTX_BASE + 8u; pin++) {
        gpio_set_function(pin, GPIO_FUNC_HSTX);
        /* Behind the 270 ohm resistors, the 4 mA that pins start with can leave a TV only 0.36 V
         * per wire. HDMI asks for at least 0.40 V, and 12 mA gives at least 0.43 V. */
        gpio_set_drive_strength(pin, GPIO_DRIVE_STRENGTH_12MA);
    }

    /* Claim both HSTX DMA channels BEFORE jacc_pio_usb_init() runs on Core 1 */
    g_dma_data   = (uint)dma_claim_unused_channel(true);
    g_dma_loader = (uint)dma_claim_unused_channel(true);

    const jes_hdmi_dma_t dma = {
        .ctrl_words     = hstx_block_ctrl(DMA_SIZE_32, DREQ_HSTX, g_dma_loader, false),
        .ctrl_words_irq = hstx_block_ctrl(DMA_SIZE_32, DREQ_HSTX, g_dma_loader, true),
        .ctrl_pixels    = hstx_block_ctrl(DMA_SIZE_16, DREQ_HSTX, g_dma_loader, false),
        .ctrl_restart   = hstx_block_ctrl(DMA_SIZE_32, DREQ_FORCE, g_dma_loader, false),
        .fifo_addr      = (uintptr_t)&hstx_fifo_hw->fifo,
        .restart_addr   = (uintptr_t)&dma_hw->ch[g_dma_loader].read_addr,
    };
    jes_hdmi_lines_init(&g_lines, &dma, &g_fb_rgb565[0][0], &g_audio_ring);

    /* The loader writes four words to the data channel each time it is started. The last one starts that channel. */
    dma_channel_config cfg = dma_channel_get_default_config(g_dma_loader);
    channel_config_set_write_increment(&cfg, true);
    channel_config_set_ring(&cfg, true, 4u); /* Back to AL3_CTRL after 16 bytes */
    channel_config_set_high_priority(&cfg, true);
    dma_channel_configure(g_dma_loader, &cfg, &dma_hw->ch[g_dma_data].al3_ctrl,
                          &g_lines.seg[0], 4u, false);

    /* The FIFO lasts for about 76 clocks at a change of block. The DMA goes first on the bus, as in the Pico examples. */
    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;

    dma_channel_set_irq0_enabled(g_dma_data, true);
    irq_set_exclusive_handler(DMA_IRQ_0, hstx_dma_irq_handler);
    irq_set_priority(DMA_IRQ_0, HDMI_IRQ_PRIORITY);
    irq_set_enabled(DMA_IRQ_0, true);
    dma_channel_start(g_dma_loader);
}
