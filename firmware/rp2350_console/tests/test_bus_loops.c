/*
 * The two loops that run the game processors, against models of the pins of both processors
 *   1. The memory maps: every address gives the same byte as the slow functions
 *   2. W65C02S: clock widths, read set-up and hold, write data, interrupt lines, sprite DMA stall
 *   3. Z84C0010: the same, with opcode reads, port accesses, interrupt acknowledge, waits inside instructions
 *   4. Z84C0010 with Micronix: also which reads are instruction fetches, traps, system calls, 4 KB pages, CALL from the 8259
 *
 * These are the loops of jes_bus_loops.h as they go into the console, with other macros for the pins. Time passes only as
 * jes_bus_loops.h promises: one clock per access, n per wait. That is the fastest the loops can ever be. A second run adds
 * random delays, as slow memory does.
 *
 * A pin that is changing reads as noise until the last moment that the data sheet allows, so a loop that looks too early
 * gets a wrong address or wrong data. All bytes, all registers and all memory are compared with a second console that does
 * the same accesses without any pins.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jes_board_rev04.h"
#include "jes_term80.h"

static uint32_t rnd(void) {
    static uint32_t s = 88172645u;
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return s;
}

#define CHECK(ok, ...) do { if (!(ok)) { printf("  [FAIL] line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)

/* ============================================================================
 * Time and wires
 * ============================================================================ */
#define NS(x)   ((int64_t)(x) * JES_SYS_MHZ) /* One clock is 1000 of these units */
#define CLOCK   1000
#define PAD_NS  4                            /* Pin drivers and copper between the RP2350 and a chip */

static int64_t now = 1000000;
static bool    slow_code;

static void pass(uint32_t clocks) {
    now += (int64_t)clocks * CLOCK;
    if (slow_code && (rnd() & 15u) == 0u) now += (int64_t)(rnd() % 40u) * CLOCK;
}

typedef struct { uint32_t was, is; int64_t from, to; } wire_t; /* `was` until `from`, noise until `to`, then `is` */

static void wire_change(wire_t *w, uint32_t value, int64_t min_ns, int64_t max_ns) {
    CHECK(now >= w->to, "a signal has to change again before it was stable");
    w->was  = w->is;
    w->is   = value;
    w->from = now + NS(min_ns);
    w->to   = now + NS(max_ns);
}

static uint32_t wire_read(const wire_t *w, int64_t t) {
    if (t < w->from) return w->was;
    if (t >= w->to) return w->is;
    uint32_t noise = rnd();
    return (w->was & noise) | (w->is & ~noise);
}

/* ============================================================================
 * The console's side of the bus, and what the two processors share
 * ============================================================================ */
static struct {
    wire_t   addr, wr_n, sync, mreq_n, iorq_n, data;
    int64_t  data_on, data_off;      /* The processor drives D0..7 in between */
    uint32_t out;                    /* What the RP2350 would drive */
    bool     oe;
    int64_t  out_changed, oe_off;
    int64_t  taken, taken_hold;      /* A processor took a byte at this time and needs it that much longer */
    uint32_t level;                  /* PHI2, Z80_CLK, IRQ, NMI */
    int64_t  rise, fall;
    bool     z80;                    /* Which processor is on the bus */
} pin;

static void phi2_rise(void);
static void phi2_fall(void);
static void z80_rise(void);
static void z80_fall(void);

static bool cpu_drives(int64_t t) { return t >= pin.data_on && t < pin.data_off; }

static uint32_t bus_in(void) {
    const int64_t t = now - 2 * CLOCK;
    uint32_t v = 0u;
    if (cpu_drives(t)) v |= wire_read(&pin.data, t) & 0xFFu;
    else               v |= rnd() & 0xFFu;
    if (wire_read(&pin.wr_n, t) & 1u)   v |= JES_BIT(JES_PIN_BUS_RW_N);
    if (wire_read(&pin.sync, t) & 1u)   v |= JES_BIT(JES_PIN_CPU_SYNC);
    if (wire_read(&pin.mreq_n, t) & 1u) v |= JES_BIT(JES_PIN_Z80_MREQ_QUAL_N);
    if (wire_read(&pin.iorq_n, t) & 1u) v |= JES_BIT(JES_PIN_Z80_IORQ_N);
    pass(1);
    return v;
}

static uint32_t bus_addr(void) {
    uint32_t v = wire_read(&pin.addr, now - 2 * CLOCK) & 0xFFFFu;
    pass(1);
    return v;
}

static void bus_level(uint32_t mask, bool high) {
    const uint32_t before = pin.level;
    pin.level = high ? (before | mask) : (before & ~mask);
    const uint32_t changed = before ^ pin.level;
    if (changed & JES_BIT(JES_PIN_CPU_PHI2)) { CHECK(!pin.z80, "PHI2 runs in the Z80's turn"); if (high) phi2_rise(); else phi2_fall(); }
    if (changed & JES_BIT(JES_PIN_Z80_CLK))  { CHECK(pin.z80, "the Z80 clock runs in the 65C02's turn"); if (high) z80_rise(); else z80_fall(); }
    pass(1);
}

static void bus_changes_data(void) {
    CHECK(!pin.oe || now >= pin.taken + pin.taken_hold, "D0..7 change %lld ns after the processor took the byte",
          (long long)((now - pin.taken) / NS(1)));
    pin.out_changed = now;
}

static void bus_flip(uint32_t x) {
    CHECK(x < 256u, "other pins than D0..7 are flipped");
    if (x != 0u) { bus_changes_data(); pin.out ^= x; }
    pass(1);
}

static void bus_drive(bool on) {
    if (on != pin.oe) {
        bus_changes_data();
        pin.oe = on;
        if (!on) pin.oe_off = now;
    }
    if (on) CHECK(!cpu_drives(now) && now >= pin.data_off, "both chips drive D0..7");
    pass(1);
}

static void cpu_starts_driving(uint32_t value, int64_t valid_ns) {
    CHECK(!pin.oe && now >= pin.oe_off + NS(PAD_NS), "both chips drive D0..7");
    pin.data.is = rnd();
    pin.data.to = now;
    wire_change(&pin.data, value, 0, valid_ns);
    pin.data_on  = now;
    pin.data_off = INT64_MAX;
}

static uint8_t cpu_takes_byte(int64_t setup_ns, int64_t hold_ns) {
    CHECK(pin.oe, "nobody drives D0..7 in a read");
    CHECK(now - pin.out_changed >= NS(setup_ns), "D0..7 are only stable for %lld ns before the processor takes the byte",
          (long long)((now - pin.out_changed) / NS(1)));
    pin.taken      = now;
    pin.taken_hold = NS(hold_ns);
    return (uint8_t)pin.out;
}

#define BUS_BEGIN              do { } while (0)
#define BUS_KEEP(x)            (x)
#define BUS_KEEP_PTR(x)        (x)
#define BUS_HERE(x)            pass(1) /* The jump behind it */
#define BUS_IN()               bus_in()
#define BUS_ADDR()             bus_addr()
#define BUS_SET(m)             bus_level((m), true)
#define BUS_CLR(m)             bus_level((m), false)
#define BUS_DATA_OUT(x, all8)  do { bus_flip(x); assert((all8) == 0xFFu); bus_drive(true); } while (0)
#define BUS_DATA_IN(all8)      do { assert((all8) == 0xFFu); bus_drive(false); } while (0)
#define BUS_DATA_LEVEL(v)      bus_flip((pin.out ^ (uint32_t)(v)) & 0xFFu)
#define BUS_WAIT(n)            pass(n)
#define BUS_READY(x, n)        do { (void)(x); pass(n); } while (0)
#define BUS_LATER(x, n)        do { (void)(x); pass(n); } while (0)
#include "jes_bus_loops.h"

/* ============================================================================
 * Two consoles: one behind the pins, one without
 * ============================================================================ */
static jes_system_t sys, ref;
static uint8_t prg[1u << 20], prg_ref[1u << 20], chr[1u << 19], chr_ref[1u << 19];

static void fill_random(uint8_t *p, size_t n) {
    while (n--) *p++ = (rnd() % 9u) ? (uint8_t)rnd() : 0xF8u; /* Many SED: they get replaced on the NES */
}

static void two_consoles(jes_cpu_mode_t mode, uint32_t rom_size, uint8_t mapper, bool native) {
    fill_random(prg, sizeof(prg));
    jes_init(&sys, prg, chr);
    fill_random(sys.wram, sizeof(sys.wram));
    fill_random(sys.low_ram, sizeof(sys.low_ram));
    fill_random(sys.z80_ram, sizeof(sys.z80_ram));
    sys.cpu_mode        = mode;
    sys.prg_rom_size    = rom_size;
    sys.chr_mem_size    = 131072u;
    sys.mapper_id       = mapper;
    sys.native_unlocked = native;
    sys.is_jes_rom      = native;
    sys.sbc_rom_end     = 8192u;
    sys.mmc1_shift      = 0x10u;
    memcpy(prg_ref, prg, sizeof(prg));
    memcpy(chr_ref, chr, sizeof(chr));
    memcpy(&ref, &sys, sizeof(ref));
    ref.prg_rom = prg_ref;
    ref.chr_mem = chr_ref;
}

/* The second machine for Micronix, and its memory and disk */
#define MNX_CYLINDERS 4u
#define MNX_HEADS     4u
#define MNX_SECTORS   17u
static jes_micronix_t mnx, mnx_ref;
static jes_term80_t   term, term_ref;
static uint8_t        mnx_ram[JES_MNX_MEM_SIZE], mnx_ram_ref[JES_MNX_MEM_SIZE];
static uint8_t        mnx_disk[2][MNX_CYLINDERS * MNX_HEADS * MNX_SECTORS * JES_MNX_SECTOR];

static bool disk_access(void *user, bool write, uint32_t sector, uint8_t *buf) {
    uint8_t *at = &mnx_disk[user == &ref][sector * JES_MNX_SECTOR];
    if (sector % 50u == 49u) return false; /* A bad one */
    if (write) memcpy(at, buf, JES_MNX_SECTOR);
    else       memcpy(buf, at, JES_MNX_SECTOR);
    return true;
}

static void check_same_micronix(const char *when) {
    static jes_micronix_t want;
    memcpy(&want, &mnx_ref, sizeof(want));
    want.map  = (const jes_mnx_map_t *)((uintptr_t)mnx_ref.map - (uintptr_t)&mnx_ref + (uintptr_t)&mnx);
    want.none = mnx.none;
    want.ram  = mnx.ram;
    want.host = mnx.host;
    want.net.mem = mnx.net.mem;
    for (uint32_t t = 0; t <= 16u; t++) {
        jes_mnx_map_t *map = (t < 16u) ? &want.maps[t] : &want.closed;
        for (uint32_t i = 0; i < JES_MNX_PAGES; i++) {
            map->rd[i] = (map->rd[i] == mnx_ref.none) ? mnx.none : map->rd[i] - (uintptr_t)mnx_ram_ref + (uintptr_t)mnx_ram;
            map->wr[i] = (map->wr[i] == mnx_ref.none) ? mnx.none : map->wr[i] - (uintptr_t)mnx_ram_ref + (uintptr_t)mnx_ram;
        }
    }
    const uint8_t *a = (const uint8_t *)&want, *b = (const uint8_t *)&mnx;
    for (size_t i = 0; i < sizeof(want); i++) CHECK(a[i] == b[i], "%s: the two Micronix machines differ at byte %zu", when, i);
    CHECK(memcmp(mnx_ram, mnx_ram_ref, sizeof(mnx_ram)) == 0, "%s: the memory of Micronix differs", when);
}

static void check_same(const char *when) {
    static jes_system_t want;
    memcpy(&want, &ref, sizeof(want));
    want.mnx       = sys.mnx;
    want.term80    = sys.term80;
    want.prg_rom   = sys.prg_rom;
    want.chr_mem   = sys.chr_mem;
    want.map_65c02 = sys.map_65c02;
    want.map_z80   = sys.map_z80;
    want.map_none  = sys.map_none;
    const uint8_t *a = (const uint8_t *)&want, *b = (const uint8_t *)&sys;
    for (size_t i = 0; i < sizeof(want); i++) CHECK(a[i] == b[i], "%s: the consoles differ at byte %zu", when, i);
    CHECK(memcmp(chr, chr_ref, sizeof(chr)) == 0, "%s: tile memory differs", when);
}

/* ============================================================================
 * 1. Memory maps
 * ============================================================================ */
static void test_memory_maps(void) {
    static const jes_cpu_mode_t modes[] = { JES_CPU_MODE_6502_SOLO, JES_CPU_MODE_Z80_SOLO, JES_CPU_MODE_DUAL_COOP, JES_CPU_MODE_SMS,
                                            JES_CPU_MODE_SMS, JES_CPU_MODE_Z80_SBC, JES_CPU_MODE_TI85 };
    static const uint8_t  mappers[] = { 0, 1, 2, 3, 4, 7 };
    static const uint32_t sizes[]   = { 512, 16384, 32768, 40960, 131072, 262144, 1u << 20 };
    static const uint32_t roms[]    = { 0, 8192, 16384, 0x3000, 0x2100, 32768 };
    static const uint16_t special[] = { 0xFFFC, 0xFFFD, 0xFFFE, 0xFFFF, 0x8000, 0xE000, 0x4105, 0x4104, 0x4134, 0x4135, 0x0000, 0x4000 };
    static const uint8_t  ports[]   = { 0x04, 0x05, 0x06, 0x07, 0x34, 0x35 };
    uint32_t reads = 0u, quick = 0u;

    two_consoles(JES_CPU_MODE_6502_SOLO, 32768u, 0u, false);
    for (int round = 0; round < 1500; round++) {
        const jes_cpu_mode_t mode = modes[rnd() % 7u];
        sys.cpu_mode        = mode;
        sys.native_unlocked = (mode == JES_CPU_MODE_6502_SOLO) ? (rnd() & 1u) : (mode == JES_CPU_MODE_Z80_SOLO || mode == JES_CPU_MODE_DUAL_COOP);
        sys.is_jes_rom      = sys.native_unlocked;
        sys.mapper_id       = (mode == JES_CPU_MODE_SMS) ? (uint8_t)(rnd() & 1u) : mappers[rnd() % 6u];
        sys.prg_rom_size    = (mode == JES_CPU_MODE_TI85) ? 131072u : sizes[rnd() % 7u];
        sys.sbc_rom_end     = roms[rnd() % 6u];
        sys.bank_wram       = rnd() & 7u;
        sys.z80_bank        = (uint8_t)rnd();
        sys.z80_ctrl        = rnd() & 7u;
        sys.sms_ram_ctrl    = (uint8_t)rnd();
        sys.ti85_rom_page   = (uint8_t)rnd();
        sys.mmc1_shift      = 0x10u;
        sys.mmc1_count      = 0u;
        for (int i = 0; i < 4; i++) sys.bank_prg[i] = (uint8_t)rnd();
        for (int i = 0; i < 3; i++) sys.sms_slot[i] = (uint8_t)((rnd() & 1u) ? (rnd() & 3u) : rnd());
        const bool z80 = mode != JES_CPU_MODE_6502_SOLO && (mode != JES_CPU_MODE_DUAL_COOP || (rnd() & 1u));
        sys.z80_bus_active = z80;
        memcpy(&ref, &sys, sizeof(ref));
        ref.prg_rom = prg_ref;
        ref.chr_mem = chr_ref;
        jes_map_65c02(&sys);
        jes_map_z80(&sys);

        for (int op = 0; op < 40; op++) {
            const uint16_t at  = (rnd() & 3u) ? (uint16_t)rnd() : special[rnd() % 12u];
            const uint8_t  val = (uint8_t)rnd();
            bool look = false;
            if (at >= 0x4120u && at <= 0x4133u && !z80) continue; /* These start a copy, which test_chipset.c checks */
            if (!z80) {
                jes_65c02_write(&sys, at, val, &look);
                jes_bus_write(&ref, at, val);
            } else if ((rnd() & 7u) == 0u && mode != JES_CPU_MODE_SMS && mode != JES_CPU_MODE_Z80_SBC) {
                const uint8_t port = (mode == JES_CPU_MODE_TI85) ? 5u : ports[rnd() % 6u];
                jes_z80_io_write(&sys, port, val);
                jes_map_z80(&sys);
                jes_z80_io_write(&ref, port, val);
            } else {
                jes_z80_write(&sys, at, val);
                jes_z80_mem_write(&ref, at, val);
            }
            for (int i = 0; i < 60; i++) {
                const uint16_t from = (uint16_t)rnd();
                const bool     op_fetch = rnd() & 1u;
                uint8_t got, want;
                if (!z80 && from >= 0x2000u && from < 0x6000u) continue;
                look = false;
                if (z80) {
                    got  = jes_z80_read(&sys, from);
                    want = jes_z80_mem_read(&ref, from);
                    look = sys.map_z80.rd[from >> 11] == sys.map_none;
                } else {
                    got  = jes_65c02_read(&sys, from, op_fetch, &look);
                    want = jes_bus_read(&ref, from, op_fetch);
                }
                reads++;
                quick += !look;
                CHECK(got == want, "mode %d mapper %d $%04X: %02X, but %02X is right", mode, sys.mapper_id, from, got, want);
            }
        }
        CHECK(!memcmp(sys.wram, ref.wram, sizeof(sys.wram)) && !memcmp(sys.low_ram, ref.low_ram, sizeof(sys.low_ram)) &&
              !memcmp(sys.z80_ram, ref.z80_ram, sizeof(sys.z80_ram)), "a write in mode %d went to the wrong place", mode);
    }
    CHECK(quick > reads / 10u * 9u, "only %u of %u reads are quick", quick, reads);
    printf("  [PASS] Memory maps: %u reads and all writes the same as without a map, %u%% of them quick OK!\n", reads, quick * 100u / reads);
}

/* ============================================================================
 * 2. W65C02S at 3.3 V, 8 MHz column of table 6-3
 * ============================================================================ */
static struct {
    uint16_t addr;
    bool     write, sync;
    uint8_t  value;
    uint8_t  nmi_hold;     /* Of the console without pins */
    uint32_t budget;       /* Cycles that are left in this slice */
    uint32_t cycles, reads, writes, stalled, nmis, irqs;
    bool     want_nmi_low, stop;
} c02;

static void c02_next_cycle(int64_t min_ns, int64_t max_ns) {
    static const uint16_t regs[] = { 0x2000, 0x2001, 0x2002, 0x2004, 0x2005, 0x2006, 0x2007, 0x4014, 0x4000, 0x4003, 0x4015, 0x4016,
                                     0x4017, 0x8000, 0x8001, 0xA000, 0xC000, 0xC001, 0xE000, 0xE001, 0x6000, 0x7FFF, 0x2007, 0x2007 };
    const uint32_t kind = rnd() % 16u;
    c02.write = (rnd() % 3u) == 0u;
    c02.value = (uint8_t)rnd();
    c02.sync  = !c02.write && (rnd() & 1u);
    if (kind < 5u)       c02.addr = (uint16_t)(rnd() & 0x07FFu);
    else if (kind < 7u)  c02.addr = regs[rnd() % 24u];
    else if (kind == 7u) c02.addr = (uint16_t)(0x6000u + (rnd() & 0x1FFFu));
    else                 c02.addr = (uint16_t)(0x8000u | rnd());
    if (kind >= 8u && c02.write) c02.addr &= 0x07FFu;
    if (c02.sync && c02.addr >= 0x2000u && c02.addr < 0x6000u) c02.sync = false;
    wire_change(&pin.addr, c02.addr, min_ns, max_ns);
    wire_change(&pin.wr_n, !c02.write, min_ns, max_ns);
    wire_change(&pin.sync, c02.sync, min_ns, max_ns);
}

/* The console without pins: the stall and the interrupts that come before a cycle */
static void c02_before_cycle(void) {
    while (c02.budget != 0u && ref.dma_stall_cycles != 0u) {
        ref.dma_stall_cycles--;
        c02.budget--;
        c02.stalled++;
    }
}

static void phi2_rise(void) {
    CHECK(now - pin.fall >= NS(63), "PHI2 is only low for %lld ns", (long long)((now - pin.fall) / NS(1)));
    pin.rise = now;
    c02_before_cycle();
    CHECK(c02.budget != 0u, "too many cycles");
    CHECK(!c02.stop, "a cycle after the stop");
    c02.budget--;
    c02.cycles++;
    const bool nmi_low = jes_hw_65c02_step_nmi(&ref, &c02.nmi_hold);
    c02.nmis += nmi_low && !c02.want_nmi_low;
    c02.irqs += ref.irq_line_low;
    c02.want_nmi_low = nmi_low;
    CHECK(((pin.level & JES_BIT(JES_PIN_CPU_NMIB)) == 0u) == nmi_low, "NMI is wrong");
    CHECK(((pin.level & JES_BIT(JES_PIN_CPU_IRQB)) == 0u) == ref.irq_line_low, "IRQ is wrong");
    if (c02.write) cpu_starts_driving(c02.value, 61 + PAD_NS);
}

static void phi2_fall(void) {
    CHECK(now - pin.rise >= NS(62), "PHI2 is only high for %lld ns", (long long)((now - pin.rise) / NS(1)));
    pin.fall = now;
    if (c02.write) {
        pin.data_off = now + NS(10);
        jes_bus_write(&ref, c02.addr, c02.value);
        if (c02.addr == 0x4016u && (rnd() & 7u) == 0u) c02.stop = true;
        c02.writes++;
    } else {
        const uint8_t got = cpu_takes_byte(15 + PAD_NS, 10), want = jes_bus_read(&ref, c02.addr, c02.sync);
        CHECK(got == want, "65C02 reads %02X at $%04X, but %02X is right", got, c02.addr, want);
        c02.reads++;
    }
    c02_next_cycle(10, 40 + PAD_NS);
}

static void test_65c02_loop(bool slow, uint8_t mapper, bool native, uint32_t slices) {
    memset(&c02, 0, sizeof(c02));
    memset(&pin, 0, sizeof(pin));
    slow_code = slow;
    two_consoles(JES_CPU_MODE_6502_SOLO, 262144u, mapper, native);
    pin.level    = JES_BIT(JES_PIN_CPU_IRQB) | JES_BIT(JES_PIN_CPU_NMIB);
    pin.mreq_n.is = pin.iorq_n.is = 1u;
    pin.taken    = now - NS(1000);
    pass(100);
    c02_next_cycle(0, 1);
    pass(100);

    uint8_t  nmi_hold = 0u;
    uint32_t stops = 0u;
    for (uint32_t i = 0; i < slices; i++) {
        const uint16_t y = (uint16_t)(i % 262u);
        const uint32_t n = (i % 7u == 3u) ? 1u + rnd() % 5u : 114u;
        if (y == 0u) { jes_begin_frame(&sys); jes_begin_frame(&ref); }
        c02.budget = n;
        jes_bus_run_65c02(&sys, &nmi_hold, &c02.stop, n);
        CHECK(!pin.oe && (pin.level & JES_BIT(JES_PIN_CPU_PHI2)) == 0u, "a slice ends in the middle of a cycle");
        c02_before_cycle();
        if (c02.stop) { stops++; c02.stop = false; }
        else CHECK(c02.budget == 0u, "%u cycles are missing", c02.budget);
        check_same("after a 65C02 slice");
        CHECK(nmi_hold == c02.nmi_hold, "NMI count");
        jes_end_scanline(&sys, y);
        jes_end_scanline(&ref, y);
        if (rnd() % 8u == 0u) { /* An interrupt that a read of $4015 ends */
            sys.apu_frame_irq = sys.irq_line_low = true;
            ref.apu_frame_irq = ref.irq_line_low = true;
            sys.apu_frame_irq_inhibit = ref.apu_frame_irq_inhibit = false;
        }
    }
    CHECK(c02.stalled > 1000u && c02.nmis > 2u && stops > 0u && c02.irqs > 100u,
          "the test does not reach everything: %u cycles of DMA, %u NMIs, %u stops, %u cycles of IRQ", c02.stalled, c02.nmis, stops, c02.irqs);
    printf("  [PASS] W65C02S, mapper %u, %s%s: %u reads, %u writes, %u cycles of sprite DMA, %u NMIs, %u cycles of IRQ OK!\n", mapper,
           native ? "JES" : "NES", slow ? ", slow memory" : "", c02.reads, c02.writes, c02.stalled, c02.nmis, c02.irqs);
}

/* ============================================================================
 * 3. Z84C0010 at 5 V, 10 MHz column of PS017801. GATES is what U20, U8 and U9 add on the way back.
 * ============================================================================ */
#define GATES 15

typedef enum { M1, READ, WRITE, IN_PORT, OUT_PORT, INT_ACK } mc_t;

static struct {
    mc_t     kind;
    uint32_t len, t;       /* T-states of this machine cycle, and which one it is in */
    uint32_t left;         /* Machine cycles after this one in the same instruction */
    uint16_t addr;
    uint8_t  value;
    bool     m1_n, int_on, take_int;
    uint32_t tstates, count[6], nmi_falls;
    uint32_t line_wrong;   /* T-states since the interrupt line was right */
    uint8_t  olatb;
} z;

/* Addresses and ports that do something on the cards of Micronix, more often than chance would find them */
static void micronix_cycle(void) {
    static const uint8_t ports[] = { 0x48, 0x49, 0x4A, 0x4C, 0x4D, 0x4F, 0x4F, 0x54, 0x55, 0x24, 0x10, 0x48, 0x4D, 0x4C };
    const bool super = (mnx_ref.task & 15u) == 0u;
    z.addr = (uint16_t)rnd();
    if (super && z.addr < 0x1000u && rnd() % 8u != 0u) z.addr |= 0x1000u;
    if (z.kind == WRITE && super && rnd() % 5u == 0u) {
        switch (rnd() % 3u) {
            case 0u: z.addr = 0x402u; z.value &= (rnd() % 16u != 0u) ? 0x0Fu : 0x1Fu; break;
            case 1u: z.addr = 0x403u; z.value = (uint8_t)((rnd() & 0x24u) | (rnd() % 8u ? 0x10u : 0u)); break;
            default:
                z.addr = (uint16_t)(0x600u | (rnd() & 0x1FFu));
                if ((z.addr & 1u) != 0u) z.value = (rnd() % 8u != 0u) ? 3u : (uint8_t)(rnd() & 7u);
                break;
        }
    }
    /* The last thing before an interrupt: interrupts are switched off. The Z80 has seen it already and answers it. */
    if (z.kind == WRITE && super && z.left == 0u && mnx_ref.int_line && rnd() % 2u) { z.addr = 0x403u; z.value = 0x30u; }
    if (z.kind == IN_PORT || z.kind == OUT_PORT) {
        z.addr = (uint16_t)((rnd() & 0xFF00u) | ports[rnd() % sizeof(ports)]);
        if ((z.addr & 0xFFu) == 0x4Fu && rnd() % 2u) z.value &= 0xFCu;
        if ((z.addr & 0xFFu) == 0x4Du) z.value &= (uint8_t)rnd();                                  /* Most lines may interrupt */
        if ((z.addr & 0xFFu) == 0x4Cu) z.value = (rnd() % 4u != 0u) ? 0x20u : (uint8_t)rnd();      /* End of interrupt */
        if ((z.addr & 0xFFu) == 0x55u && rnd() % 8u != 0u) z.addr ^= 1u;                           /* The disk, but not always */
    }
}

static void z80_next_cycle(void) {
    static const uint8_t ports[]   = { 0xBE, 0xBF, 0xBF, 0x7E, 0x7F, 0xDC, 0x05, 0x06, 0x34, 0x00, 0x01 };
    static const uint16_t banks[]  = { 0xFFFC, 0xFFFD, 0xFFFE, 0xFFFF, 0x8000, 0xE000 };
    z.t = 0u;
    if (z.left == 0u) {
        z.left = rnd() % 6u;
        z.kind = z.take_int ? INT_ACK : M1;
        z.len  = z.take_int ? 6u + (rnd() & 1u) : 4u + (rnd() % 5u == 0u) + (rnd() % 5u == 0u);
        z.take_int = false;
    } else {
        z.left--;
        const uint32_t k = rnd() % 16u;
        z.kind = (k < 7u) ? READ : (k < 12u) ? WRITE : (k < 14u) ? IN_PORT : OUT_PORT;
        z.len  = (z.kind >= IN_PORT) ? 4u : 3u + (rnd() % 6u == 0u) + (rnd() % 6u == 0u);
        if (rnd() % 20u == 0u) z.len += 5u; /* LDIR and jumps think for a while without using the bus */
    }
    z.value = (uint8_t)rnd();
    z.addr  = (uint16_t)rnd();
    if (z.kind == WRITE) z.addr = (rnd() % 8u == 0u) ? banks[rnd() % 6u] : (uint16_t)(0xC000u | rnd());
    if (z.kind >= IN_PORT) z.addr = (uint16_t)((rnd() & 0xFF00u) | ports[rnd() % 11u]);
    if (z.kind == OUT_PORT && rnd() % 2u) { z.addr = 0xBFu; if (rnd() & 1u) z.value = (uint8_t)(0x80u | (rnd() & 1u)); }
    if (ref.cpu_mode == JES_CPU_MODE_MICRONIX) micronix_cycle();
    z.count[z.kind]++;
}

static void z80_takes(int64_t hold_ns, uint8_t want) {
    const uint8_t got = cpu_takes_byte(25 + 10, hold_ns);
    CHECK(got == want, "Z80 reads %02X at %04X, but %02X is right (kind %d)", got, z.addr, want, z.kind);
}

static void z80_rise(void) {
    CHECK(now - pin.fall >= NS(40), "the Z80 clock is only low for %lld ns", (long long)((now - pin.fall) / NS(1)));
    CHECK(now - pin.rise >= NS(100), "a T-state of only %lld ns", (long long)((now - pin.rise) / NS(1)));
    pin.rise = now;
    z.tstates++;
    if (++z.t > z.len) { z80_next_cycle(); z.t = 1u; }
    if (z.t == 1u) {
        wire_change(&pin.addr, z.addr, 0, 65 + GATES);
        z.m1_n = !(z.kind == M1 || z.kind == INT_ACK);
    }
    if (z.kind == M1 && z.t == 3u) {
        z80_takes(0, jes_z80_mem_fetch(&ref, z.addr));
        wire_change(&pin.mreq_n, 1u, 0, 55 + GATES);
        wire_change(&pin.addr, rnd() & 0xFFFFu, 0, 65 + GATES); /* Refresh */
        z.m1_n = true;
    }
    if (z.kind >= IN_PORT && z.kind <= OUT_PORT && z.t == 2u) {
        wire_change(&pin.iorq_n, 0u, 0, 50 + GATES);
        if (z.kind == OUT_PORT) wire_change(&pin.wr_n, 0u, 0, 50 + GATES);
    }
    if (z.kind == INT_ACK && z.t == 5u) {
        if (ref.cpu_mode == JES_CPU_MODE_MICRONIX) {
            z80_takes(0, jes_mnx_int_ack(&mnx_ref));
        } else {
            z80_takes(0, 0xFFu);
            ref.z80_int_pending = false;
        }
        wire_change(&pin.iorq_n, 1u, 0, 55 + GATES);
        z.m1_n = true;
    }
    z.line_wrong = (((pin.level & JES_BIT(JES_PIN_CPU_IRQB)) == 0u) == jes_hw_z80_irq_low(&ref)) ? 0u : z.line_wrong + 1u;
    CHECK(z.line_wrong <= 2u, "the interrupt line is late (kind %d)", z.kind);

    /* The interrupt line counts at the start of the last T-state of an instruction */
    if (z.left == 0u && z.t == z.len) z.take_int = z.int_on && (pin.level & JES_BIT(JES_PIN_CPU_IRQB)) == 0u && (rnd() & 1u);
}

static void z80_fall(void) {
    CHECK(now - pin.rise >= NS(40), "the Z80 clock is only high for %lld ns", (long long)((now - pin.rise) / NS(1)));
    pin.fall = now;
    switch (z.kind) {
        case M1:
            if (z.t == 1u) wire_change(&pin.mreq_n, 0u, 0, 65 + GATES);
            break;
        case READ:
            if (z.t == 1u) wire_change(&pin.mreq_n, 0u, 0, 65 + GATES);
            if (z.t == 3u) { z80_takes(0, jes_z80_mem_read(&ref, z.addr)); wire_change(&pin.mreq_n, 1u, 0, 55 + GATES); }
            break;
        case WRITE:
            if (z.t == 1u) cpu_starts_driving(z.value, 110 + GATES);
            if (z.t == 2u) { wire_change(&pin.wr_n, 0u, 0, 55 + GATES); wire_change(&pin.mreq_n, 0u, 0, 55 + GATES); }
            if (z.t == 3u) {
                jes_z80_mem_write(&ref, z.addr, z.value);
                wire_change(&pin.wr_n, 1u, 0, 55 + GATES);
                wire_change(&pin.mreq_n, 1u, 0, 55 + GATES);
                pin.data_off = now + NS(100);
            }
            break;
        case IN_PORT:
            if (z.t == 4u) { z80_takes(0, jes_z80_io_read(&ref, z.addr)); wire_change(&pin.iorq_n, 1u, 0, 55 + GATES); }
            break;
        case OUT_PORT:
            if (z.t == 1u) cpu_starts_driving(z.value, 110 + GATES);
            if (z.t == 4u) {
                jes_z80_io_write(&ref, z.addr, z.value);
                wire_change(&pin.wr_n, 1u, 0, 55 + GATES);
                wire_change(&pin.iorq_n, 1u, 0, 55 + GATES);
                pin.data_off = now + NS(100);
            }
            break;
        case INT_ACK:
            if (z.t == 3u) wire_change(&pin.iorq_n, 0u, 0, 55 + GATES);
            break;
    }
}

static jes_mcp23s17_t      mcp;
static jes_z80_bus_state_t bus;

/* U10: only the ~M1 input and the ~NMI output matter here */
static void u10_spi(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx) {
    (void)ctx;
    now += NS(3300);
    if (rx != NULL) memset(rx, 0, len);
    if (rx != NULL && len == 3u && tx[0] == MCP23S17_OP_READ && tx[1] == MCP23S17_REG_GPIOB) rx[2] = z.m1_n ? MCP_BITB_Z80_M1_N : 0u;
    if (len == 3u && tx[0] == MCP23S17_OP_WRITE && tx[1] == MCP23S17_REG_OLATB) {
        z.nmi_falls += (z.olatb & 0x40u) != 0u && (tx[2] & 0x40u) == 0u;
        z.olatb = tx[2];
    }
}
static void u10_delay(uint32_t us, void *ctx) { (void)ctx; now += NS(us * 1000ll); }

static bool z80_step(void) { return jes_bus_step_z80(&mcp, &sys, &bus); }

static void test_z80_loop(bool slow, jes_cpu_mode_t mode, uint8_t mapper, uint32_t slices) {
    memset(&pin, 0, sizeof(pin));
    memset(&z, 0, sizeof(z));
    slow_code = slow;
    two_consoles(mode, 262144u, mapper, mode != JES_CPU_MODE_SMS);
    pin.z80       = true;
    pin.level     = JES_BIT(JES_PIN_CPU_IRQB) | JES_BIT(JES_PIN_CPU_NMIB);
    pin.mreq_n.is = pin.iorq_n.is = pin.wr_n.is = 1u;
    pin.taken     = now - NS(1000);
    z.m1_n   = true;
    z.int_on = true;
    z.olatb  = 0x40u;
    jes_mcp_init(&mcp, u10_spi, u10_delay, NULL);
    mcp.olatb |= 0x40u;
    z.nmi_falls = 0u;
    jes_z80_bus_state_reset(&bus);
    sys.z80_bus_active = ref.z80_bus_active = true;
    pass(100);

    uint64_t asked = 0u;
    uint32_t nmis = 0u, too_late = 0u;
    for (uint32_t i = 0; i < slices; i++) {
        const uint16_t y = (uint16_t)(i % 262u);
        const uint32_t n = (i % 7u == 3u) ? 17u + rnd() % 30u : 228u;
        if (y == 0u) { jes_begin_frame(&sys); jes_begin_frame(&ref); }
        /* An instruction ended with the last slice and the interrupt line is low: the Z80 has seen it */
        const bool seen = z.left == 0u && z.t == z.len && (pin.level & JES_BIT(JES_PIN_CPU_IRQB)) == 0u;
        if (seen) z.take_int = true;
        z.int_on = (rnd() & 1u) != 0u; /* DI and EI */
        if (rnd() % 8u == 0u) { sys.z80_int_pending = ref.z80_int_pending = true; }
        else if (z.take_int) { sys.z80_int_pending = ref.z80_int_pending = false; too_late++; } /* The Z80 goes on with it */
        if (rnd() % 50u == 0u) { sys.z80_nmi_pending = true; nmis++; }
        asked += n;
        jes_bus_slice_z80(&mcp, &sys, &bus, n, z80_step);
        CHECK(!pin.oe && !bus.driving_data && (pin.level & JES_BIT(JES_PIN_Z80_CLK)) == 0u, "a slice ends in the middle of a read");
        CHECK(pin.mreq_n.is && pin.iorq_n.is, "a slice ends in the middle of a bus cycle");
        CHECK(z.tstates == asked + bus.tstate_overrun, "%u T-states instead of %llu", z.tstates, (unsigned long long)asked);
        if (sys.z80_nmi_pending) { ref.z80_nmi_pending = true; } /* Asked for in the last few T-states */
        check_same("after a Z80 slice");
        ref.z80_nmi_pending = false;
        jes_end_scanline(&sys, y);
        jes_end_scanline(&ref, y);
    }
    CHECK(z.nmi_falls >= nmis - 1u && z.nmi_falls >= 1u, "%u NMIs instead of %u", z.nmi_falls, nmis);
    CHECK(too_late >= 5u, "only %u interrupts that ended too late", too_late);
    CHECK(z.count[INT_ACK] > 20u && z.count[IN_PORT] > 100u && z.count[OUT_PORT] > 100u, "the test does not reach everything: %u %u %u",
          z.count[INT_ACK], z.count[IN_PORT], z.count[OUT_PORT]);
    printf("  [PASS] Z84C0010, mode %d, mapper %u%s: %u opcodes, %u reads, %u writes, %u IN, %u OUT, %u interrupts OK!\n", mode, mapper,
           slow ? ", slow memory" : "", z.count[M1], z.count[READ], z.count[WRITE], z.count[IN_PORT], z.count[OUT_PORT], z.count[INT_ACK]);
}

/* ============================================================================
 * 4. Micronix
 * ============================================================================ */
static void fill_program(uint8_t *p, size_t n) {
    static const uint8_t special[] = { 0x76, 0x76, 0xCB, 0xDD, 0xED, 0xFD }; /* System calls and prefixes */
    while (n--) *p++ = (rnd() % 12u == 0u) ? special[rnd() % 6u] : (uint8_t)rnd();
}

static void test_micronix_loop(bool slow, uint32_t slices) {
    static uint8_t header[JES_MNX_HEADER_SIZE];
    memset(&pin, 0, sizeof(pin));
    memset(&z, 0, sizeof(z));
    slow_code = slow;
    two_consoles(JES_CPU_MODE_6502_SOLO, 262144u, 0u, false);

    fill_program(header, sizeof(header));
    memcpy(header, "JESMNX\x1A\x01", 8);
    header[8]  = MNX_CYLINDERS;
    header[9]  = 0u;
    header[10] = MNX_HEADS;
    header[11] = MNX_SECTORS;
    header[12] = 1u;
    memset(&header[48], 0, 4);
    fill_random(mnx_disk[0], sizeof(mnx_disk[0]));
    memcpy(mnx_disk[1], mnx_disk[0], sizeof(mnx_disk[0]));
    for (int i = 0; i < 2; i++) {
        jes_system_t *s = i ? &ref : &sys;
        jes_attach_micronix(s, i ? &mnx_ref : &mnx, i ? &term_ref : &term, i ? mnx_ram_ref : mnx_ram, disk_access);
        CHECK(jes_load_micronix(s, header, sizeof(header), JES_MNX_HEADER_SIZE + sizeof(mnx_disk[0])), "the header is not accepted");
        s->z80_reset_req = false;
    }
    fill_program(mnx_ram, sizeof(mnx_ram));
    memcpy(mnx_ram_ref, mnx_ram, sizeof(mnx_ram));
    for (uint32_t i = 0; i < 512u; i++) { /* The pages of all tasks */
        const uint8_t v = (i & 1u) ? ((rnd() % 8u != 0u) ? 3u : (uint8_t)(rnd() & 7u)) : (uint8_t)rnd();
        jes_mnx_write_slow(&mnx, (uint16_t)(0x600u | i), v);
        jes_mnx_write_slow(&mnx_ref, (uint16_t)(0x600u | i), v);
    }

    pin.z80       = true;
    pin.level     = JES_BIT(JES_PIN_CPU_IRQB) | JES_BIT(JES_PIN_CPU_NMIB);
    pin.mreq_n.is = pin.iorq_n.is = pin.wr_n.is = 1u;
    pin.taken     = now - NS(1000);
    z.m1_n  = true;
    z.olatb = 0x40u;
    jes_mcp_init(&mcp, u10_spi, u10_delay, NULL);
    mcp.olatb |= 0x40u;
    jes_z80_bus_state_reset(&bus);
    sys.z80_bus_active = ref.z80_bus_active = true;
    pass(100);

    uint64_t asked = 0u;
    uint32_t tasks = 0u, late_acks = 0u;
    for (uint32_t i = 0; i < slices; i++) {
        const uint32_t k = i % 5u; /* Two very short slices in a row: an answer to an interrupt can take longer than both */
        const uint32_t n = (k == 1u) ? 1u + rnd() % 30u : (k >= 3u) ? 1u + rnd() % 3u : 254u;
        /* The clock, typed characters, and now and then a serial port that may interrupt */
        const uint32_t us = (uint32_t)(now / NS(1000));
        if (rnd() % 8u == 0u) {
            const uint8_t ch = (uint8_t)rnd();
            CHECK(jes_keyboard_push_ascii(&sys, ch) == jes_keyboard_push_ascii(&ref, ch), "keyboard");
        }
        if (rnd() % 16u == 0u) {
            const uint32_t line = rnd() % 8u;
            mnx.pic.irr |= (uint8_t)(1u << line);
            mnx_ref.pic.irr |= (uint8_t)(1u << line);
        }
        if (rnd() % 64u == 0u) { mnx.pic.isr = mnx_ref.pic.isr = 0u; mnx.pic.state = mnx_ref.pic.state = 0u; }
        if (rnd() % 16u == 0u) mnx.mask = mnx_ref.mask = (uint8_t)(0x10u | (rnd() & 0x24u)); /* Else a task could run for ever */
        if (rnd() % 16u == 0u) { /* A command for the disk, where the controller looks for the next one */
            const uint32_t at = rnd() & 0xFFFF0u, sector = rnd() % (MNX_CYLINDERS * MNX_HEADS * MNX_SECTORS), to = rnd() & 0xFFFFFu;
            const uint8_t  cmd[16] = { 0u, 0u, 0u, 0x5Cu, (uint8_t)to, (uint8_t)(to >> 8), (uint8_t)(to >> 16),
                                       (uint8_t)(sector / (MNX_HEADS * MNX_SECTORS)), 0u, (uint8_t)(sector / MNX_SECTORS % MNX_HEADS),
                                       (uint8_t)(sector % MNX_SECTORS), (uint8_t)(rnd() & 1u), 0u, (uint8_t)at, (uint8_t)(at >> 8),
                                       (uint8_t)(at >> 16) };
            memcpy(&mnx_ram[at], cmd, sizeof(cmd));
            memcpy(&mnx_ram_ref[at], cmd, sizeof(cmd));
            mnx.channel    = mnx_ref.channel    = at;
            mnx.disk_reset = mnx_ref.disk_reset = false;
        }
        /* An instruction ended with the last slice and the interrupt line is low: the Z80 has seen it. Then the line may go off. */
        if (z.left == 0u && z.t == z.len && (pin.level & JES_BIT(JES_PIN_CPU_IRQB)) == 0u) z.take_int = true;
        if (z.take_int && (rnd() & 1u)) mnx.mask = mnx_ref.mask = 0x30u;
        jes_mnx_poll(&mnx, us);
        jes_mnx_poll(&mnx_ref, us);
        z.int_on = (rnd() & 1u) != 0u;
        late_acks += z.take_int && !mnx_ref.int_line;
        asked += n;
        jes_bus_slice_micronix(&mcp, &sys, &bus, n, z80_step);
        CHECK(!pin.oe && !bus.driving_data && (pin.level & JES_BIT(JES_PIN_Z80_CLK)) == 0u, "a slice ends in the middle of a read");
        CHECK(z.tstates == asked + bus.tstate_overrun, "%u T-states instead of %llu", z.tstates, (unsigned long long)asked);
        tasks |= 1u << (mnx_ref.task & 15u);
        check_same("after a Micronix slice");
        check_same_micronix("after a Micronix slice");
    }
    CHECK(memcmp(mnx_disk[0], mnx_disk[1], sizeof(mnx_disk[0])) == 0, "the disks differ");
    CHECK(mnx_ref.count_calls > 100u && mnx_ref.count_faults > 100u && mnx_ref.count_reads > 5u && mnx_ref.count_writes > 5u &&
          z.count[INT_ACK] > 50u && tasks == 0xFFFFu && late_acks > 10u,
          "the test does not reach everything: %u calls, %u faults, %u and %u sectors, %u interrupts, tasks %04X, %u late", mnx_ref.count_calls,
          mnx_ref.count_faults, mnx_ref.count_reads, mnx_ref.count_writes, z.count[INT_ACK], tasks, late_acks);
    printf("  [PASS] Z84C0010 with Micronix%s: %u fetches, %u other reads, %u writes, %u system calls, %u page faults, %u interrupts OK!\n",
           slow ? ", slow memory" : "", z.count[M1], z.count[READ], z.count[WRITE], mnx_ref.count_calls, mnx_ref.count_faults,
           z.count[INT_ACK]);
}

int main(void) {
    printf("=== JES-01 processor bus loops at %u MHz ===\n", JES_SYS_MHZ);
    test_memory_maps();
    for (int slow = 0; slow < 2; slow++) {
        test_65c02_loop(slow, 0u, false, 4000u);
        test_65c02_loop(slow, 4u, false, 4000u);
        test_65c02_loop(slow, 1u, true, 4000u);
        test_z80_loop(slow, JES_CPU_MODE_SMS, 0u, 1500u);
        test_z80_loop(slow, JES_CPU_MODE_SMS, 1u, 600u);
        test_z80_loop(slow, JES_CPU_MODE_DUAL_COOP, 4u, 1500u);
        test_z80_loop(slow, JES_CPU_MODE_TI85, 0u, 2000u);
        test_micronix_loop(slow, 40000u);
    }
    printf("=== ALL BUS LOOP TESTS PASSED! ===\n");
    return 0;
}
