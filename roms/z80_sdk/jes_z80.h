#ifndef JES_Z80_H
#define JES_Z80_H

#include <stdint.h>
#include <stdbool.h>

/* ============================================================================
 * JES-01 Native Z84C00 (4.00 MHz) Hardware SDK Header (SDCC -mz80)
 * ============================================================================ */

/* System & Gamepad Ports ($00-$0F -> $4100-$410F) */
__sfr __at(0x01) P_SYS_CTRL;
__sfr __at(0x08) P_PAD0_LO;
__sfr __at(0x09) P_PAD0_HI;
__sfr __at(0x0A) P_PAD1_LO;
__sfr __at(0x0B) P_PAD1_HI;

/* JPU Control & Dual-Layer Scroll Ports ($10-$1B -> $4110-$411B) */
__sfr __at(0x10) P_JPU_CTRL;
__sfr __at(0x14) P_BG0_SCR_XL;
__sfr __at(0x15) P_BG0_SCR_XH;
__sfr __at(0x16) P_BG0_SCR_YL;
__sfr __at(0x17) P_BG0_SCR_YH;
__sfr __at(0x18) P_BG1_SCR_XL;
__sfr __at(0x19) P_BG1_SCR_XH;
__sfr __at(0x1A) P_BG1_SCR_YL;
__sfr __at(0x1B) P_BG1_SCR_YH;

/* Hardware DMA Ports ($20-$26 -> $4120-$4126) */
__sfr __at(0x20) P_DMA_SRC_LO;
__sfr __at(0x21) P_DMA_SRC_HI;
__sfr __at(0x22) P_DMA_DST_LO;
__sfr __at(0x23) P_DMA_DST_HI;
__sfr __at(0x24) P_DMA_LEN_LO;
__sfr __at(0x25) P_DMA_LEN_HI;
__sfr __at(0x26) P_DMA_CMD;

/* JPU Direct VRAM & Palette Ports ($80-$84 -> $2008-$200C) */
__sfr __at(0x80) P_VADDR_LO;
__sfr __at(0x81) P_VADDR_HI;
__sfr __at(0x82) P_VDATA;
__sfr __at(0x83) P_PADDR;
__sfr __at(0x84) P_PDATA;

/* JAPU 6-Channel Stereo Wavetable Synth ($40-$6F -> $4140-$416F) */
__sfr __at(0x40) P_JAPU0_FLO; __sfr __at(0x41) P_JAPU0_FHI; __sfr __at(0x42) P_JAPU0_VOL; __sfr __at(0x43) P_JAPU0_CTL;
__sfr __at(0x48) P_JAPU1_FLO; __sfr __at(0x49) P_JAPU1_FHI; __sfr __at(0x4A) P_JAPU1_VOL; __sfr __at(0x4B) P_JAPU1_CTL;
__sfr __at(0x50) P_JAPU2_FLO; __sfr __at(0x51) P_JAPU2_FHI; __sfr __at(0x52) P_JAPU2_VOL; __sfr __at(0x53) P_JAPU2_CTL;
__sfr __at(0x58) P_JAPU3_FLO; __sfr __at(0x59) P_JAPU3_FHI; __sfr __at(0x5A) P_JAPU3_VOL; __sfr __at(0x5B) P_JAPU3_CTL;
__sfr __at(0x60) P_JAPU4_FLO; __sfr __at(0x61) P_JAPU4_FHI; __sfr __at(0x62) P_JAPU4_VOL; __sfr __at(0x63) P_JAPU4_CTL;
__sfr __at(0x68) P_JAPU5_FLO; __sfr __at(0x69) P_JAPU5_FHI; __sfr __at(0x6A) P_JAPU5_VOL; __sfr __at(0x6B) P_JAPU5_CTL;

/* 2A03 APU Ports ($A0-$B7 -> $4000-$4017) — ideal for punchy arcade LFSR noise SFX! */
__sfr __at(0xAC) P_NOISE_VOL;
__sfr __at(0xAE) P_NOISE_PER;
__sfr __at(0xAF) P_NOISE_LEN;
__sfr __at(0xB5) P_APU_EN;

/* Gamepad Bitmasks (PAD0_LO) */
#define BTN_A       0x01u
#define BTN_B       0x02u
#define BTN_SELECT  0x04u
#define BTN_START   0x08u
#define BTN_UP      0x10u
#define BTN_DOWN    0x20u
#define BTN_LEFT    0x40u
#define BTN_RIGHT   0x80u

/* JPU_CTRL Bits */
#define JPU_BG0_EN      0x01u
#define JPU_BG1_EN      0x02u
#define JPU_SPR_EN      0x04u
#define JPU_SPR_BANK_HI 0x08u

/* Sprite Attribute Bits (OAM byte 2) */
#define SPR_PAL(p)      ((uint8_t)((p) & 0x07u))
#define SPR_TILE_HI     0x08u
#define SPR_16X16       0x10u
#define SPR_BEHIND      0x20u
#define SPR_HFLIP       0x40u
#define SPR_VFLIP       0x80u

/* Tilemap High-Byte Attribute Bits */
#define BG_PAL(p)       ((uint8_t)(((p) & 0x07u) << 2))
#define BG_HI_PRIO      0x20u
#define BG_HFLIP        0x40u
#define BG_VFLIP        0x80u

/* Shadow OAM pinned at $C000-$C1FF (128 hardware sprites x 4 bytes) */
#define OAM_BUF ((volatile uint8_t *)0xC000u)

extern volatile uint8_t jes_vblank_count;
extern volatile uint8_t jes_oam_dirty;

static inline void jes_wait_vblank(void) {
    uint8_t cur = jes_vblank_count;
    while (jes_vblank_count == cur) {
        __asm__("halt");
    }
}

static inline void jes_oam_commit(void) {
    jes_oam_dirty = 1;
}

static inline void jes_spr_clear_all(void) {
    volatile uint8_t *p = OAM_BUF;
    for (uint8_t i = 0; i < 128; i++) {
        *p = 0xF8u;
        p += 4;
    }
}

static inline void jes_spr_set(uint8_t idx, uint8_t x, uint8_t y, uint8_t tile, uint8_t attr) {
    volatile uint8_t *p = OAM_BUF + ((uint16_t)idx << 2);
    p[0] = y;
    p[1] = tile;
    p[2] = attr;
    p[3] = x;
}

static inline void jes_spr_hide(uint8_t idx) {
    OAM_BUF[(uint16_t)idx << 2] = 0xF8u;
}

static inline void jes_dma_palette(const uint8_t *pal_512b) {
    uint16_t src = (uint16_t)pal_512b;
    P_DMA_SRC_LO = (uint8_t)(src & 0xFFu);
    P_DMA_SRC_HI = (uint8_t)(src >> 8);
    P_DMA_DST_LO = 0;
    P_DMA_DST_HI = 0;
    P_DMA_LEN_LO = 0x00u;
    P_DMA_LEN_HI = 0x02u; /* 512 bytes = 256 x 16-bit $0RGB entries */
    P_DMA_CMD    = 0x02u; /* Target 2: Palette RAM */
}

static inline void jes_vram_addr(uint16_t addr) {
    P_VADDR_LO = (uint8_t)(addr & 0xFFu);
    P_VADDR_HI = (uint8_t)(addr >> 8);
}

static inline void jes_bg_set_tile(uint16_t map_base, uint8_t tx, uint8_t ty, uint16_t tile, uint8_t attr_hi) {
    uint16_t addr = map_base + ((((uint16_t)ty << 6) + (uint16_t)tx) << 1);
    P_VADDR_LO = (uint8_t)(addr & 0xFFu);
    P_VADDR_HI = (uint8_t)(addr >> 8);
    P_VDATA = (uint8_t)(tile & 0xFFu);
    P_VDATA = (uint8_t)(attr_hi | ((tile >> 8) & 0x03u));
}

static inline void jes_bg_clear(uint16_t map_base, uint8_t tile_lo, uint8_t attr_hi) {
    jes_vram_addr(map_base);
    for (uint16_t i = 0; i < 4096u; i++) {
        P_VDATA = tile_lo;
        P_VDATA = attr_hi;
    }
}

static inline void jes_bg_print(uint16_t map_base, uint8_t tx, uint8_t ty, const char *s, uint8_t attr_hi) {
    uint16_t addr = map_base + ((((uint16_t)ty << 6) + (uint16_t)tx) << 1);
    P_VADDR_LO = (uint8_t)(addr & 0xFFu);
    P_VADDR_HI = (uint8_t)(addr >> 8);
    while (*s) {
        uint8_t ch = (uint8_t)*s++;
        P_VDATA = (uint8_t)((ch >= 32u ? ch - 32u : 0u) & 0x3Fu);
        P_VDATA = attr_hi;
    }
}

static inline void jes_bg_print_u16(uint16_t map_base, uint8_t tx, uint8_t ty, uint16_t val, uint8_t digits, uint8_t attr_hi) {
    char buf[6];
    buf[digits] = '\0';
    for (int8_t i = (int8_t)digits - 1; i >= 0; i--) {
        buf[i] = (char)('0' + (val % 10u));
        val /= 10u;
    }
    jes_bg_print(map_base, tx, ty, buf, attr_hi);
}

static inline void jes_bg0_scroll(uint16_t sx, uint16_t sy) {
    P_BG0_SCR_XL = (uint8_t)(sx & 0xFFu);
    P_BG0_SCR_XH = (uint8_t)((sx >> 8) & 1u);
    P_BG0_SCR_YL = (uint8_t)(sy & 0xFFu);
    P_BG0_SCR_YH = (uint8_t)((sy >> 8) & 1u);
}

static inline void jes_bg1_scroll(uint16_t sx, uint16_t sy) {
    P_BG1_SCR_XL = (uint8_t)(sx & 0xFFu);
    P_BG1_SCR_XH = (uint8_t)((sx >> 8) & 1u);
    P_BG1_SCR_YL = (uint8_t)(sy & 0xFFu);
    P_BG1_SCR_YH = (uint8_t)((sy >> 8) & 1u);
}

/* Audio Helpers: JAPU stereo wavetable channels 0..5 + 2A03 LFSR Noise */
static inline void jes_japu_play(uint8_t ch, uint16_t inc, uint8_t vol_lr, uint8_t wave) {
    uint8_t ctl = (uint8_t)(0xC0u | (wave & 0x0Fu)); /* play + loop + preset wave */
    switch (ch) {
        case 0: P_JAPU0_FLO = (uint8_t)inc; P_JAPU0_FHI = (uint8_t)(inc >> 8); P_JAPU0_VOL = vol_lr; P_JAPU0_CTL = ctl; break;
        case 1: P_JAPU1_FLO = (uint8_t)inc; P_JAPU1_FHI = (uint8_t)(inc >> 8); P_JAPU1_VOL = vol_lr; P_JAPU1_CTL = ctl; break;
        case 2: P_JAPU2_FLO = (uint8_t)inc; P_JAPU2_FHI = (uint8_t)(inc >> 8); P_JAPU2_VOL = vol_lr; P_JAPU2_CTL = ctl; break;
        case 3: P_JAPU3_FLO = (uint8_t)inc; P_JAPU3_FHI = (uint8_t)(inc >> 8); P_JAPU3_VOL = vol_lr; P_JAPU3_CTL = ctl; break;
        case 4: P_JAPU4_FLO = (uint8_t)inc; P_JAPU4_FHI = (uint8_t)(inc >> 8); P_JAPU4_VOL = vol_lr; P_JAPU4_CTL = ctl; break;
        case 5: P_JAPU5_FLO = (uint8_t)inc; P_JAPU5_FHI = (uint8_t)(inc >> 8); P_JAPU5_VOL = vol_lr; P_JAPU5_CTL = ctl; break;
        default: break;
    }
}

static inline void jes_japu_stop(uint8_t ch) {
    switch (ch) {
        case 0: P_JAPU0_CTL = 0; break;
        case 1: P_JAPU1_CTL = 0; break;
        case 2: P_JAPU2_CTL = 0; break;
        case 3: P_JAPU3_CTL = 0; break;
        case 4: P_JAPU4_CTL = 0; break;
        case 5: P_JAPU5_CTL = 0; break;
        default: break;
    }
}

static inline void jes_audio_silence_all(void) {
    P_JAPU0_CTL = 0; P_JAPU1_CTL = 0; P_JAPU2_CTL = 0;
    P_JAPU3_CTL = 0; P_JAPU4_CTL = 0; P_JAPU5_CTL = 0;
    P_APU_EN = 0x08u; /* Enable 2A03 Noise channel for crisp explosions & snares */
    P_NOISE_VOL = 0x10u;
}

/* Trigger 2A03 hardware LFSR noise burst (vol: 0..15, period: 0..15 + 0x80 metallic, len_idx: 0..31) */
static inline void jes_noise_sfx(uint8_t vol, uint8_t period, uint8_t len_idx) {
    P_APU_EN = 0x08u;
    P_NOISE_VOL = (uint8_t)(vol & 0x0Fu); /* envelope decay enabled! */
    P_NOISE_PER = period;
    P_NOISE_LEN = (uint8_t)((len_idx & 0x1Fu) << 3);
}

/* Fast 8-bit Galois LFSR PRNG */
static uint8_t jes_rng_state = 0xA5u;
static inline uint8_t jes_rand(void) {
    uint8_t x = jes_rng_state;
    uint8_t lsb = x & 1u;
    x >>= 1;
    if (lsb) x ^= 0xB8u;
    jes_rng_state = x ? x : 0x5Du;
    return jes_rng_state;
}

/* Standard chromatic JAPU phase increments (inc = freq * 65536 / 48000)
 * Index 0 = rest, 1..36 = C3..B5 */
static const uint16_t JES_NOTES[37] = {
    0,
    /* C3..B3 */ 179, 189, 200, 212, 225, 238, 253, 268, 283, 300, 318, 337,
    /* C4..B4 */ 357, 378, 401, 425, 450, 477, 505, 535, 567, 601, 636, 674,
    /* C5..B5 */ 714, 757, 802, 850, 900, 954, 1010, 1070, 1134, 1201, 1273, 1349
};

#endif /* JES_Z80_H */
