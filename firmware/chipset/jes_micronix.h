#ifndef JES_MICRONIX_H
#define JES_MICRONIX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "jes_netcard.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The computer that Micronix expects around its Z80: a Morrow Decision 1 with
 *   MPZ80   processor card: 16 tasks with 16 pages of 4 KB each, protection, and traps into its own ROM
 *   MultIO  8259 interrupt controller, three 8250 serial ports, calendar clock
 *   HD-DMA  hard disk controller that reads its commands from memory
 *   network card (jes_netcard.h): it is newer than the others and belongs to Micronix 2.0
 *
 * Micronix is a Unix for the Z80 (github.com/cm68/micronix, Curt Mayer, Apache 2.0). How the cards behave comes from the
 * manuals and the simulator in that repository. The same code runs in the console and in the web player.
 *
 * On the JES-01 the RP2350B answers every memory access of the Z80, so it can play the MPZ80 card. One thing is missing:
 * ~M1 is only on the slow port expander. So a read can have two answers, one if it is an instruction fetch and one if it
 * is not. The Z80 ends a fetch half a clock earlier, and that tells the two apart in time (jes_bus_loops.h).
 */

#define JES_MNX_HEADER_SIZE  8192u   /* A .mnx file: this header, then the disk */
#define JES_MNX_SECTOR       512u
#define JES_MNX_RAM_SIZE     (1024u * 1024u)
#define JES_MNX_MEM_SIZE     (JES_MNX_RAM_SIZE + JES_NET_MEM_SIZE) /* What jes_mnx_init() wants */
#define JES_MNX_PAGES        16u     /* 4 KB each, in the 64 KB of a task */

typedef struct {
    uintptr_t rd[JES_MNX_PAGES], wr[JES_MNX_PAGES]; /* Memory minus Z80 address, or `none` */
} jes_mnx_map_t;

typedef struct {
    uint8_t icw1, icw2, ocw3, imr, irr, isr, state, first;
    bool    poll;
} jes_mnx_pic_t;

typedef struct {
    uint8_t  rx, inte, inti, lcr, mcr, lsr, dll, dlm;
    bool     tx_noted, sending;
    uint32_t tx_done_us;
} jes_mnx_uart_t;

/* What the host has to do for the machine. Every function gets `user`. */
typedef struct {
    void  *user;
    void (*tx)(void *user, unsigned line, uint8_t ch);
    int  (*rx)(void *user, unsigned line);                    /* -1: nothing typed */
    bool (*disk)(void *user, bool write, uint32_t sector, uint8_t *buf); /* 512 bytes. False: it did not work. */
} jes_mnx_host_t;

typedef struct jes_micronix {
    /* --- what the bus loop needs --- */
    const jes_mnx_map_t *map;       /* All pages are `none` while a read needs a second look */
    uintptr_t none;                 /* Can be read like a page, but no page has this value: it is odd */
    uint32_t  history;              /* The last two addresses, the newer one in the lower half */
    uint8_t   prefix;               /* The last fetch was 1 = DD or FD, 2 = CB or ED, 0 = something else */
    bool      int_line;             /* ~INT is low */
    bool      stopped;              /* Micronix has halted the machine */

    /* --- MPZ80 --- */
    uint8_t   task, next_task, mask, switches;
    uint8_t   trap_left, trap_why, fault_pages, delay;
    bool      fault, rom_high;
    uint8_t   vector[2], vector_left, vector_bit;
    uint8_t   offer_fetch, offer_data;
    uint8_t   pages[512];           /* The map registers: 16 tasks x 16 pages x (page, rights) */
    uint8_t   local[1024];
    uint8_t   rom[2048], rom_l1[4096];
    jes_mnx_map_t maps[16], closed;

    /* --- MultIO --- */
    uint32_t       now_us, tick_us, tick_next_us;
    jes_mnx_pic_t  pic;
    jes_mnx_uart_t uart[3];
    uint8_t        group, clock_reg, clock_bit, clock[5];

    /* --- HD-DMA --- */
    uint32_t channel, cylinder;
    uint32_t cylinders, time_at;    /* time_at: where the disk keeps the time of its last change, 0 = it does not */
    uint8_t  heads, sectors, disk_irq, next_id;
    bool     disk_reset, disk_int;

    jes_netcard_t net;

    /* --- outside --- */
    uint8_t       *ram;             /* JES_MNX_MEM_SIZE: the memory, then the buffers of the network card */
    jes_mnx_host_t host;
    char           title[32];
    uint8_t        sector_buf[JES_MNX_SECTOR];
    uint32_t       count_calls, count_faults, count_reads, count_writes;
} jes_micronix_t;

/* `ram` is JES_MNX_MEM_SIZE long and starts at an even address. `anything` is 64 KB and one byte that can always be read. */
void jes_mnx_init(jes_micronix_t *m, uint8_t *ram, const void *anything, const jes_mnx_host_t *host);

/* Take the ROMs and the disk size from the first 8 KB of a .mnx file. False if it is not one. */
bool jes_mnx_load(jes_micronix_t *m, const uint8_t *header, size_t size, uint64_t file_size);

/* As after power on. The Z80 has to be reset too. */
void jes_mnx_reset(jes_micronix_t *m);

/* Set the clock that Micronix reads while it starts. `seconds` is the local time since 1970-01-01, or 0 if nobody knows it:
 * then the clock goes on from the time that is on the disk. Uses the disk. Call it after every load and reset. */
void jes_mnx_set_time(jes_micronix_t *m, uint32_t seconds);

/* Clock ticks and serial ports. Call it every 100 us or more often, with a clock that never stops. */
void jes_mnx_poll(jes_micronix_t *m, uint32_t now_us);

/* --- One memory read in two steps --- */

/* What goes on the bus: the byte for a fetch in bits 0..7, the byte for any other read in bits 8..15. Changes nothing. */
uint32_t jes_mnx_offer(jes_micronix_t *m, uint16_t addr);
/* Now it is known which one the Z80 took */
void jes_mnx_took(jes_micronix_t *m, uint16_t addr, bool fetch);

/* --- Everything else --- */
void    jes_mnx_write_slow(jes_micronix_t *m, uint16_t addr, uint8_t v);
uint8_t jes_mnx_in(jes_micronix_t *m, uint16_t port);
void    jes_mnx_out(jes_micronix_t *m, uint16_t port, uint8_t v);
uint8_t jes_mnx_int_ack(jes_micronix_t *m);

/* 1 = DD and FD, 2 = CB and ED, 3 = HALT, 0 = all others */
extern const uint8_t k_jes_mnx_kind[256];
#define JES_MNX_KIND_HALT 3u

/* After CB and ED comes one more fetch, after DD and FD a normal instruction. HALT behind DD or FD is no system call. */
static inline uint32_t jes_mnx_next_prefix(uint32_t prefix, uint32_t kind, bool fetch) {
    return (fetch && prefix != 2u && kind != JES_MNX_KIND_HALT) ? kind : 0u;
}

/* The whole read for a processor that knows what it does, so for the simulators */
static inline uint8_t jes_mnx_read(jes_micronix_t *m, uint16_t addr, bool fetch) {
    const uintptr_t page = m->map->rd[addr >> 12];
    if (page != m->none) {
        const uint8_t  v    = *(const uint8_t *)(page + addr);
        const uint32_t kind = k_jes_mnx_kind[v];
        if (kind != JES_MNX_KIND_HALT || m->prefix != 0u) {
            m->history = m->history << 16 | addr;
            m->prefix  = (uint8_t)jes_mnx_next_prefix(m->prefix, kind, fetch);
            return v;
        }
    }
    const uint32_t offer = jes_mnx_offer(m, addr);
    jes_mnx_took(m, addr, fetch);
    return (uint8_t)(fetch ? offer : offer >> 8);
}

static inline void jes_mnx_write(jes_micronix_t *m, uint16_t addr, uint8_t v) {
    const uintptr_t page = m->map->wr[addr >> 12];
    if (page != m->none) {
        *(uint8_t *)(page + addr) = v;
        m->history = m->history << 16 | addr;
    } else {
        jes_mnx_write_slow(m, addr, v);
    }
}

#ifdef __cplusplus
}
#endif

#endif /* JES_MICRONIX_H */
