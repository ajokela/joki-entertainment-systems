#ifndef JES_BUS_LOOPS_H
#define JES_BUS_LOOPS_H

#include "jes_board_rev04.h"

/*
 * The loops that run the game processors. Every clock counts here: at 3.58 MHz one 65C02 cycle has 40 clocks, and
 * drawing, sound and the port accesses need some of them.
 *
 * The file that includes this one defines how to reach the pins:
 *   BUS_BEGIN       at the start of each loop, for what the others need
 *   BUS_IN()        GPIO0..31 as they were two clocks ago (the chip's input synchronizer)
 *   BUS_ADDR()      A0..A15, the same way, and nothing else
 *   BUS_SET(m)      pins high            BUS_CLR(m)      pins low
 *   BUS_DATA_OUT(x, all8)  flip the bits x of D0..7 and drive them; all8 = 0xFF
 *   BUS_DATA_IN(all8)      stop driving D0..7
 *   BUS_DATA_LEVEL(v)      set the bits of D0..7 to v without driving them
 *   BUS_KEEP(x)     x, but the compiler must keep it in a register instead of making it anew every time
 *   BUS_KEEP_PTR(x) the same for the address of a uintptr_t
 *   BUS_HERE(x)     nothing, right before a jump back. It keeps the compiler from changing x earlier, which would cost an
 *                   instruction. The jump takes at least one clock.
 *   BUS_WAIT(n)     at least n clocks, n is a constant
 *   BUS_READY(x, n) nothing. x is worked out here and not later, and that took at least n clocks: memory reads that need
 *                   each other's result, which the processor cannot do at the same time.
 *   BUS_LATER(x, n) nothing. x is looked at after this and not before, and to compare it and jump takes at least n clocks
 * Every access takes at least one clock. The waits are worked out from that alone. All other instructions come on top,
 * so a better compiler cannot make the pins too fast. test_bus_loops.c runs these loops against models of both
 * processors that answer as late as their data sheets allow.
 */
/* W65C02S at 3.3 V (table 6-3, 8 MHz column): PHI2 low 63 ns, high 62 ns, address valid 40 ns after PHI2 falls, read data
 * 15 ns before and 10 ns after PHI2 falls. Write data 40 ns after PHI2 rises, 61 ns with the load of this board. */
#define C02_LOW        JES_CLOCKS(65u)
#define C02_HOLD       2u               /* PHI2 falls -> D0..7 off: this and one more clock */
#define C02_SETUP      2u               /* D0..7 on -> PHI2 falls: this and one more clock, 21 ns */
#define C02_WRITE_DATA (JES_CLOCKS(68u) + 2u)

/*
 * `run` cycles of the W65C02S, or fewer: it stops after every use of a register and returns how many cycles are left. `d`
 * is what D0..7 were last set to.
 *
 * The usual read puts the byte on the bus first. Then it checks whether that was right, in the time that the data has to be
 * stable anyway, and corrects it if not. The 65C02 takes the byte when PHI2 falls. `nes` is a constant in both calls: NES
 * programs need a check of every opcode, JES programs do not.
 */
static inline __attribute__((always_inline)) uint32_t jes_bus_cycles_65c02(jes_system_t *sys, uint32_t *d_io, uint32_t run,
                                                                            const bool nes) {
    BUS_BEGIN;
    const uint32_t  phi2 = BUS_KEEP(JES_BIT(JES_PIN_CPU_PHI2));
    const uint32_t  all8 = BUS_KEEP(0xFFu);
    const uintptr_t none = sys->map_none;
    uint32_t d    = *d_io;
    uint32_t rest = 0u;

    do {
        BUS_WAIT(C02_LOW - C02_HOLD - 3u); /* The jump back to here takes one at least */
        BUS_SET(phi2);
        uint32_t in   = BUS_IN(); /* The pins of 2 clocks ago: the end of the low phase */
        uint32_t addr = BUS_ADDR();
        if (__builtin_expect((in & JES_BIT(JES_PIN_BUS_RW_N)) != 0u, 1)) {
            uintptr_t block = sys->map_65c02.rd[addr >> 11];
            uint32_t  v     = *(const uint8_t *)(block + addr);
            BUS_READY(v, 2u);
            BUS_DATA_OUT(d ^ v, all8);
            d = v;
            if (__builtin_expect(block == none, 0)) {
                d = jes_bus_read(sys, (uint16_t)addr, (in & JES_BIT(JES_PIN_CPU_SYNC)) != 0u);
                BUS_DATA_OUT(d ^ v, all8);
                rest = run - 1u;
                run  = 1u;
            } else if (nes && __builtin_expect(v == 0xF8u, 0)) {
                if ((in & JES_BIT(JES_PIN_CPU_SYNC)) != 0u) { /* SED does nothing */
                    d = 0xEAu;
                    BUS_DATA_OUT(0xF8u ^ 0xEAu, all8);
                }
            }
            BUS_WAIT(C02_SETUP);
            BUS_CLR(phi2);
            BUS_WAIT(C02_HOLD);
            BUS_DATA_IN(all8);
        } else {
            BUS_WAIT(C02_WRITE_DATA - 3u);
            uint32_t v = BUS_IN() & 0xFFu;
            BUS_CLR(phi2);
            uintptr_t block = sys->map_65c02.wr[addr >> 11];
            if (__builtin_expect(block != none, 1)) {
                *(uint8_t *)(block + addr) = (uint8_t)v;
            } else {
                bool slow;
                jes_65c02_write(sys, (uint16_t)addr, (uint8_t)v, &slow);
                rest = run - 1u;
                run  = 1u;
            }
            BUS_WAIT(C02_HOLD + 1u);
        }
        BUS_HERE(run);
    } while (--run != 0u);
    *d_io = d;
    return rest;
}

/* Run the W65C02S for `cycles` cycles. PHI2 is low before and after. It stops early when *stop becomes true. */
static inline __attribute__((always_inline)) void jes_bus_run_65c02(jes_system_t *sys, uint8_t *nmi_hold,
                                                                     const volatile bool *stop, uint32_t cycles) {
    BUS_BEGIN;
    uint32_t d    = 0u;
    uint32_t left = cycles;

    BUS_DATA_LEVEL(0u);
    jes_map_65c02(sys);

    /* At the start, and after every use of a register: the interrupt lines may have to change */
    while (left != 0u) {
        if (sys->irq_line_low) BUS_CLR(JES_BIT(JES_PIN_CPU_IRQB));
        else                   BUS_SET(JES_BIT(JES_PIN_CPU_IRQB));
        if (*stop) return;
        if (sys->dma_stall_cycles != 0u) { /* The console stops the processor while it copies sprites */
            uint32_t n = (sys->dma_stall_cycles < left) ? sys->dma_stall_cycles : left;
            sys->dma_stall_cycles = (uint16_t)(sys->dma_stall_cycles - n);
            left -= n;
            continue;
        }
        uint32_t run = left;
        if ((sys->nmi_delay | *nmi_hold | (uint8_t)sys->nmi_pending) != 0u) { /* In every cycle until it is done */
            if (jes_hw_65c02_step_nmi(sys, nmi_hold)) BUS_CLR(JES_BIT(JES_PIN_CPU_NMIB));
            else                                      BUS_SET(JES_BIT(JES_PIN_CPU_NMIB));
            run = 1u;
        }
        left -= run;
        left += sys->native_unlocked ? jes_bus_cycles_65c02(sys, &d, run, false) : jes_bus_cycles_65c02(sys, &d, run, true);
    }
}

/* Z84C0010 at 5 V (PS017801, 10 MHz column): clock high 40 ns, low 40 ns, period 100 ns. ~MREQ falls 55 ns and ~RD 65 ns
 * after the clock falls. U21, U20, U8 and U9 add 15 ns, the input synchronizer 14 ns. Read data 25 ns before the clock edge
 * that takes it, U19 and the pin add 10 ns. */
#define Z80_HIGH    JES_CLOCKS(46u)
#define Z80_LOW     JES_CLOCKS(54u)
#define Z80_LOOK    JES_CLOCKS(55u) /* Clock rises -> strobes read. With Z80_LOW: 111 ns after the clock fell */
#define Z80_SETUP   JES_CLOCKS(35u) /* D0..7 on -> clock rises: this and one more clock */
#define Z80_PORT    JES_CLOCKS(50u) /* ~IORQ and ~WR of a port access do not fall at exactly the same time */
#define Z80_RELEASE 3u              /* Clock rises -> D0..7 off, in the T-state after the read */

/*
 * One T-state of the Z84C00 that looks at the strobes twice and leaves them plenty of time. True when the Z80 is between two
 * bus cycles afterwards: the strobes are high and D0..7 are not driven. For port accesses, for the end of a slice, and while
 * the Z80 is asked to give up the bus.
 */
static inline __attribute__((always_inline)) bool jes_bus_step_z80(jes_mcp23s17_t *mcp, jes_system_t *sys,
                                                                    jes_z80_bus_state_t *st) {
    BUS_BEGIN;
    const uint32_t clk = JES_BIT(JES_PIN_Z80_CLK);
    jes_hw_z80_send_pending_nmi(mcp, sys);
    if (jes_hw_z80_note_int(st, sys)) BUS_CLR(JES_BIT(JES_PIN_CPU_IRQB));
    else                              BUS_SET(JES_BIT(JES_PIN_CPU_IRQB));

    BUS_SET(clk);
    BUS_WAIT(JES_CLOCKS(125u));
    uint32_t in = BUS_IN();
    bool mreq_n = (in & JES_BIT(JES_PIN_Z80_MREQ_QUAL_N)) != 0u;
    bool iorq_n = (in & JES_BIT(JES_PIN_Z80_IORQ_N)) != 0u;
    bool wr_n   = (in & JES_BIT(JES_PIN_BUS_RW_N)) != 0u;
    if ((!mreq_n && st->prev_mreq_n) || (!iorq_n && st->prev_iorq_n) ||
        (mreq_n && iorq_n && (!st->prev_mreq_n || !st->prev_iorq_n || st->driving_data))) {
        jes_hw_z80_on_clk_high(st, mcp, sys, mreq_n, iorq_n, wr_n, (uint16_t)BUS_ADDR(), (uint8_t)in);
        if (st->driving_data) {
            BUS_DATA_LEVEL(st->latched_read);
            BUS_DATA_OUT(0u, 0xFFu);
        } else {
            BUS_DATA_IN(0xFFu);
        }
    }

    BUS_CLR(clk);
    BUS_WAIT(JES_CLOCKS(134u)); /* ~RD and ~WR are high again before D0..7 are released */
    in = BUS_IN();
    if (jes_hw_z80_on_clk_low_check_idle(st, (in & JES_BIT(JES_PIN_Z80_MREQ_QUAL_N)) != 0u,
                                         (in & JES_BIT(JES_PIN_Z80_IORQ_N)) != 0u)) {
        BUS_DATA_IN(0xFFu);
        return true;
    }
    return false;
}

/*
 * Run the Z84C00 for some T-states, at most `target`. Returns how many. Between them, and before and after, the clock is
 * low, the strobes are high and D0..7 are not driven, so step() can take over at any time. step() is
 * jes_bus_step_z80() for the same Z80.
 *
 * What makes it fast is that it does not look at the strobes when they cannot change. ~MREQ and ~RD fall in T1 and are seen
 * in T2. Then T3 follows, and one more T-state (T4 of an opcode read, or T1 of the next bus cycle) before a strobe can fall
 * again. A write is seen in T3, because ~WR falls in T2, and T1 of the next bus cycle follows. The address is there before
 * the strobes, so the byte is looked up while waiting for them. Port accesses and interrupt acknowledge go on with step().
 */
static inline __attribute__((always_inline)) uint32_t jes_bus_run_z80(jes_mcp23s17_t *mcp, jes_system_t *sys,
                                                                       jes_z80_bus_state_t *st, uint32_t target,
                                                                       bool (*step)(void)) {
    BUS_BEGIN;
    const uint32_t clk     = BUS_KEEP(JES_BIT(JES_PIN_Z80_CLK));
    const uint32_t all8    = BUS_KEEP(0xFFu);
    const uint32_t strobes = JES_BIT(JES_PIN_Z80_MREQ_QUAL_N) | JES_BIT(JES_PIN_Z80_IORQ_N);
    const uint32_t reading = BUS_KEEP(JES_BIT(JES_PIN_Z80_MREQ_QUAL_N) | JES_BIT(JES_PIN_BUS_RW_N));
    int32_t  left = (int32_t)target - 3; /* A read or a write may go on for 3 T-states */
    uint32_t d    = 0u;
    _Static_assert(JES_PIN_Z80_MREQ_QUAL_N == 30u && JES_PIN_Z80_IORQ_N == 31u, "in >= strobes needs the two top bits");

    BUS_DATA_LEVEL(0u);
    jes_map_z80(sys);
    const uintptr_t none = sys->map_none;
    const uintptr_t *const rd = BUS_KEEP_PTR(sys->map_z80.rd);
    jes_hw_z80_send_pending_nmi(mcp, sys);
    if (jes_hw_z80_note_int(st, sys)) BUS_CLR(JES_BIT(JES_PIN_CPU_IRQB));
    else                              BUS_SET(JES_BIT(JES_PIN_CPU_IRQB));

    while (left > 0) {
        BUS_WAIT(Z80_LOW - 2u); /* The jump back to here takes one at least */
        BUS_SET(clk);
        uint32_t  addr  = BUS_ADDR();
        uintptr_t block = rd[addr >> 11];
        uint32_t  v     = *(const uint8_t *)(block + addr);
        BUS_READY(v, 2u);
        BUS_WAIT(Z80_LOOK - 4u);
        uint32_t in = BUS_IN();
        BUS_CLR(clk);
        if (__builtin_expect((in & reading) == JES_BIT(JES_PIN_BUS_RW_N), 1)) {
            if (__builtin_expect(block == none, 0)) v = jes_z80_mem_read(sys, (uint16_t)addr);
            BUS_DATA_OUT(d ^ v, all8);
            d = v;
            BUS_WAIT(Z80_SETUP);
            BUS_SET(clk); /* T3 */
            BUS_WAIT(Z80_HIGH - 1u);
            BUS_CLR(clk);
            BUS_WAIT(Z80_LOW - 1u);
            BUS_SET(clk); /* T4 or T1 */
            BUS_WAIT(Z80_RELEASE - 1u);
            BUS_DATA_IN(all8);
            BUS_WAIT(Z80_HIGH - Z80_RELEASE - 1u);
            BUS_CLR(clk);
            left -= 3;
            BUS_HERE(left);
            continue;
        }
        if (__builtin_expect(in >= strobes, 1)) { /* Both are high */
            left--;
            BUS_HERE(left);
            continue;
        }
        if ((in & JES_BIT(JES_PIN_Z80_MREQ_QUAL_N)) == 0u) {
            jes_z80_write(sys, (uint16_t)addr, (uint8_t)in); /* D0..7 were read together with the strobes */
            BUS_WAIT(Z80_LOW - 1u);
            BUS_SET(clk); /* T1 */
            BUS_WAIT(Z80_HIGH - 1u);
            BUS_CLR(clk);
            left -= 2;
            BUS_HERE(left);
            continue;
        }

        /* ~IORQ */
        BUS_WAIT(Z80_PORT);
        in = BUS_IN();
        jes_hw_z80_on_clk_high(st, mcp, sys, true, false, (in & JES_BIT(JES_PIN_BUS_RW_N)) != 0u, (uint16_t)BUS_ADDR(),
                               (uint8_t)in);
        if (st->driving_data) BUS_DATA_OUT(d ^ st->latched_read, all8);
        BUS_WAIT(Z80_LOW);
        left--;
        bool idle;
        do {
            idle = step();
            left--;
        } while (!idle && left > -19); /* A strobe that is stuck must not stop the console */
        BUS_DATA_LEVEL(0u); /* step() may have left other bits there */
        d = 0u;
        jes_map_z80(sys);   /* A port write can move a bank */
    }
    BUS_WAIT(Z80_LOW); /* step() raises the clock at once */
    return (uint32_t)((int32_t)target - 3 - left);
}

/* Run the Z84C00 for `tstates` T-states. A slice ends between two bus cycles. When that takes a few T-states more, the next
 * slice is shorter. */
static inline __attribute__((always_inline)) void jes_bus_slice_z80(jes_mcp23s17_t *mcp, jes_system_t *sys,
                                                                     jes_z80_bus_state_t *st, uint32_t tstates,
                                                                     bool (*step)(void)) {
    const uint32_t target = jes_hw_z80_budget_for_slice(st, tstates);
    if (target == 0u) return;
    jes_hw_z80_begin_slice(st);

    /* If the Z80 is in the middle of a bus cycle, finish that first. Then most of the slice, then the last T-states one by
     * one. The limit is for a strobe that is stuck. */
    uint32_t t    = 0u;
    bool     idle = false;
    while (!idle && t < target) {
        idle = step();
        t++;
    }
    if (t < target) {
        t += jes_bus_run_z80(mcp, sys, st, target - t, step);
        idle = st->prev_iorq_n;
    }
    while ((t < target || !idle) && t < target + 16u) {
        idle = step();
        t++;
    }
    jes_hw_z80_record_slice_end(st, target, t);
}

/*
 * Run the Z84C00 with Micronix for `tstates` T-states. Like the loop above, with one addition.
 *
 * Micronix needs to know if a read is an instruction fetch: a HALT that is fetched is a system call, one that is loaded is a
 * byte. ~M1 says so, but it is on the slow port expander. The Z80 also shows it in another way. It ends a fetch when the clock
 * rises for T3, and every other read half a clock later. So for the few reads where it matters, the byte for a fetch goes on the bus
 * first. After the rise of T3 ~MREQ tells what it was. If it was no fetch, there is time to change the byte before the clock
 * falls, because this loop makes the clock.
 *
 * It matters for 5 of the 256 byte values, for the fetch behind a prefix, and where the pages are closed (jes_micronix.h).
 * A slice can end in the middle of a bus cycle. That is no problem, because no other processor runs in this mode.
 */
#define Z80_WHICH JES_CLOCKS(85u) /* Clock rises for T3 -> ~MREQ is high again after a fetch: 55 ns, 15 ns, 14 ns as above */

static inline __attribute__((always_inline)) void jes_bus_slice_micronix(jes_mcp23s17_t *mcp, jes_system_t *sys,
                                                                          jes_z80_bus_state_t *st, uint32_t tstates,
                                                                          bool (*step)(void)) {
    BUS_BEGIN;
    jes_micronix_t *const m = sys->mnx;
    const uint32_t clk     = BUS_KEEP(JES_BIT(JES_PIN_Z80_CLK));
    const uint32_t strobes = JES_BIT(JES_PIN_Z80_MREQ_QUAL_N) | JES_BIT(JES_PIN_Z80_IORQ_N);
#define all8 0xFFu        /* Here it is quicker to make it anew: there are not enough registers */
#define IS_NONE(page) (((page) & 1u) != 0u) /* No page has an odd address, only `none` */
    const uint32_t target  = jes_hw_z80_budget_for_slice(st, tstates);
    if (target == 0u) return;
    jes_hw_z80_begin_slice(st);
    st->int_seen |= st->int_ended;
    if (target > 16u) st->int_ended = false; /* After a shorter slice the answer can still be on its way */

    int32_t  left    = (int32_t)target;
    uint32_t d       = 0u;
    uint32_t history = m->history;
    uint32_t prefix  = m->prefix;
    const jes_mnx_map_t *map;
    /* After every call that can change the pages or the interrupts */
#define MNX_AGAIN() do { \
        const bool was_low = st->int_low; \
        map = m->map; \
        if (jes_hw_z80_note_int(st, sys)) { \
            BUS_CLR(JES_BIT(JES_PIN_CPU_IRQB)); \
        } else { \
            BUS_SET(JES_BIT(JES_PIN_CPU_IRQB)); \
            st->int_ended |= was_low; \
        } \
    } while (0)
    BUS_DATA_LEVEL(0u);
    MNX_AGAIN();

    /* Every way through the loop has its own wait at the end, so that a T-state in which nothing happens is short */
    BUS_WAIT(Z80_LOW);
    do {
        BUS_SET(clk);
        const uint32_t  addr = BUS_ADDR();
        const uintptr_t page = map->rd[addr >> 12];
        uint32_t        v    = *(const uint8_t *)(page + addr);
        uint32_t        kind = k_jes_mnx_kind[v];
        BUS_READY(kind, 3u);
        BUS_WAIT(Z80_LOOK - 5u);
        uint32_t in = BUS_IN();
        BUS_CLR(clk);
        BUS_LATER(in, 2u);
        if (__builtin_expect(in >= strobes, 1)) { /* Both are high: nothing happens in a third of all T-states */
            left--;
            BUS_WAIT(Z80_LOW - 5u);
            BUS_LATER(left, 2u);
            continue;
        }
        const bool memory = (in & JES_BIT(JES_PIN_Z80_MREQ_QUAL_N)) == 0u;
        if (__builtin_expect(memory && (in & JES_BIT(JES_PIN_BUS_RW_N)) != 0u, 1)) {
            if (__builtin_expect(!IS_NONE(page) && (kind | prefix) == 0u, 1)) { /* The same byte for every kind of read */
                BUS_DATA_OUT(d ^ v, all8);
                history = history << 16 | addr;
                BUS_WAIT(Z80_SETUP);
                BUS_SET(clk); /* T3 */
                BUS_WAIT(Z80_HIGH - 1u);
                BUS_CLR(clk);
            } else {
                const bool look = IS_NONE(page) || (kind == JES_MNX_KIND_HALT && prefix == 0u);
                uint32_t   other = v;
                if (look) {
                    m->history = history;
                    m->prefix  = (uint8_t)prefix;
                    const uint32_t offer = jes_mnx_offer(m, (uint16_t)addr);
                    v     = offer & 0xFFu;
                    other = offer >> 8;
                }
                BUS_DATA_OUT(d ^ v, all8);
                BUS_WAIT(Z80_SETUP);
                BUS_SET(clk); /* T3: a fetch takes its byte now */
                BUS_WAIT(Z80_WHICH);
                const bool fetch = (BUS_IN() & JES_BIT(JES_PIN_Z80_MREQ_QUAL_N)) != 0u;
                if (!fetch && other != v) {
                    BUS_DATA_OUT(v ^ other, all8);
                    v = other;
                    BUS_WAIT(Z80_SETUP);
                }
                BUS_CLR(clk); /* Every other read takes its byte now */
                if (look) {
                    jes_mnx_took(m, (uint16_t)addr, fetch);
                    history = m->history;
                    prefix  = m->prefix;
                    MNX_AGAIN();
                } else {
                    history = history << 16 | addr;
                    prefix  = jes_mnx_next_prefix(prefix, kind, fetch);
                }
            }
            d = v;
            BUS_WAIT(Z80_LOW - 1u);
            BUS_SET(clk); /* T4 or T1 */
            BUS_WAIT(Z80_RELEASE - 1u);
            BUS_DATA_IN(all8);
            BUS_WAIT(Z80_HIGH - Z80_RELEASE - 1u);
            BUS_CLR(clk);
            left -= 3;
            BUS_WAIT(Z80_LOW - 3u);
            BUS_LATER(left, 2u);
            continue;
        }
        if (memory) {
            const uintptr_t to = map->wr[addr >> 12];
            if (__builtin_expect(!IS_NONE(to), 1)) {
                *(uint8_t *)(to + addr) = (uint8_t)in;
                history = history << 16 | addr;
            } else {
                m->history = history;
                jes_mnx_write_slow(m, (uint16_t)addr, (uint8_t)in);
                history = m->history;
                MNX_AGAIN();
            }
            BUS_WAIT(Z80_LOW - 1u);
            BUS_SET(clk); /* T1 */
            BUS_WAIT(Z80_HIGH - 1u);
            BUS_CLR(clk);
            left -= 2;
            BUS_WAIT(Z80_LOW - 3u);
            BUS_LATER(left, 2u);
            continue;
        }

        /* ~IORQ */
        BUS_WAIT(Z80_PORT);
        const uint32_t now = BUS_IN();
        m->history = history;
        jes_hw_z80_on_clk_high(st, mcp, sys, true, false, (now & JES_BIT(JES_PIN_BUS_RW_N)) != 0u, (uint16_t)BUS_ADDR(),
                               (uint8_t)now);
        if (st->driving_data) BUS_DATA_OUT(d ^ st->latched_read, all8);
        BUS_WAIT(Z80_LOW);
        left--;
        bool idle;
        uint32_t n = 0u;
        do {
            idle = step();
            left--;
        } while (!idle && ++n < 16u); /* A strobe that is stuck must not stop the console */
        BUS_DATA_LEVEL(0u); /* step() may have left other bits there */
        d       = 0u;
        history = m->history;
        prefix  = m->prefix;
        MNX_AGAIN();
        BUS_WAIT(Z80_LOW);
    } while (left > 0);
#undef MNX_AGAIN
#undef IS_NONE
#undef all8
    m->history = history;
    m->prefix  = (uint8_t)prefix;
    jes_hw_z80_record_slice_end(st, target, (uint32_t)((int32_t)target - left));
}

#endif /* JES_BUS_LOOPS_H */
