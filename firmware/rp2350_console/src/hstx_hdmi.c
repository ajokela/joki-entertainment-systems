/*
 * JES Phase 0 Rev 0.4 — RP2350B HSTX 640x480p60 CEA-861 TMDS HDMI Video Engine
 * Pin Mapping (Zero-via straight-line differential pairs on Rev 0.4 PCB):
 *   GPIO12 = HSTX_CKN   GPIO13 = HSTX_CKP
 *   GPIO14 = HSTX_D0N   GPIO15 = HSTX_D0P
 *   GPIO16 = HSTX_D1N   GPIO17 = HSTX_D1P
 *   GPIO18 = HSTX_D2N   GPIO19 = HSTX_D2P
 *
 * Output Timing: 640x480 @ 59.94/60 Hz (25.2 MHz pixel clock, 126 MHz HSTX DDR = 252 Mbps/lane)
 * Scaling: Crisp integer 2x horizontal & vertical scaling (256x240 -> 512x480 centered inside 640x480).
 */

#include "jes_board_rev04.h"
#include "jes_chipset.h"
#include "pico/stdlib.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include <string.h>

#define MODE_H_ACTIVE        640u
#define MODE_H_FRONT_PORCH   16u
#define MODE_H_SYNC_WIDTH    96u
#define MODE_H_BACK_PORCH    48u
#define MODE_V_ACTIVE        480u
#define MODE_V_FRONT_PORCH   10u
#define MODE_V_SYNC_WIDTH    2u
#define MODE_V_BACK_PORCH    33u
#define MODE_V_TOTAL         (MODE_V_ACTIVE + MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH + MODE_V_BACK_PORCH)

#define TMDS_CTRL_00         0x354u
#define TMDS_CTRL_01         0x0ABu
#define TMDS_CTRL_10         0x154u
#define TMDS_CTRL_11         0x2ABu

#define SYNC_V0_H0           (TMDS_CTRL_00 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V0_H1           (TMDS_CTRL_01 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V1_H0           (TMDS_CTRL_10 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V1_H1           (TMDS_CTRL_11 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))

#define HSTX_CMD_RAW         (0x0u << 12)
#define HSTX_CMD_RAW_REPEAT  (0x1u << 12)
#define HSTX_CMD_TMDS        (0x2u << 12)
#define HSTX_CMD_TMDS_REPEAT (0x3u << 12)
#define HSTX_CMD_NOP         (0xFu << 12)

static uint32_t g_vblank_vsync_off[] = {
    HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH, SYNC_V1_H1,
    HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH,  SYNC_V1_H0,
    HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH + MODE_H_ACTIVE), SYNC_V1_H1,
    HSTX_CMD_NOP
};

static uint32_t g_vblank_vsync_on[] = {
    HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH, SYNC_V0_H1,
    HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH,  SYNC_V0_H0,
    HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH + MODE_H_ACTIVE), SYNC_V0_H1,
    HSTX_CMD_NOP
};

/* Ping-pong 640-pixel RGB565 active scanlines (2x scaled from JES 256-pixel RGB888 scanline) */
static uint16_t g_line_rgb565[2][MODE_H_ACTIVE];
static uint32_t g_active_cmd[2][8 + MODE_H_ACTIVE / 2];
static volatile uint32_t g_scanline = 0;
static int g_dma_ch = -1;

/* Convert 256-pixel JES ARGB8888 line -> centered 512px integer-2x inside 640px RGB565 */
void jes_hstx_submit_scanline(uint16_t nes_y, const uint32_t *argb_256) {
    uint16_t *dst = g_line_rgb565[nes_y & 1u];
    /* 64px black left/right pillarbox border for clean 4:3 integer scaling */
    memset(dst, 0, 64u * sizeof(uint16_t));
    for (uint32_t x = 0; x < JES_SCREEN_W; x++) {
        uint32_t c = argb_256[x];
        uint16_t r5 = (uint16_t)((c >> 19) & 0x1Fu);
        uint16_t g6 = (uint16_t)((c >> 10) & 0x3Fu);
        uint16_t b5 = (uint16_t)((c >> 3)  & 0x1Fu);
        uint16_t p  = (uint16_t)((r5 << 11) | (g6 << 5) | b5);
        dst[64u + 2u * x]     = p;
        dst[64u + 2u * x + 1] = p;
    }
    memset(dst + 64u + 512u, 0, 64u * sizeof(uint16_t));
}

static void __isr __not_in_flash_func(hstx_dma_irq_handler)(void) {
    dma_hw->ints0 = 1u << g_dma_ch;
    uint32_t line = g_scanline;
    if (line < MODE_V_FRONT_PORCH) {
        dma_channel_set_trans_count(g_dma_ch, sizeof(g_vblank_vsync_off) / 4u, false);
        dma_channel_set_read_addr(g_dma_ch, g_vblank_vsync_off, true);
    } else if (line < MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH) {
        dma_channel_set_trans_count(g_dma_ch, sizeof(g_vblank_vsync_on) / 4u, false);
        dma_channel_set_read_addr(g_dma_ch, g_vblank_vsync_on, true);
    } else if (line < MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH + MODE_V_BACK_PORCH) {
        dma_channel_set_trans_count(g_dma_ch, sizeof(g_vblank_vsync_off) / 4u, false);
        dma_channel_set_read_addr(g_dma_ch, g_vblank_vsync_off, true);
    } else {
        uint32_t active_y = line - (MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH + MODE_V_BACK_PORCH);
        uint32_t nes_y = active_y >> 1; /* Integer 2x vertical line doubling */
        uint32_t buf_idx = nes_y & 1u;
        uint32_t *cmd = g_active_cmd[buf_idx];
        cmd[0] = HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH; cmd[1] = SYNC_V1_H1;
        cmd[2] = HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH;  cmd[3] = SYNC_V1_H0;
        cmd[4] = HSTX_CMD_RAW_REPEAT | MODE_H_BACK_PORCH;  cmd[5] = SYNC_V1_H1;
        cmd[6] = HSTX_CMD_TMDS | MODE_H_ACTIVE;
        memcpy(&cmd[7], g_line_rgb565[buf_idx], MODE_H_ACTIVE * sizeof(uint16_t));
        cmd[7 + MODE_H_ACTIVE / 2] = HSTX_CMD_NOP;
        dma_channel_set_trans_count(g_dma_ch, 8u + MODE_H_ACTIVE / 2u, false);
        dma_channel_set_read_addr(g_dma_ch, cmd, true);
    }
    g_scanline = (line + 1u) % MODE_V_TOTAL;
}

void jes_hstx_hdmi_init(void) {
    /* Configure RP2350B HSTX TMDS encoder for RGB565 -> 3x 10-bit TMDS lanes */
    hstx_ctrl_hw->expand_tmds =
        (4u << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB) | (8u  << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB) |
        (5u << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB) | (3u  << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB) |
        (4u << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB) | (29u << HSTX_CTRL_EXPAND_TMDS_L0_ROT_LSB);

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

    /* Exact Rev 0.4 HSTX pin polarity map:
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
    }

    g_dma_ch = dma_claim_unused_channel(true);
    dma_channel_config cfg = dma_channel_get_default_config(g_dma_ch);
    channel_config_set_dreq(&cfg, DREQ_HSTX);
    dma_channel_configure(g_dma_ch, &cfg, &hstx_fifo_hw->fifo,
                          g_vblank_vsync_off, sizeof(g_vblank_vsync_off) / 4u, false);
    dma_channel_set_irq0_enabled(g_dma_ch, true);
    irq_set_exclusive_handler(DMA_IRQ_0, hstx_dma_irq_handler);
    irq_set_enabled(DMA_IRQ_0, true);
    dma_channel_start(g_dma_ch);
}

uint32_t jes_hstx_current_scanline(void) {
    return g_scanline;
}
