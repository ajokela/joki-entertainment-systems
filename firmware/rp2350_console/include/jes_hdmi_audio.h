#ifndef JES_HDMI_AUDIO_H
#define JES_HDMI_AUDIO_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * JES Phase 0 — Portable CEA-861 / HDMI 1.4b Data Island & 48 kHz L-PCM Encoder
 *
 * Produces 30-bit TMDS triplet streams (Lane 0 | Lane 1 << 10 | Lane 2 << 20)
 * suitable for direct RP2350B HSTX raw FIFO output at 640x480p60 (25.200 MHz
 * pixel clock, 126.000 MHz HSTX DDR shift clock).
 *
 * Exact Audio Clock Regeneration (HDMI 1.4b Table 7-1):
 *   Pixel Clock = 25.200 MHz, fs = 48.000 kHz -> N = 6144, CTS = 25200
 *   128 * fs = 6,144,000 Hz = (25,200,000 * 6144) / 25200 (0 ppm drift!)
 */

#define JES_HDMI_ACR_N          6144u
#define JES_HDMI_ACR_CTS        25200u
#define JES_HDMI_AUDIO_RING_LEN 2048u /* Stereo frames (power of 2, ~42.6 ms @ 48 kHz) */
#define JES_HDMI_ISLAND_WORDS   44u   /* One Data Island with one packet, in pixel clocks and in HSTX words */
#define JES_HDMI_ISLAND_SAMPLES 2u    /* Stereo samples in each sound packet */

/* 10-bit TMDS control symbols */
#define JES_TMDS_CTRL_00        0x354u
#define JES_TMDS_CTRL_01        0x0ABu
#define JES_TMDS_CTRL_10        0x154u
#define JES_TMDS_CTRL_11        0x2ABu

/* Video & Data Island Guard Band symbols */
#define JES_HDMI_GB_VID_L0      0x2CCu
#define JES_HDMI_GB_VID_L1      0x133u
#define JES_HDMI_GB_VID_L2      0x2CCu
#define JES_HDMI_GB_DI_L12      0x133u

typedef struct {
    uint8_t header[4];       /* HB0..HB2 + BCH(32,24) ECC in header[3] */
    uint8_t subpacket[4][8]; /* SB0..SB6 + BCH(64,56) ECC in [7] */
} jes_hdmi_packet_t;

typedef struct {
    int16_t           samples[JES_HDMI_AUDIO_RING_LEN * 2u]; /* Interleaved L, R */
    volatile uint32_t wr_idx;
    volatile uint32_t rd_idx;
    uint8_t           iec_frame_cnt; /* 0..191 IEC-60958 192-frame block counter */
} jes_hdmi_audio_ring_t;

/* Low-level HDMI 1.4b primitives (unit-tested on host) */
uint8_t  jes_hdmi_bch_ecc(const uint8_t *data, size_t len);
uint16_t jes_hdmi_terc4(uint8_t nibble);
void     jes_hdmi_packet_finalize_bch(jes_hdmi_packet_t *pkt);

/* Standard HDMI 1.4b / CEA-861 packet builders */
void jes_hdmi_build_acr_packet(jes_hdmi_packet_t *pkt, uint32_t n, uint32_t cts);
void jes_hdmi_build_avi_infoframe(jes_hdmi_packet_t *pkt, bool aspect_4_3);
void jes_hdmi_build_audio_infoframe(jes_hdmi_packet_t *pkt);
void jes_hdmi_build_audio_sample_packet(jes_hdmi_packet_t *pkt,
                                        const int16_t *stereo_lr,
                                        uint8_t num_samples, /* 1..4 */
                                        uint8_t *iec_frame_cnt);

/*
 * Encode a complete 1-packet Data Island sequence (44 TMDS triplets):
 *   8 clocks Data Island Preamble (CTL0=1, CTL1=0, CTL2=1, CTL3=0)
 *   2 clocks Leading Guard Band
 *  32 clocks TERC4 Packet body
 *   2 clocks Trailing Guard Band
 * Returns 44.
 */
size_t jes_hdmi_encode_data_island(const jes_hdmi_packet_t *pkt,
                                   bool hsync_high,
                                   bool vsync_high,
                                   uint32_t out_triplets[44]);

/* Lock-free SPSC stereo audio ringbuffer (Core 0 producer -> Core 1 HSTX ISR consumer) */
void     jes_hdmi_audio_ring_init(jes_hdmi_audio_ring_t *r);
uint32_t jes_hdmi_audio_ring_level(const jes_hdmi_audio_ring_t *r);
uint32_t jes_hdmi_audio_ring_push(jes_hdmi_audio_ring_t *r, const int16_t *stereo_lr, uint32_t frames);
uint32_t jes_hdmi_audio_ring_pop(jes_hdmi_audio_ring_t *r, int16_t *stereo_lr, uint32_t max_frames);

/*
 * The fast way for the HDMI interrupt: take two stereo samples from the ring and write the finished Data Island. Gives
 * the same 44 words as jes_hdmi_build_audio_sample_packet() + jes_hdmi_encode_data_island(HSYNC=0, VSYNC=1), with tables
 * instead of bit loops. Returns false and writes nothing when fewer than two samples are there.
 */
void jes_hdmi_audio_tables_init(void);
bool jes_hdmi_audio_ring_pop_island(jes_hdmi_audio_ring_t *r, uint32_t out[JES_HDMI_ISLAND_WORDS]);

#ifdef __cplusplus
}
#endif

#endif /* JES_HDMI_AUDIO_H */
