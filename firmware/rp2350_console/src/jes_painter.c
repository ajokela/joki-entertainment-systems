/*
 * The queue of picture lines between the two cores. See jes_painter.h.
 */
#include "jes_painter.h"
#include <string.h>

#ifndef __not_in_flash_func
#define __not_in_flash_func(name) name
#endif

#define PLACE(n) ((n) & (JES_PAINTER_LINES - 1u))

static void finish_hook(jes_system_t *sys);
static jes_painter_t *s_painter; /* The hook gets only the jes_system */

void jes_painter_init(jes_painter_t *p, jes_system_t *sys, uint16_t *fb_565) {
    memset(p, 0, sizeof(*p));
    p->sys = sys;
    p->fb  = fb_565;
    s_painter = p;
    sys->lines_open   = 0u;
    sys->finish_lines = finish_hook;
}

bool __not_in_flash_func(jes_painter_work)(jes_painter_t *p) {
    /* `taken` is read with acquire and written with release. Otherwise a core could see the newest `taken` and an older
     * `handed`, and take a line that nobody has handed over. */
    uint32_t n = atomic_load_explicit(&p->taken, memory_order_acquire);
    do {
        if (n == atomic_load_explicit(&p->handed, memory_order_acquire)) return false;
    } while (!atomic_compare_exchange_weak_explicit(&p->taken, &n, n + 1u, memory_order_acq_rel, memory_order_acquire));

    const jes_line_job_t *job = &p->job[PLACE(n)];
    p->flags[PLACE(n)] = jes_line_draw_565(p->sys, job, p->fb + (uint32_t)job->y * JES_SCREEN_W);
    atomic_store_explicit(&p->done[PLACE(n)], n + 1u, memory_order_release);
    return true;
}

/* Collect the flags of finished lines, in order */
static inline void close_lines(jes_painter_t *p) {
    uint32_t handed = atomic_load_explicit(&p->handed, memory_order_relaxed);
    while (p->closed != handed &&
           atomic_load_explicit(&p->done[PLACE(p->closed)], memory_order_acquire) == p->closed + 1u) {
        jes_line_finish(p->sys, p->job[PLACE(p->closed)].kind, p->flags[PLACE(p->closed)]);
        p->closed++;
    }
    p->sys->lines_open = handed - p->closed;
}

void __not_in_flash_func(jes_painter_finish)(jes_painter_t *p) {
    close_lines(p);
    while (p->sys->lines_open != 0u) {
        (void)jes_painter_work(p);
        close_lines(p);
    }
}

static void __not_in_flash_func(finish_hook)(jes_system_t *sys) {
    (void)sys;
    jes_painter_finish(s_painter);
}

void __not_in_flash_func(jes_painter_line)(jes_painter_t *p, uint16_t y) {
    jes_system_t *sys = p->sys;
    if (y >= JES_SCREEN_H) {
        sys->jpu_scanline = y;
        if (y == JES_SCREEN_H) jes_painter_finish(p);
        return;
    }

    close_lines(p);
    while (sys->lines_open == JES_PAINTER_LINES) { /* Core 1 is behind: help it */
        (void)jes_painter_work(p);
        close_lines(p);
    }

    uint32_t n = atomic_load_explicit(&p->handed, memory_order_relaxed);
    jes_line_job_t *job = &p->job[PLACE(n)];
    jes_line_prepare(sys, y, job);
    if (job->kind == JES_LINE_JPU) {
        /* At most 7 lines are open here, and they use the last 7 sets at most, so the next of the 8 sets is free */
        if (!p->colours_valid || p->colour_writes != sys->jpu_pal_writes) {
            p->colours_valid = true;
            p->colour_writes = sys->jpu_pal_writes;
            p->colour_set    = PLACE(p->colour_set + 1u);
            memcpy(p->colours[p->colour_set], sys->jpu_pal_565, sizeof(p->colours[0]));
        }
        job->jpu_565 = p->colours[p->colour_set];
    }
    atomic_store_explicit(&p->handed, n + 1u, memory_order_release);
    sys->lines_open++;
}
