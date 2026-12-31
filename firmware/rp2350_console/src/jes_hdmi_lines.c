/*
 * JES-01: prepares the HDMI lines that the DMA plays (see jes_hdmi_lines.h)
 *
 * Everything that the DMA or the interrupt reads is in SRAM. The flash is shared with core 0 and can be busy for longer
 * than the HSTX FIFO lasts.
 */

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("no-tree-loop-distribute-patterns")
#endif

#include "jes_hdmi_lines.h"

#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#include "pico.h"
#endif
#ifndef __not_in_flash_func
#define __not_in_flash_func(fn) fn
#endif
#ifndef __not_in_flash
#define __not_in_flash(grp)
#endif

#define WORDS(a) (sizeof(a) / sizeof((a)[0]))
/* A plain inline function may still get a copy of its own, and that copy would be in flash */
#define ALWAYS_INLINE static inline __attribute__((always_inline))

/* Control symbols on lane 0 carry the sync lines (V = VSYNC level, H = HSYNC level, both active low) */
#define SYNC_L12       ((JES_TMDS_CTRL_00 << 10) | (JES_TMDS_CTRL_00 << 20))
#define SYNC_V0_H0     (JES_TMDS_CTRL_00 | SYNC_L12)
#define SYNC_V0_H1     (JES_TMDS_CTRL_01 | SYNC_L12)
#define SYNC_V1_H0     (JES_TMDS_CTRL_10 | SYNC_L12)
#define SYNC_V1_H1     (JES_TMDS_CTRL_11 | SYNC_L12)
#define VID_PREAMBLE   (JES_TMDS_CTRL_11 | (JES_TMDS_CTRL_01 << 10) | (JES_TMDS_CTRL_00 << 20))
#define VID_GUARD_BAND (JES_HDMI_GB_VID_L0 | (JES_HDMI_GB_VID_L1 << 10) | (JES_HDMI_GB_VID_L2 << 20))

/* The HSYNC pulse is cut in two: the first 12 clocks belong to the line before, the island comes after them */
#define HSYNC_HEAD     12u
#define HSYNC_REST     (JES_HDMI_H_SYNC - HSYNC_HEAD)
#define NEXT_LINE(h1, h0) JES_HSTX_RAW_REPEAT | JES_HDMI_H_FRONT, (h1), JES_HSTX_RAW_REPEAT | HSYNC_HEAD, (h0)

#define BLANK_CLOCKS   (JES_HDMI_H_BACK + JES_HDMI_H_ACTIVE) /* After the HSYNC pulse of a line without picture */
#define BLANK_PART     144u /* PIXELS and RIGHT of such a line */
#define INFO_LEAD      64u  /* Blanking in front of the packets in lines 0..2 */
#define INFO_LINES     3u
#define BORDER_WORDS   32u  /* 64 black pixels on each side of the 512 */
#define ACTIVE_HEAD    7u   /* Words of k_active_left in front of the border */

#define IN_SRAM __not_in_flash("jes_hdmi_lut")

/* Index: 0 = normal line, 1 = line inside the VSYNC pulse */
static const uint32_t IN_SRAM k_hsync_rest[2][2] = {
    { JES_HSTX_RAW_REPEAT | HSYNC_REST, SYNC_V1_H0 },
    { JES_HSTX_RAW_REPEAT | HSYNC_REST, SYNC_V0_H0 },
};
static const uint32_t IN_SRAM k_blank_left[2][2] = {
    { JES_HSTX_RAW_REPEAT | (BLANK_CLOCKS - 2u * BLANK_PART), SYNC_V1_H1 },
    { JES_HSTX_RAW_REPEAT | (BLANK_CLOCKS - 2u * BLANK_PART), SYNC_V0_H1 },
};
static const uint32_t IN_SRAM k_blank_mid[2][2] = {
    { JES_HSTX_RAW_REPEAT | BLANK_PART, SYNC_V1_H1 },
    { JES_HSTX_RAW_REPEAT | BLANK_PART, SYNC_V0_H1 },
};
/* [this line][next line] */
static const uint32_t IN_SRAM k_blank_right[2][2][6] = {
    { { JES_HSTX_RAW_REPEAT | BLANK_PART, SYNC_V1_H1, NEXT_LINE(SYNC_V1_H1, SYNC_V1_H0) },
      { JES_HSTX_RAW_REPEAT | BLANK_PART, SYNC_V1_H1, NEXT_LINE(SYNC_V0_H1, SYNC_V0_H0) } },
    { { JES_HSTX_RAW_REPEAT | BLANK_PART, SYNC_V0_H1, NEXT_LINE(SYNC_V1_H1, SYNC_V1_H0) },
      { JES_HSTX_RAW_REPEAT | BLANK_PART, SYNC_V0_H1, NEXT_LINE(SYNC_V0_H1, SYNC_V0_H0) } },
};

/* 38 clocks back porch + 8 video preamble + 2 guard band = 48, then 640 pixels that start with 64 black ones.
 * 4:3 has no border and uses only the first 7 words. */
static const uint32_t IN_SRAM k_active_left[ACTIVE_HEAD + BORDER_WORDS] = {
    JES_HSTX_RAW_REPEAT | (JES_HDMI_H_BACK - 10u), SYNC_V1_H1,
    JES_HSTX_RAW_REPEAT | 8u, VID_PREAMBLE,
    JES_HSTX_RAW_REPEAT | 2u, VID_GUARD_BAND,
    JES_HSTX_TMDS | JES_HDMI_H_ACTIVE,
    /* the rest is 0: black */
};
/* 64 black pixels, then the next line. 4:3 uses only the part after the border. */
static const uint32_t IN_SRAM k_active_right[BORDER_WORDS + 5u] = {
    [BORDER_WORDS] = JES_HSTX_NOP, NEXT_LINE(SYNC_V1_H1, SYNC_V1_H0)
};

/* Lines 0..2: audio clock, AVI and audio info packets, encoded once at the start */
static uint32_t g_info_left[INFO_LINES][2u + 1u + JES_HDMI_ISLAND_WORDS + 2u];

ALWAYS_INLINE bool in_vsync(uint32_t line) {
    return (line - JES_HDMI_V_FRONT) < JES_HDMI_V_SYNC;
}

ALWAYS_INLINE void set_seg(jes_hdmi_seg_t *s, const uint32_t *words, uint32_t count) {
    s->count = count;
    s->read_addr = (uintptr_t)words;
}

/* 256 -> 640 pixels: every 2 become 5 (3 + 2) */
ALWAYS_INLINE void stretch_row(uint32_t *dst, const uint16_t *src) {
    const uint16_t *end = src + JES_SCREEN_W;
    while (src != end) {
        uint32_t a = src[0], b = src[1], c = src[2], d = src[3];
        src += 4;
        dst[0] = a | (a << 16);
        dst[1] = a | (b << 16);
        dst[2] = b | (c << 16);
        dst[3] = c | (c << 16);
        dst[4] = d | (d << 16);
        dst += 5;
    }
}

/* Sound: 48000 samples in 31500 lines are 32/21 per line. Packets always hold two samples. No line inside the VSYNC pulse
 * gets one, and neither does a line that comes too early or finds no samples. */
ALWAYS_INLINE bool sound_packet(jes_hdmi_lines_t *l, uint32_t slot, bool vsync) {
    const uint32_t cost = JES_HDMI_ISLAND_SAMPLES * 21u;
    l->sound_due += 32u;
    if (vsync || l->sound_due < cost) return false;
    if (!jes_hdmi_audio_ring_pop_island(l->audio, &l->island[slot][1])) {
        /* Nothing to send. Owe only this one packet: sending all the missed ones later would empty the ring again. */
        l->sound_due = cost;
        return false;
    }
    l->sound_due -= cost;
    return true;
}

static void __not_in_flash_func(prepare_line)(jes_hdmi_lines_t *l) {
    const uint32_t  slot  = l->next_slot;
    const uint32_t  line  = l->next_line;
    const bool      vsync = in_vsync(line);
    jes_hdmi_seg_t *s     = &l->seg[slot * JES_HDMI_SEGS];

    if (sound_packet(l, slot, vsync)) {
        set_seg(&s[0], l->island[slot], WORDS(l->island[slot]));
    } else {
        set_seg(&s[0], k_hsync_rest[vsync], WORDS(k_hsync_rest[0]));
    }

    if (line == 0u) l->showing = l->show; /* The blank lines give the last ones of the old frame time to go out */
    if (line < JES_HDMI_V_BLANK) {
        if (line < INFO_LINES) set_seg(&s[1], g_info_left[line], WORDS(g_info_left[0]));
        else                   set_seg(&s[1], k_blank_left[vsync], WORDS(k_blank_left[0]));
        s[2].ctrl = l->dma.ctrl_words;
        set_seg(&s[2], k_blank_mid[vsync], WORDS(k_blank_mid[0]));
        set_seg(&s[3], k_blank_right[vsync][in_vsync(line + 1u)], WORDS(k_blank_right[0][0]));
    } else {
        const uint32_t  y   = line - JES_HDMI_V_BLANK;
        const uint32_t  row = y >> 1; /* Every row is shown on two lines */
        const uint16_t *src = &l->fb[((l->showing == JES_HDMI_BLACK) ? JES_SCREEN_H - 1u : row) * JES_SCREEN_W];
        const uint32_t *full = NULL;  /* 640 pixels, two in each word */
        if (l->showing == JES_HDMI_TERMINAL) {
            uint32_t *words = (uint32_t *)(void *)l->fb + slot * (JES_HDMI_H_ACTIVE / 2u);
            jes_term80_draw(l->terminal, y, words);
            full = words;
        } else {
            if ((y & 1u) == 0u) {
                l->row_is_wide = l->wide_4_3; /* Only between rows, so that both lines of a row look the same */
                if (l->row_is_wide) stretch_row(l->wide[row % JES_HDMI_WIDE_ROWS], src);
            }
            if (l->row_is_wide) full = l->wide[row % JES_HDMI_WIDE_ROWS];
        }
        if (full != NULL) {
            set_seg(&s[1], k_active_left, ACTIVE_HEAD);
            s[2].ctrl = l->dma.ctrl_words;
            set_seg(&s[2], full, JES_HDMI_H_ACTIVE / 2u);
            set_seg(&s[3], &k_active_right[BORDER_WORDS], WORDS(k_active_right) - BORDER_WORDS);
        } else {
            set_seg(&s[1], k_active_left, WORDS(k_active_left));
            s[2].ctrl      = l->dma.ctrl_pixels;
            s[2].count     = JES_SCREEN_W;
            s[2].read_addr = (uintptr_t)src;
            set_seg(&s[3], k_active_right, WORDS(k_active_right));
        }
    }

    l->next_slot = (slot + 1u) % JES_HDMI_SLOTS;
    if (line + 1u < JES_HDMI_V_TOTAL) {
        l->next_line = line + 1u;
    } else {
        l->next_line = 0u;
        l->frames++;
    }
}

/* The loader has read the block it points behind. That block is playing now, and its line may not be touched. */
ALWAYS_INLINE uint32_t playing_slot(const jes_hdmi_lines_t *l, uintptr_t loader_read_addr) {
    uint32_t loaded = (uint32_t)((loader_read_addr - l->list_start) / sizeof(jes_hdmi_seg_t));
    if (loaded == 0u || loaded > JES_HDMI_SLOTS * JES_HDMI_SEGS) return JES_HDMI_SLOTS - 1u; /* On its way back */
    return (loaded - 1u) / JES_HDMI_SEGS;
}

void __not_in_flash_func(jes_hdmi_lines_refill)(jes_hdmi_lines_t *l, uintptr_t loader_read_addr) {
    const uint32_t playing = playing_slot(l, loader_read_addr);
    while (l->next_slot != playing) {
        prepare_line(l);
    }
}

void jes_hdmi_lines_init(jes_hdmi_lines_t *l, const jes_hdmi_dma_t *dma,
                         uint16_t *fb, jes_hdmi_audio_ring_t *audio) {
    l->fb          = fb;
    l->audio       = audio;
    l->dma         = *dma;
    l->next_slot   = 0u;
    l->next_line   = 0u;
    l->sound_due   = 0u;
    l->row_is_wide = false;
    l->wide_4_3    = false;
    l->showing     = JES_HDMI_PICTURE;
    l->show        = JES_HDMI_PICTURE;
    l->terminal    = NULL;
    l->frames      = 0u;
    jes_hdmi_audio_tables_init();

    jes_hdmi_packet_t pkt;
    for (uint32_t i = 0; i < INFO_LINES; i++) {
        if (i == 0u)      jes_hdmi_build_acr_packet(&pkt, JES_HDMI_ACR_N, JES_HDMI_ACR_CTS);
        else if (i == 1u) jes_hdmi_build_avi_infoframe(&pkt, true);
        else              jes_hdmi_build_audio_infoframe(&pkt);
        uint32_t *w = g_info_left[i];
        w[0] = JES_HSTX_RAW_REPEAT | INFO_LEAD;
        w[1] = SYNC_V1_H1;
        w[2] = JES_HSTX_RAW | JES_HDMI_ISLAND_WORDS;
        jes_hdmi_encode_data_island(&pkt, true, true, &w[3]);
        w[3u + JES_HDMI_ISLAND_WORDS] = JES_HSTX_RAW_REPEAT |
                                        (BLANK_CLOCKS - INFO_LEAD - JES_HDMI_ISLAND_WORDS - 2u * BLANK_PART);
        w[4u + JES_HDMI_ISLAND_WORDS] = SYNC_V1_H1;
    }

    for (uint32_t slot = 0; slot < JES_HDMI_SLOTS; slot++) {
        l->island[slot][0] = JES_HSTX_RAW | JES_HDMI_ISLAND_WORDS;
        l->island[slot][1u + JES_HDMI_ISLAND_WORDS] = JES_HSTX_RAW_REPEAT | (HSYNC_REST - JES_HDMI_ISLAND_WORDS);
        l->island[slot][2u + JES_HDMI_ISLAND_WORDS] = SYNC_V1_H0;
        for (uint32_t i = 0; i < JES_HDMI_SEGS; i++) {
            jes_hdmi_seg_t *s = &l->seg[slot * JES_HDMI_SEGS + i];
            bool irq = (i == JES_HDMI_SEGS - 1u) && (slot % JES_HDMI_IRQ_LINES == JES_HDMI_IRQ_LINES - 1u);
            s->ctrl       = irq ? dma->ctrl_words_irq : dma->ctrl_words;
            s->write_addr = dma->fifo_addr;
        }
    }
    l->list_start = (uintptr_t)&l->seg[0];
    l->seg[JES_HDMI_SLOTS * JES_HDMI_SEGS] = (jes_hdmi_seg_t){
        .ctrl = dma->ctrl_restart, .write_addr = dma->restart_addr, .count = 1u, .read_addr = (uintptr_t)&l->list_start,
    };

    for (uint32_t i = 0; i < JES_HDMI_SLOTS; i++) {
        prepare_line(l);
    }
}
