/*
 * JES Phase 0 Rev 0.5 — RP2350B HSTX 640x480p60 CEA-861 HDMI Video + 48 kHz Audio Engine
 *
 * Pin Mapping (Zero-via straight-line differential pairs on Rev 0.5 PCB):
 *   GPIO12 = HSTX_CKN   GPIO13 = HSTX_CKP
 *   GPIO14 = HSTX_D0N   GPIO15 = HSTX_D0P
 *   GPIO16 = HSTX_D1N   GPIO17 = HSTX_D1P
 *   GPIO18 = HSTX_D2N   GPIO19 = HSTX_D2P
 *
 * Clocking:
 *   clk_hstx = 126.000 MHz (driven from pll_usb = 126 MHz, completely decoupled
 *   from clk_sys = 120 MHz / clk_usb = 48 MHz!) -> 252 Mbps/lane DDR = 25.200 MHz
 *   exact CEA-861 pixel clock for 640x480p60 and exact N=6144/CTS=25200 48 kHz audio.
 *
 * Framebuffer:
 *   256x240 RGB565 in RP2350B SRAM (120 KB), scaled on the fly per scanline:
 *   - 1:1 integer 2x (512x480 centered inside 640x480 with 64px black borders)
 *   - 4:3 CRT stretch (nearest 5/4 horizontal expansion -> full 640x480)
 *
 * HDMI 1.4b Data Islands:
 *   - VBlank lines 0, 1, 2: Audio Clock Regeneration (ACR), AVI InfoFrame, Audio InfoFrame
 *   - HSync period (96 clocks) on active & remaining VBlank lines: 1x 48 kHz L-PCM
 *     Audio Sample Packet (1..4 stereo frames per packet from lock-free ringbuffer)
 *   - Active lines include full 8-clock Video Preamble + 2-clock Video Guard Band!
 */

#include "jes_board_rev04.h"
#include "jes_chipset.h"
#include "jes_hdmi_audio.h"
#include "pico/stdlib.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include <string.h>

#define MODE_H_ACTIVE        640u
#define MODE_H_FRONT_PORCH   16u
#define MODE_H_SYNC_WIDTH    96u
#define MODE_H_BACK_PORCH    48u
#define MODE_V_FRONT_PORCH   10u
#define MODE_V_SYNC_WIDTH    2u
#define MODE_V_BACK_PORCH    33u
#define MODE_V_ACTIVE        480u
#define MODE_V_TOTAL         (MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH + MODE_V_BACK_PORCH + MODE_V_ACTIVE)

#define SYNC_V0_H0           (JES_TMDS_CTRL_00 | (JES_TMDS_CTRL_00 << 10) | (JES_TMDS_CTRL_00 << 20))
#define SYNC_V0_H1           (JES_TMDS_CTRL_01 | (JES_TMDS_CTRL_00 << 10) | (JES_TMDS_CTRL_00 << 20))
#define SYNC_V1_H0           (JES_TMDS_CTRL_10 | (JES_TMDS_CTRL_00 << 10) | (JES_TMDS_CTRL_00 << 20))
#define SYNC_V1_H1           (JES_TMDS_CTRL_11 | (JES_TMDS_CTRL_00 << 10) | (JES_TMDS_CTRL_00 << 20))

/* Video Preamble (CTL0=1, CTL1=0, CTL2=0, CTL3=0) & Video Guard Band */
#define VID_PREAMBLE_V1_H1   (JES_TMDS_CTRL_11 | (JES_TMDS_CTRL_01 << 10) | (JES_TMDS_CTRL_00 << 20))
#define VID_GUARD_BAND       (JES_HDMI_GB_VID_L0 | (JES_HDMI_GB_VID_L1 << 10) | (JES_HDMI_GB_VID_L2 << 20))

#define HSTX_CMD_RAW         (0x0u << 12)
#define HSTX_CMD_RAW_REPEAT  (0x1u << 12)
#define HSTX_CMD_TMDS        (0x2u << 12)
#define HSTX_CMD_TMDS_REPEAT (0x3u << 12)
#define HSTX_CMD_NOP         (0xFu << 12)

/* 256x240 RGB565 framebuffer (120 KB in RP2350B SRAM) */
static uint16_t g_fb_rgb565[JES_SCREEN_H][JES_SCREEN_W];
static volatile bool     g_wide_4_3 = false;
static volatile uint32_t g_scanline = 0;
static volatile uint32_t g_frame_count = 0;

/* Ping-pong HSTX command buffers (built in SRAM for zero-stall DMA) */
/* Max words: 20 ctrl + 44 data island + 10 video preamble/gb + 1 cmd + 320 RGB565 pairs + 1 NOP < 410 */
static uint32_t g_cmd_buf[2][420];
static int g_dma_ch = -1;

/* Pre-encoded static Data Islands (sent once per VBlank with VSYNC=1, HSYNC=1) */
static uint32_t g_di_acr[44];
static uint32_t g_di_avi[44];
static uint32_t g_di_aud_info[44];

/* Lock-free 48 kHz stereo audio ringbuffer */
static jes_hdmi_audio_ring_t g_audio_ring;
static uint32_t g_audio_sample_acc = 0; /* Fractional accumulator: 48000 / 31500 lines/s = 1.5238 samples/line */

void jes_hstx_set_aspect_4_3(bool wide_4_3) {
    g_wide_4_3 = wide_4_3;
}

uint16_t *jes_hstx_framebuffer_rgb565(void) {
    return &g_fb_rgb565[0][0];
}

uint32_t jes_hstx_frame_count(void) {
    return g_frame_count;
}

uint32_t jes_hstx_current_scanline(void) {
    return g_scanline;
}

void jes_hstx_submit_scanline(uint16_t nes_y, const uint32_t *argb_256) {
    if (nes_y >= JES_SCREEN_H) return;
    uint16_t *dst = g_fb_rgb565[nes_y];
    for (uint32_t x = 0; x < JES_SCREEN_W; x++) {
        uint32_t c = argb_256[x];
        uint16_t r5 = (uint16_t)((c >> 19) & 0x1Fu);
        uint16_t g6 = (uint16_t)((c >> 10) & 0x3Fu);
        uint16_t b5 = (uint16_t)((c >> 3)  & 0x1Fu);
        dst[x] = (uint16_t)((r5 << 11) | (g6 << 5) | b5);
    }
}

uint32_t jes_hstx_push_audio(const int16_t *stereo_lr, uint32_t frames) {
    return jes_hdmi_audio_ring_push(&g_audio_ring, stereo_lr, frames);
}

/* Build one scanline's HSTX DMA command stream (either VBlank or Active Video + HDMI Audio) */
static uint32_t __not_in_flash_func(build_hdmi_scanline)(uint32_t line, uint32_t *cmd) {
    uint32_t n = 0;

    bool in_vsync = (line >= MODE_V_FRONT_PORCH) &&
                    (line < MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH);
    bool in_active = (line >= MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH + MODE_V_BACK_PORCH);

    uint32_t sync_h1 = in_vsync ? SYNC_V0_H1 : SYNC_V1_H1;
    uint32_t sync_h0 = in_vsync ? SYNC_V0_H0 : SYNC_V1_H0;

    /* 1. H Front Porch (16 clocks, HSYNC=1) */
    cmd[n++] = HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH;
    cmd[n++] = sync_h1;

    /* 2. H Sync (96 clocks, HSYNC=0): embed 1x Audio Sample Data Island when samples are due */
    /* 48000 Hz / 31500 Hz line rate = 32 / 21 samples per scanline */
    g_audio_sample_acc += 32u;
    uint32_t want_samples = g_audio_sample_acc / 21u;
    if (want_samples > 4u) want_samples = 4u;

    uint32_t avail = jes_hdmi_audio_ring_level(&g_audio_ring);
    bool emit_audio = (!in_vsync) && (want_samples > 0u) && (avail >= want_samples);

    if (emit_audio) {
        g_audio_sample_acc -= want_samples * 21u;
        int16_t pcm[8];
        (void)jes_hdmi_audio_ring_pop(&g_audio_ring, pcm, want_samples);
        jes_hdmi_packet_t pkt;
        jes_hdmi_build_audio_sample_packet(&pkt, pcm, (uint8_t)want_samples, &g_audio_ring.iec_frame_cnt);

        /* 12 clocks HSync control + 44 clocks Data Island + 40 clocks HSync control = 96 clocks */
        cmd[n++] = HSTX_CMD_RAW_REPEAT | 12u;
        cmd[n++] = sync_h0;
        cmd[n++] = HSTX_CMD_RAW | 44u;
        jes_hdmi_encode_data_island(&pkt, false, !in_vsync, &cmd[n]);
        n += 44u;
        cmd[n++] = HSTX_CMD_RAW_REPEAT | (MODE_H_SYNC_WIDTH - 12u - 44u);
        cmd[n++] = sync_h0;
    } else {
        if (want_samples > 0u && avail == 0u) {
            /* Keep accumulator bounded during silence/boot without bursting later */
            g_audio_sample_acc %= 21u;
        }
        cmd[n++] = HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH;
        cmd[n++] = sync_h0;
    }

    if (!in_active) {
        /* 3a. VBlank line: emit ACR (line 0), AVI InfoFrame (line 1), Audio InfoFrame (line 2) */
        const uint32_t *vblank_di = NULL;
        if (line == 0u)      vblank_di = g_di_acr;
        else if (line == 1u) vblank_di = g_di_avi;
        else if (line == 2u) vblank_di = g_di_aud_info;

        if (vblank_di) {
            /* HBackPorch (48) + 16 ctrl + 44 Data Island + remaining active blanking (580) = 688 */
            cmd[n++] = HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH + 16u);
            cmd[n++] = sync_h1;
            cmd[n++] = HSTX_CMD_RAW | 44u;
            memcpy(&cmd[n], vblank_di, 44u * sizeof(uint32_t));
            n += 44u;
            cmd[n++] = HSTX_CMD_RAW_REPEAT | (MODE_H_ACTIVE - 16u - 44u);
            cmd[n++] = sync_h1;
        } else {
            cmd[n++] = HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH + MODE_H_ACTIVE);
            cmd[n++] = sync_h1;
        }
    } else {
        /* 3b. Active Video line:
         *     38 clocks HBackPorch ctrl + 8 clocks Video Preamble + 2 clocks Video Guard Band = 48 */
        cmd[n++] = HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH - 10u);
        cmd[n++] = SYNC_V1_H1;
        cmd[n++] = HSTX_CMD_RAW_REPEAT | 8u;
        cmd[n++] = VID_PREAMBLE_V1_H1;
        cmd[n++] = HSTX_CMD_RAW_REPEAT | 2u;
        cmd[n++] = VID_GUARD_BAND;

        /* 640 active RGB565 pixels (320 x 32-bit words) */
        cmd[n++] = HSTX_CMD_TMDS | MODE_H_ACTIVE;
        uint16_t *dst = (uint16_t *)&cmd[n];
        uint32_t active_y = line - (MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH + MODE_V_BACK_PORCH);
        uint32_t nes_y = active_y >> 1; /* Integer 2x vertical line doubling */
        const uint16_t *src = g_fb_rgb565[nes_y];

        if (g_wide_4_3) {
            /* 256 -> 640 (exact 5:2 stretch: every 2 source pixels -> 5 output pixels) */
            uint32_t dx = 0;
            for (uint32_t sx = 0; sx < JES_SCREEN_W; sx += 2u) {
                uint16_t p0 = src[sx];
                uint16_t p1 = src[sx + 1u];
                dst[dx++] = p0;
                dst[dx++] = p0;
                dst[dx++] = p0;
                dst[dx++] = p1;
                dst[dx++] = p1;
            }
        } else {
            /* 1:1 integer 2x: 64px left border + 512px centered + 64px right border */
            memset(dst, 0, 64u * sizeof(uint16_t));
            uint16_t *mid = dst + 64u;
            for (uint32_t sx = 0; sx < JES_SCREEN_W; sx++) {
                uint16_t p = src[sx];
                mid[sx * 2u]      = p;
                mid[sx * 2u + 1u] = p;
            }
            memset(dst + 64u + 512u, 0, 64u * sizeof(uint16_t));
        }
        n += MODE_H_ACTIVE / 2u;
    }

    cmd[n++] = HSTX_CMD_NOP;
    return n;
}

static void __isr __not_in_flash_func(hstx_dma_irq_handler)(void) {
    dma_hw->ints0 = 1u << g_dma_ch;
    uint32_t line = g_scanline;
    uint32_t *buf = g_cmd_buf[line & 1u];
    uint32_t words = build_hdmi_scanline(line, buf);

    dma_channel_set_trans_count(g_dma_ch, words, false);
    dma_channel_set_read_addr(g_dma_ch, buf, true);

    uint32_t next = line + 1u;
    if (next >= MODE_V_TOTAL) {
        next = 0u;
        g_frame_count++;
    }
    g_scanline = next;
}

void jes_hstx_hdmi_init(void) {
    memset(g_fb_rgb565, 0, sizeof(g_fb_rgb565));
    jes_hdmi_audio_ring_init(&g_audio_ring);
    g_audio_sample_acc = 0u;

    /* Pre-encode static VBlank HDMI 1.4b Data Islands (HSYNC=1, VSYNC=1) */
    jes_hdmi_packet_t pkt;
    jes_hdmi_build_acr_packet(&pkt, JES_HDMI_ACR_N, JES_HDMI_ACR_CTS);
    jes_hdmi_encode_data_island(&pkt, true, true, g_di_acr);

    jes_hdmi_build_avi_infoframe(&pkt, true);
    jes_hdmi_encode_data_island(&pkt, true, true, g_di_avi);

    jes_hdmi_build_audio_infoframe(&pkt);
    jes_hdmi_encode_data_island(&pkt, true, true, g_di_aud_info);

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

    /* Exact Rev 0.5 HSTX pin polarity map:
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

    uint32_t words0 = build_hdmi_scanline(0u, g_cmd_buf[0]);
    g_scanline = 1u;

    g_dma_ch = dma_claim_unused_channel(true);
    dma_channel_config cfg = dma_channel_get_default_config(g_dma_ch);
    channel_config_set_dreq(&cfg, DREQ_HSTX);
    dma_channel_configure(g_dma_ch, &cfg, &hstx_fifo_hw->fifo,
                          g_cmd_buf[0], words0, false);
    dma_channel_set_irq0_enabled(g_dma_ch, true);
    irq_set_exclusive_handler(DMA_IRQ_0, hstx_dma_irq_handler);
    irq_set_enabled(DMA_IRQ_0, true);
    dma_channel_start(g_dma_ch);
}
