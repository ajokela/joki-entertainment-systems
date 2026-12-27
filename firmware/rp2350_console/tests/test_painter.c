/*
 * Drawing on two cores gives the same picture as drawing every line at once
 *
 * Two consoles get the same random tiles, sprites and colours, and the same register writes in every line, also at bad
 * moments: in the middle of the picture, and while lines wait in the queue. The first one draws every line itself. The
 * second one hands them to the queue of jes_painter.c, where a second thread takes most of them. The pictures, the status
 * registers that a game reads, and the memory have to be the same.
 */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jes_painter.h"

static uint32_t rnd(void) {
    static uint32_t s = 2463534242u;
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return s;
}

#define CHECK(ok, ...) do { if (!(ok)) { printf("  [FAIL] line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)

typedef struct {
    jes_system_t sys;
    uint8_t      prg[JES_MAX_PRG_SIZE], chr[JES_MAX_CHR_SIZE];
    uint16_t     fb[256 * 240];
} console_t;

static console_t     a, b;
static jes_painter_t painter;
static atomic_bool   quit;
static uint32_t      pause_every;  /* The second thread rests after this many lines; 0 = it never works */
static atomic_uint   by_second;

static void *second_core(void *arg) {
    (void)arg;
    uint32_t n = 0u;
    while (!atomic_load(&quit)) {
        if (pause_every != 0u && jes_painter_work(&painter)) {
            atomic_fetch_add(&by_second, 1u);
            if (++n % pause_every == 0u) for (int i = 0; i < 30; i++) sched_yield();
        }
    }
    return NULL;
}

/* One access that changes the picture or reads what drawing found out. Both consoles get the same one. */
static void poke(jes_system_t *s, uint32_t what, uint16_t at, uint8_t val) {
    if (s->cpu_mode == JES_CPU_MODE_SMS) {
        switch (what % 6u) {
            case 0: case 1: /* video memory */
                jes_z80_io_write(s, 0xBFu, (uint8_t)at);
                jes_z80_io_write(s, 0xBFu, (uint8_t)(0x40u | ((at >> 8) & 0x3Fu)));
                jes_z80_io_write(s, 0xBEu, val);
                break;
            case 2: /* a colour */
                jes_z80_io_write(s, 0xBFu, (uint8_t)(at & 31u));
                jes_z80_io_write(s, 0xBFu, 0xC0u);
                jes_z80_io_write(s, 0xBEu, val);
                break;
            case 3: /* scrolling */
                jes_z80_io_write(s, 0xBFu, val);
                jes_z80_io_write(s, 0xBFu, (uint8_t)(0x88u | (at & 1u)));
                break;
            case 4: (void)jes_z80_io_read(s, 0xBFu); break;
            default: break;
        }
    } else if (s->native_unlocked) {
        switch (what % 6u) {
            case 0: case 1: jes_bus_write(s, 0x2008u, (uint8_t)at); jes_bus_write(s, 0x2009u, (uint8_t)(at >> 8)); jes_bus_write(s, 0x200Au, val); break;
            case 2: case 3: jes_bus_write(s, 0x200Bu, (uint8_t)at); jes_bus_write(s, 0x200Cu, val); jes_bus_write(s, 0x200Cu, (uint8_t)(at >> 8)); break;
            case 4: jes_bus_write(s, 0x2004u, val); break;
            default: (void)jes_bus_read(s, 0x2002u, false); break;
        }
    } else {
        switch (what % 8u) {
            case 0: case 1: jes_bus_write(s, 0x2006u, (uint8_t)((at >> 8) & 0x3Fu)); jes_bus_write(s, 0x2006u, (uint8_t)at); jes_bus_write(s, 0x2007u, val); break;
            case 2: jes_bus_write(s, 0x2005u, val); jes_bus_write(s, 0x2005u, (uint8_t)at); break;
            case 3: jes_bus_write(s, 0x2004u, val); break;
            case 4: jes_bus_write(s, 0x4014u, 0x02u); break;
            case 5: jes_bus_write(s, 0x2001u, (uint8_t)(val | 0x18u)); break;
            case 6: jes_bus_write(s, 0x2000u, val & 0x7Fu); break;
            default: (void)jes_bus_read(s, 0x2002u, false); break;
        }
    }
}

static void test_mode(const char *name, jes_cpu_mode_t mode, bool native, uint32_t second_rests_after, uint32_t frames) {
    pthread_t thread;
    jes_init(&a.sys, a.prg, a.chr);
    for (size_t i = 0; i < sizeof(a.chr); i++) a.chr[i] = (rnd() & 1u) ? (uint8_t)rnd() : 0u;
    jes_system_t *s = &a.sys;
    s->cpu_mode        = mode;
    s->native_unlocked = s->is_jes_rom = native;
    s->prg_rom_size    = 32768u;
    s->chr_mem_size    = 8192u;
    s->chr_is_ram      = true;
    for (size_t i = 0; i < sizeof(s->jpu_vram); i++) s->jpu_vram[i] = (rnd() & 1u) ? (uint8_t)rnd() : 0u;
    for (size_t i = 0; i < sizeof(s->low_ram); i++) s->low_ram[i] = (uint8_t)rnd();
    if (mode == JES_CPU_MODE_SMS) {
        static const uint8_t regs[11] = { 0x06, 0xE0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFB, 0x00, 0x00, 0x00, 0xFF };
        for (uint8_t r = 0; r < 11u; r++) { jes_z80_io_write(s, 0xBFu, regs[r]); jes_z80_io_write(s, 0xBFu, (uint8_t)(0x80u | r)); }
        for (uint32_t i = 0; i < 16384u; i++) {
            if ((i & 0xFFu) == 0u) { jes_z80_io_write(s, 0xBFu, 0u); jes_z80_io_write(s, 0xBFu, (uint8_t)(0x40u | (i >> 8))); }
            jes_z80_io_write(s, 0xBEu, (uint8_t)rnd());
        }
    } else {
        for (uint32_t i = 0; i < 0x1000u; i++) {
            const uint16_t at = (uint16_t)((i < 0x0800u) ? 0x2000u + i : 0x3F00u + (i & 31u));
            jes_bus_write(s, 0x2006u, (uint8_t)(at >> 8)); jes_bus_write(s, 0x2006u, (uint8_t)at); jes_bus_write(s, 0x2007u, (uint8_t)rnd());
        }
        jes_bus_write(s, 0x4014u, 0x02u);
        jes_bus_write(s, 0x2001u, 0x1Eu);
    }
    memcpy(&b, &a, sizeof(b));
    b.sys.prg_rom = b.prg;
    b.sys.chr_mem = b.chr;
    memset(a.fb, 0, sizeof(a.fb));
    memset(b.fb, 0, sizeof(b.fb));

    jes_painter_init(&painter, &b.sys, b.fb);
    pause_every = second_rests_after;
    atomic_store(&quit, false);
    atomic_store(&by_second, 0u);
    CHECK(pthread_create(&thread, NULL, second_core, NULL) == 0, "no thread");

    for (uint32_t f = 0; f < frames; f++) {
        jes_begin_frame(&a.sys);
        jes_begin_frame(&b.sys);
        for (uint16_t y = 0; y < 262u; y++) {
            if (rnd() % 3u == 0u) {
                const uint32_t what = rnd(), at = rnd();
                poke(&a.sys, what, (uint16_t)at, (uint8_t)(at >> 16));
                poke(&b.sys, what, (uint16_t)at, (uint8_t)(at >> 16));
            }
            if (y < 240u) {
                jes_line_job_t job;
                jes_line_prepare(&a.sys, y, &job);
                const uint32_t flags = jes_line_draw_565(&a.sys, &job, a.fb + y * 256u);
                jes_line_finish(&a.sys, job.kind, flags);
            } else {
                a.sys.jpu_scanline = y;
            }
            jes_painter_line(&painter, y);
            if (b.sys.lines_open == 0u) {
                CHECK(a.sys.ppu_status == b.sys.ppu_status && a.sys.sms_vdp_status == b.sys.sms_vdp_status, "%s: status, frame %u line %u", name, f, y);
            }
            jes_end_scanline(&a.sys, y);
            jes_end_scanline(&b.sys, y);
            if (y == 240u) {
                for (uint32_t i = 0; i < 256u * 240u; i++) {
                    CHECK(a.fb[i] == b.fb[i], "%s: frame %u, x %u y %u", name, f, i % 256u, i / 256u);
                }
            }
        }
        CHECK(!memcmp(a.chr, b.chr, sizeof(a.chr)) && !memcmp(a.sys.jpu_vram, b.sys.jpu_vram, sizeof(a.sys.jpu_vram)) &&
              !memcmp(a.sys.jpu_oam, b.sys.jpu_oam, sizeof(a.sys.jpu_oam)), "%s: video memory, frame %u", name, f);
    }
    atomic_store(&quit, true);
    pthread_join(thread, NULL);
    uint32_t colours = 0u;
    static uint8_t seen[65536];
    memset(seen, 0, sizeof(seen));
    for (uint32_t i = 0; i < 256u * 240u; i++) if (!seen[a.fb[i]]) { seen[a.fb[i]] = 1u; colours++; }
    CHECK(colours > 3u, "%s: the picture is empty", name);
    CHECK((second_rests_after == 0u) == (atomic_load(&by_second) == 0u), "%s: who drew the lines?", name);
    printf("  [PASS] %s: %u frames the same, %u of %u lines by the second core, %u colours OK!\n", name, frames,
           atomic_load(&by_second), frames * 240u, colours);
}

int main(void) {
    printf("=== JES-01 drawing on two cores ===\n");
    static const uint32_t rests[3] = { 1000000u, 5u, 0u }; /* quick, slow, not there at all */
    for (int i = 0; i < 3; i++) {
        test_mode("NES", JES_CPU_MODE_6502_SOLO, false, rests[i], 40u);
        test_mode("JES", JES_CPU_MODE_6502_SOLO, true, rests[i], 40u);
        test_mode("Master System", JES_CPU_MODE_SMS, false, rests[i], 40u);
    }
    printf("=== ALL DRAWING TESTS PASSED! ===\n");
    return 0;
}
