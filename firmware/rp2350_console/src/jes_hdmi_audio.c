#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("no-tree-loop-distribute-patterns")
#endif

#include "jes_hdmi_audio.h"

#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#include "pico.h"
#endif

#ifndef __not_in_flash_func
#define __not_in_flash_func(fn) fn
#endif

#ifndef __not_in_flash
#define __not_in_flash(grp)
#endif

static inline void hdmi_zero_pkt(jes_hdmi_packet_t *pkt) {
    uint8_t *p = (uint8_t *)pkt;
    for (size_t i = 0; i < sizeof(*pkt); i++) {
        p[i] = 0u;
    }
}

/*
 * HDMI 1.4b Table 5-4: 4-bit to 10-bit TERC4 symbol mapping (all DC-balanced 5/5).
 * Placed in SRAM (__not_in_flash) so DMA_IRQ_0 never touches XIP Flash!
 */
static const uint16_t __not_in_flash("jes_hdmi_lut") k_terc4[16] = {
    0x29Cu, /* 0x0: 1010011100 */
    0x263u, /* 0x1: 1001100011 */
    0x2E4u, /* 0x2: 1011100100 */
    0x2E2u, /* 0x3: 1011100010 */
    0x171u, /* 0x4: 0101110001 */
    0x11Eu, /* 0x5: 0100011110 */
    0x18Eu, /* 0x6: 0110001110 */
    0x13Cu, /* 0x7: 0100111100 */
    0x2CCu, /* 0x8: 1011001100 */
    0x139u, /* 0x9: 0100111001 */
    0x19Cu, /* 0xA: 0110011100 */
    0x2C6u, /* 0xB: 1011000110 */
    0x28Eu, /* 0xC: 1010001110 */
    0x271u, /* 0xD: 1001110001 */
    0x163u, /* 0xE: 0101100011 */
    0x2C3u, /* 0xF: 1011000011 */
};

static const uint8_t __not_in_flash("jes_hdmi_lut") k_iec_cs[5] = {
    0x04u, 0x00u, 0x00u, 0x02u, 0x02u
};

static const uint16_t __not_in_flash("jes_hdmi_lut") k_ctrl_sync[4] = {
    JES_TMDS_CTRL_00, JES_TMDS_CTRL_01, JES_TMDS_CTRL_10, JES_TMDS_CTRL_11
};

/*
 * HDMI 1.4b Section 5.2.3.4 BCH ECC: G(x) = 1 + x^6 + x^7 + x^8 (LSB-first LFSR, tap 0x83).
 */
uint8_t __not_in_flash_func(jes_hdmi_bch_ecc)(const uint8_t *data, size_t len) {
    uint8_t ecc = 0u;
    for (size_t i = 0; i < len; i++) {
        uint8_t byte = data[i];
        for (int b = 0; b < 8; b++) {
            uint8_t fb = (uint8_t)((ecc ^ byte) & 1u);
            ecc >>= 1;
            if (fb) ecc ^= 0x83u;
            byte >>= 1;
        }
    }
    return ecc;
}

uint16_t __not_in_flash_func(jes_hdmi_terc4)(uint8_t nibble) {
    return k_terc4[nibble & 0x0Fu];
}

void __not_in_flash_func(jes_hdmi_packet_finalize_bch)(jes_hdmi_packet_t *pkt) {
    pkt->header[3] = jes_hdmi_bch_ecc(pkt->header, 3u);
    for (int s = 0; s < 4; s++) {
        pkt->subpacket[s][7] = jes_hdmi_bch_ecc(pkt->subpacket[s], 7u);
    }
}

static inline uint8_t even_parity24(uint32_t v) {
    v ^= v >> 16;
    v ^= v >> 8;
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return (uint8_t)(v & 1u);
}

/*
 * Audio Clock Regeneration Packet (Packet Type 0x01, HDMI 1.4b Section 5.3.3).
 * Identical CTS/N placed in all 4 subpackets per spec.
 */
void __not_in_flash_func(jes_hdmi_build_acr_packet)(jes_hdmi_packet_t *pkt, uint32_t n, uint32_t cts) {
    hdmi_zero_pkt(pkt);
    pkt->header[0] = 0x01u; /* Audio Clock Regeneration */
    pkt->header[1] = 0x00u;
    pkt->header[2] = 0x00u;

    for (int s = 0; s < 4; s++) {
        pkt->subpacket[s][0] = 0x00u;
        pkt->subpacket[s][1] = (uint8_t)((cts >> 16) & 0x0Fu);
        pkt->subpacket[s][2] = (uint8_t)((cts >> 8) & 0xFFu);
        pkt->subpacket[s][3] = (uint8_t)(cts & 0xFFu);
        pkt->subpacket[s][4] = (uint8_t)((n >> 16) & 0x0Fu);
        pkt->subpacket[s][5] = (uint8_t)((n >> 8) & 0xFFu);
        pkt->subpacket[s][6] = (uint8_t)(n & 0xFFu);
    }
    jes_hdmi_packet_finalize_bch(pkt);
}

static void __not_in_flash_func(infoframe_fill_checksum)(jes_hdmi_packet_t *pkt) {
    uint32_t sum = pkt->header[0] + pkt->header[1] + pkt->header[2];
    uint8_t payload_len = pkt->header[2]; /* Number of PB bytes following checksum PB0 */
    uint8_t total = (uint8_t)(payload_len + 1u);
    pkt->subpacket[0][0] = 0u;
    for (uint8_t idx = 1; idx < total; idx++) {
        uint8_t sp = idx / 7u;
        uint8_t bi = idx % 7u;
        if (sp < 4u) sum += pkt->subpacket[sp][bi];
    }
    pkt->subpacket[0][0] = (uint8_t)((256u - (sum & 0xFFu)) & 0xFFu);
}

/*
 * AVI InfoFrame (Type 0x82, Version 2, Length 13 — CEA-861-D Section 6.4).
 * Declares 640x480p60 (VIC=1), RGB Full Range, 4:3 picture aspect, Game content type.
 */
void __not_in_flash_func(jes_hdmi_build_avi_infoframe)(jes_hdmi_packet_t *pkt, bool aspect_4_3) {
    hdmi_zero_pkt(pkt);
    pkt->header[0] = 0x82u; /* AVI InfoFrame */
    pkt->header[1] = 0x02u; /* Version 2 */
    pkt->header[2] = 0x0Du; /* Length = 13 bytes */

    /* PB1 (subpacket[0][1]): Y=00 (RGB), A0=1 (Active Format valid), B=00, S=00 */
    pkt->subpacket[0][1] = 0x10u;
    /* PB2 (subpacket[0][2]): C=00, M=01 (4:3), R=1000 (Same as picture aspect) */
    pkt->subpacket[0][2] = aspect_4_3 ? 0x18u : 0x18u;
    /* PB3 (subpacket[0][3]): ITC=1 (IT content), EC=000, Q=10 (Full Range RGB 0..255), SC=00 */
    pkt->subpacket[0][3] = 0x88u;
    /* PB4 (subpacket[0][4]): VIC=1 (640x480p @ 59.94/60 Hz) */
    pkt->subpacket[0][4] = 0x01u;
    /* PB5 (subpacket[0][5]): CN=11 (Game content type), PR=0000 (no pixel repetition) */
    pkt->subpacket[0][5] = 0x30u;

    infoframe_fill_checksum(pkt);
    jes_hdmi_packet_finalize_bch(pkt);
}

/*
 * Audio InfoFrame (Type 0x84, Version 1, Length 10 — CEA-861-D Section 6.6).
 * Declares 2-channel 48 kHz 16-bit L-PCM stereo.
 */
void __not_in_flash_func(jes_hdmi_build_audio_infoframe)(jes_hdmi_packet_t *pkt) {
    hdmi_zero_pkt(pkt);
    pkt->header[0] = 0x84u; /* Audio InfoFrame */
    pkt->header[1] = 0x01u; /* Version 1 */
    pkt->header[2] = 0x0Au; /* Length = 10 bytes */

    /* PB1 (subpacket[0][1]): CT=0001 (PCM) << 4 | CC=001 (2 channels) -> 0x11 */
    pkt->subpacket[0][1] = 0x11u;
    /* PB2 (subpacket[0][2]): SF=011 (48 kHz) << 2 | SS=01 (16-bit) -> 0x0D */
    pkt->subpacket[0][2] = 0x0Du;
    /* PB4 (subpacket[0][4]): CA=0x00 (FL / FR stereo speakers) */
    pkt->subpacket[0][4] = 0x00u;

    infoframe_fill_checksum(pkt);
    jes_hdmi_packet_finalize_bch(pkt);
}

/*
 * IEC-60958-3 Consumer Channel Status bit for 48 kHz 16-bit 2-channel L-PCM.
 *   Byte 0 = 0x04 (Consumer, L-PCM, Copy permitted, No pre-emphasis)
 *   Byte 3 = 0x02 (48 kHz sample rate: bits 27:24 = 0010)
 *   Byte 4 = 0x02 (16-bit word length: bits 35:32 = 0010)
 */
static inline uint8_t iec60958_channel_status_bit(uint8_t frame_idx) {
    uint8_t byte_idx = frame_idx >> 3;
    if (byte_idx >= sizeof(k_iec_cs)) return 0u;
    return (uint8_t)((k_iec_cs[byte_idx] >> (frame_idx & 7u)) & 1u);
}

/*
 * Audio Sample Packet (Type 0x02, Layout 0 = 2ch, HDMI 1.4b Section 5.3.4).
 * Packs 1..4 stereo 16-bit PCM frames into subpackets 0..3.
 */
void __not_in_flash_func(jes_hdmi_build_audio_sample_packet)(jes_hdmi_packet_t *pkt,
                                                             const int16_t *stereo_lr,
                                                             uint8_t num_samples,
                                                             uint8_t *iec_frame_cnt) {
    hdmi_zero_pkt(pkt);
    if (num_samples == 0u) num_samples = 1u;
    if (num_samples > 4u)  num_samples = 4u;

    pkt->header[0] = 0x02u; /* Audio Sample Packet */
    pkt->header[1] = (uint8_t)((1u << num_samples) - 1u); /* sample_present bits [3:0], layout=0 */
    pkt->header[2] = 0x00u; /* B.0..B.3 set below when iec_frame_cnt == 0 */

    uint8_t fcnt = iec_frame_cnt ? *iec_frame_cnt : 0u;

    for (uint8_t s = 0; s < num_samples; s++) {
        /* 16-bit signed PCM left-aligned into 24-bit IEC-60958 audio sample word */
        uint32_t l24 = ((uint32_t)(uint16_t)stereo_lr[s * 2u + 0u]) << 8;
        uint32_t r24 = ((uint32_t)(uint16_t)stereo_lr[s * 2u + 1u]) << 8;

        uint8_t c_bit = iec60958_channel_status_bit(fcnt);
        if (fcnt == 0u) {
            pkt->header[2] |= (uint8_t)(1u << (4u + s)); /* B.s = start of 192-frame IEC block */
        }
        fcnt++;
        if (fcnt >= 192u) fcnt = 0u;

        /* Valid=0 (valid audio), User=0, ChannelStatus=c_bit, Parity=even(sample24 ^ V ^ U ^ C) */
        uint8_t pl = (uint8_t)(even_parity24(l24) ^ c_bit);
        uint8_t pr = (uint8_t)(even_parity24(r24) ^ c_bit);

        pkt->subpacket[s][0] = (uint8_t)(l24 & 0xFFu);
        pkt->subpacket[s][1] = (uint8_t)((l24 >> 8) & 0xFFu);
        pkt->subpacket[s][2] = (uint8_t)((l24 >> 16) & 0xFFu);
        pkt->subpacket[s][3] = (uint8_t)(r24 & 0xFFu);
        pkt->subpacket[s][4] = (uint8_t)((r24 >> 8) & 0xFFu);
        pkt->subpacket[s][5] = (uint8_t)((r24 >> 16) & 0xFFu);
        pkt->subpacket[s][6] = (uint8_t)((c_bit << 2) | (pl << 3) | (c_bit << 6) | (pr << 7));
    }

    if (iec_frame_cnt) *iec_frame_cnt = fcnt;
    jes_hdmi_packet_finalize_bch(pkt);
}

static inline uint32_t pack_tmds_triplet(uint16_t l0, uint16_t l1, uint16_t l2) {
    return ((uint32_t)l0) | (((uint32_t)l1) << 10) | (((uint32_t)l2) << 20);
}

static inline uint16_t ctrl_sync_symbol(bool hsync_high, bool vsync_high) {
    return k_ctrl_sync[(vsync_high ? 2u : 0u) | (hsync_high ? 1u : 0u)];
}

/*
 * Encode 1 Data Island packet into 44 30-bit TMDS triplets:
 *   [0..7]   8x Data Island Preamble (CTL0=1, CTL1=0, CTL2=1, CTL3=0)
 *   [8..9]   2x Data Island Leading Guard Band
 *   [10..41] 32x TERC4 Data Island Packet
 *   [42..43] 2x Data Island Trailing Guard Band
 */
size_t __not_in_flash_func(jes_hdmi_encode_data_island)(const jes_hdmi_packet_t *pkt,
                                                        bool hsync_high,
                                                        bool vsync_high,
                                                        uint32_t out_triplets[44]) {
    uint8_t hv = (uint8_t)((vsync_high ? 2u : 0u) | (hsync_high ? 1u : 0u));

    /* 1. Data Island Preamble (8 clocks): L0=sync, L1=CTRL_01, L2=CTRL_01 */
    uint32_t preamble = pack_tmds_triplet(ctrl_sync_symbol(hsync_high, vsync_high),
                                          JES_TMDS_CTRL_01,
                                          JES_TMDS_CTRL_01);
    for (int i = 0; i < 8; i++) out_triplets[i] = preamble;

    /* 2. Leading Guard Band (2 clocks): L0=TERC4(0xC | hv), L1=0x133, L2=0x133 */
    uint32_t gb = pack_tmds_triplet(k_terc4[0x0Cu | hv], JES_HDMI_GB_DI_L12, JES_HDMI_GB_DI_L12);
    out_triplets[8] = gb;
    out_triplets[9] = gb;

    /* 3. Packet body (32 clocks) */
    for (int i = 0; i < 32; i++) {
        uint8_t hbit = (uint8_t)((pkt->header[i >> 3] >> (i & 7)) & 1u);
        uint8_t d0 = (uint8_t)(hv | (hbit << 2) | (i == 0 ? 0u : 8u));

        int bit_even = i * 2;
        int bit_odd  = i * 2 + 1;
        int byte_idx = bit_even >> 3;
        int sh_even  = bit_even & 7;
        int sh_odd   = bit_odd & 7;

        uint8_t d1 = 0u;
        uint8_t d2 = 0u;
        for (int s = 0; s < 4; s++) {
            uint8_t b = pkt->subpacket[s][byte_idx];
            d1 |= (uint8_t)(((b >> sh_even) & 1u) << s);
            d2 |= (uint8_t)(((b >> sh_odd)  & 1u) << s);
        }

        out_triplets[10 + i] = pack_tmds_triplet(k_terc4[d0], k_terc4[d1], k_terc4[d2]);
    }

    /* 4. Trailing Guard Band (2 clocks) */
    out_triplets[42] = gb;
    out_triplets[43] = gb;

    return 44u;
}

/* --- Lock-free SPSC Stereo Audio Ringbuffer --- */

void __not_in_flash_func(jes_hdmi_audio_ring_init)(jes_hdmi_audio_ring_t *r) {
    uint8_t *p = (uint8_t *)r;
    for (size_t i = 0; i < sizeof(*r); i++) {
        p[i] = 0u;
    }
}

uint32_t __not_in_flash_func(jes_hdmi_audio_ring_level)(const jes_hdmi_audio_ring_t *r) {
    return r->wr_idx - r->rd_idx;
}

uint32_t __not_in_flash_func(jes_hdmi_audio_ring_push)(jes_hdmi_audio_ring_t *r, const int16_t *stereo_lr, uint32_t frames) {
    uint32_t wr = r->wr_idx;
    uint32_t rd = r->rd_idx;
    uint32_t free_slots = JES_HDMI_AUDIO_RING_LEN - (wr - rd);
    if (frames > free_slots) frames = free_slots;
    for (uint32_t i = 0; i < frames; i++) {
        uint32_t slot = (wr + i) & (JES_HDMI_AUDIO_RING_LEN - 1u);
        r->samples[slot * 2u + 0u] = stereo_lr[i * 2u + 0u];
        r->samples[slot * 2u + 1u] = stereo_lr[i * 2u + 1u];
    }
    __asm__ volatile ("" ::: "memory");
    r->wr_idx = wr + frames;
    return frames;
}

uint32_t __not_in_flash_func(jes_hdmi_audio_ring_pop)(jes_hdmi_audio_ring_t *r, int16_t *stereo_lr, uint32_t max_frames) {
    uint32_t wr = r->wr_idx;
    uint32_t rd = r->rd_idx;
    uint32_t avail = wr - rd;
    if (max_frames > avail) max_frames = avail;
    for (uint32_t i = 0; i < max_frames; i++) {
        uint32_t slot = (rd + i) & (JES_HDMI_AUDIO_RING_LEN - 1u);
        stereo_lr[i * 2u + 0u] = r->samples[slot * 2u + 0u];
        stereo_lr[i * 2u + 1u] = r->samples[slot * 2u + 1u];
    }
    __asm__ volatile ("" ::: "memory");
    r->rd_idx = rd + max_frames;
    return max_frames;
}
