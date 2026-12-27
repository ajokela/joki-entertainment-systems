#ifndef JES_PACE_H
#define JES_PACE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Keeps the game at 60 frames per second when the console cannot run the processors at their full clock.
 *
 * One RP2350 core makes every clock cycle of both processors, and the bus needs at least 130 ns for each. A 65C02 at
 * 3.58 MHz takes almost the whole frame, and with the Z80 next to it there is not enough time. Without this, picture and
 * music would run in slow motion. With it, the processors get a few cycles less in each line. A game that finishes its work
 * within the frame does not notice, because it only waits a little shorter for the next one.
 *
 * NES and Master System games count cycles to change the picture in the middle of a frame. They always get all of them.
 */
#define JES_FRAME_US       16667u /* 800 x 525 pixels at 25.2 MHz */
#define JES_PACE_TARGET_US 16350u /* The rest is for the controllers, the menu and the USB port between two frames */
#define JES_PACE_FULL      65536u

typedef struct {
    uint32_t speed;  /* JES_PACE_FULL = every cycle */
    uint32_t acc[2]; /* Parts of a cycle that are left over: 65C02, Z80 */
} jes_pace_t;

static inline void jes_pace_init(jes_pace_t *p) {
    p->speed  = JES_PACE_FULL;
    p->acc[0] = p->acc[1] = 0u;
}

/* How many of `cycles` cycles the processor gets, 0 = 65C02, 1 = Z80 */
static inline uint32_t jes_pace_cycles(jes_pace_t *p, uint32_t cpu, uint32_t cycles) {
    p->acc[cpu] += cycles * p->speed;
    uint32_t n = p->acc[cpu] / JES_PACE_FULL;
    p->acc[cpu] %= JES_PACE_FULL;
    return n;
}

/* After every frame: how long it took, and whether this program may get fewer cycles */
static inline void jes_pace_frame(jes_pace_t *p, uint32_t frame_us, bool may_slow) {
    if (!may_slow) {
        jes_pace_init(p);
    } else if (frame_us > JES_PACE_TARGET_US) {
        p->speed = (uint32_t)((uint64_t)p->speed * JES_PACE_TARGET_US / frame_us);
        if (p->speed < JES_PACE_FULL / 4u) p->speed = JES_PACE_FULL / 4u;
    } else if (frame_us < JES_PACE_TARGET_US - 250u) { /* Slowly up again */
        p->speed += p->speed / 256u;
        if (p->speed > JES_PACE_FULL) p->speed = JES_PACE_FULL;
    }
}

#endif /* JES_PACE_H */
