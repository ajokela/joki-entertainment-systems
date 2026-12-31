#ifndef JES_HDMI_LINES_H
#define JES_HDMI_LINES_H

#include "jes_hdmi_audio.h"
#include "jes_chipset.h"
#include "jes_term80.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * JES-01: the DMA list behind the 640x480p60 HDMI picture and its 48 kHz sound (no Pico SDK in here, tested on the host)
 *
 * The picture must not depend on how fast an interrupt is, because one HDMI line lasts only 31.75 us (4571 clocks). So
 * the DMA plays a ring of 32 lines on its own, and the CPU only has to stay less than 32 lines (1 ms) ahead of it.
 *
 * Each line is four segments, and each segment is one DMA control block:
 *   DATA_ISLAND  the rest of the HSYNC pulse, with a sound packet in it or without
 *   LEFT         back porch, video preamble, guard band, left border (or blanking)
 *   PIXELS       straight from the frame buffer as 16-bit transfers. The bus copies a 16-bit write into both halves of
 *                the 32-bit HSTX word, and each half is one pixel: that doubles the pixels without the CPU.
 *                In 4:3 mode they come from a line stretched 5:2 beforehand, as 32-bit transfers.
 *   RIGHT        right border, then the front porch and the start of the HSYNC pulse of the NEXT line
 * A change of segment takes the DMA a few clocks. Every segment ends with output that lasts much longer than that.
 *
 * A terminal with 80 columns needs 640x480 pixels, and there is no room for so many. Its lines are drawn one by one when they
 * are prepared, into the place where the frame buffer is: 32 lines need a third of it.
 */

#define JES_HDMI_H_ACTIVE      640u
#define JES_HDMI_H_FRONT       16u
#define JES_HDMI_H_SYNC        96u
#define JES_HDMI_H_BACK        48u
#define JES_HDMI_V_FRONT       10u
#define JES_HDMI_V_SYNC        2u
#define JES_HDMI_V_BACK        33u
#define JES_HDMI_V_ACTIVE      480u
#define JES_HDMI_V_BLANK       (JES_HDMI_V_FRONT + JES_HDMI_V_SYNC + JES_HDMI_V_BACK)
#define JES_HDMI_V_TOTAL       (JES_HDMI_V_BLANK + JES_HDMI_V_ACTIVE)

/* HSTX command words */
#define JES_HSTX_RAW           (0x0u << 12)
#define JES_HSTX_RAW_REPEAT    (0x1u << 12)
#define JES_HSTX_TMDS          (0x2u << 12)
#define JES_HSTX_NOP           (0xFu << 12)

#define JES_HDMI_SLOTS         32u /* Lines in the ring */
#define JES_HDMI_SEGS          4u
#define JES_HDMI_WIDE_ROWS     (JES_HDMI_SLOTS / 2u + 1u) /* 32 lines touch at most 17 rows of the frame buffer */
#define JES_HDMI_IRQ_LINES     4u  /* One interrupt every 4 lines */

/* What a frame shows */
typedef enum {
    JES_HDMI_PICTURE,  /* The frame buffer */
    JES_HDMI_TERMINAL, /* The terminal. Its lines are in the first JES_HDMI_TERMINAL_ROWS rows of the frame buffer */
    JES_HDMI_BLACK     /* The last row of the frame buffer on every line, so it has to be black. Between the other two. */
} jes_hdmi_show_t;
#define JES_HDMI_TERMINAL_ROWS (JES_HDMI_SLOTS * JES_HDMI_H_ACTIVE / JES_SCREEN_W)

/* One DMA control block, in the order of the channel registers AL3_CTRL .. AL3_READ_ADDR_TRIG. 16 bytes on the RP2350. */
typedef struct {
    uint32_t  ctrl;
    uintptr_t write_addr;
    uint32_t  count;
    uintptr_t read_addr;
} jes_hdmi_seg_t;

/* What the control blocks need to know about the hardware */
typedef struct {
    uint32_t  ctrl_words;     /* 32-bit transfers to the HSTX FIFO, then on to the next block, no interrupt */
    uint32_t  ctrl_words_irq; /* The same with an interrupt at the end */
    uint32_t  ctrl_pixels;    /* 16-bit transfers to the HSTX FIFO, then on to the next block, no interrupt */
    uint32_t  ctrl_restart;   /* One unpaced 32-bit transfer, then on to the next block, no interrupt */
    uintptr_t fifo_addr;      /* HSTX FIFO */
    uintptr_t restart_addr;   /* Read address register of the channel that loads the blocks */
} jes_hdmi_dma_t;

typedef struct {
    jes_hdmi_seg_t seg[JES_HDMI_SLOTS * JES_HDMI_SEGS + 1u]; /* The last one sends the list back to its start */
    uintptr_t      list_start;
    uint32_t       island[JES_HDMI_SLOTS][JES_HDMI_ISLAND_WORDS + 3u];
    uint32_t       wide[JES_HDMI_WIDE_ROWS][JES_HDMI_H_ACTIVE / 2u];

    uint16_t              *fb; /* 256x240 RGB565, at an address that is a multiple of 4 */
    jes_hdmi_audio_ring_t *audio;
    jes_hdmi_dma_t         dma;
    uint32_t       next_slot;  /* Slot that gets the next line */
    uint32_t       next_line;  /* 0..524 */
    uint32_t       sound_due;  /* Sound owed to the monitor, in 1/21 samples */
    bool           row_is_wide; /* wide[] holds the current row */
    jes_hdmi_show_t showing;   /* What this frame shows */
    volatile bool     wide_4_3;
    volatile jes_hdmi_show_t show; /* What the next frame shows */
    const jes_term80_t *volatile terminal;
    volatile uint32_t frames;  /* Frames begun. Counts when line 0 is prepared, up to 1 ms before it is on the wire. */
} jes_hdmi_lines_t;

/* Fill all 32 slots with the lines 0..31. After this the DMA can start at seg[0]. */
void jes_hdmi_lines_init(jes_hdmi_lines_t *l, const jes_hdmi_dma_t *dma,
                         uint16_t *fb, jes_hdmi_audio_ring_t *audio);

/* Prepare every line that has become free. `loader_read_addr` is the read address of the channel that loads the blocks. */
void jes_hdmi_lines_refill(jes_hdmi_lines_t *l, uintptr_t loader_read_addr);

#ifdef __cplusplus
}
#endif

#endif /* JES_HDMI_LINES_H */
