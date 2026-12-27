#ifndef JES_PAINTER_H
#define JES_PAINTER_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include "jes_chipset.h"

/*
 * Draws the picture on both cores.
 *
 * Core 0 runs the game processors. At the end of each line it hands the line over with jes_painter_line() and goes on.
 * Core 1 calls jes_painter_work() from its main loop and draws into the frame buffer. When core 1 is busy with something
 * else, core 0 takes lines from the same queue, so no line waits for a particular core.
 *
 * The picture and everything a game can read back are the same as if every line was drawn at once: the chipset finishes
 * all open lines before a game changes tiles, maps or sprites, or reads the sprite flags (jes_system.finish_lines).
 * Registers are copied into the job, and JPU colours into a ring here. Only the terminal and the TI-85 screen are read
 * live, a few lines late at most.
 */
#define JES_PAINTER_LINES 8u /* A power of 2 */

typedef struct {
    jes_line_job_t job[JES_PAINTER_LINES];
    uint32_t       flags[JES_PAINTER_LINES];
    atomic_uint    done[JES_PAINTER_LINES]; /* Number of the last line drawn from this place, plus 1 */
    atomic_uint    handed;                  /* Lines given to the queue: written by core 0 */
    atomic_uint    taken;                   /* Lines that a core has started: written by both */
    uint32_t       closed;                  /* Lines whose flags core 0 has collected */

    uint16_t       colours[JES_PAINTER_LINES][256]; /* JPU colours, a new set whenever a game changes them */
    uint32_t       colour_set;
    uint32_t       colour_writes;
    bool           colours_valid;

    jes_system_t  *sys;
    uint16_t      *fb; /* 256 x 240, RGB565 */
} jes_painter_t;

/* Core 0. Call it after jes_init(), which clears the hook that this sets, and before core 1 starts to work. */
void jes_painter_init(jes_painter_t *p, jes_system_t *sys, uint16_t *fb_565);

/* Core 0, once for every line of a frame, 0 to 261. Draws nothing below the picture, where it waits for the last lines. */
void jes_painter_line(jes_painter_t *p, uint16_t y);

/* Core 0. All lines are in the frame buffer when it returns. Call it before the menu draws, and before a new program. */
void jes_painter_finish(jes_painter_t *p);

/* Any core: draw one waiting line. False when there is none. */
bool jes_painter_work(jes_painter_t *p);

#endif /* JES_PAINTER_H */
