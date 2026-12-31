#include "jes_micronix.h"
#include <string.h>

#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#include "pico.h"
#endif
#ifndef __not_in_flash_func
#define __not_in_flash_func(fn) fn
#endif
#ifndef __not_in_flash
#define __not_in_flash(grp)
#endif

/* The five bytes that a read has to look at twice */
const uint8_t __not_in_flash("jes_mnx") k_jes_mnx_kind[256] = {
    [0x76] = JES_MNX_KIND_HALT, [0xCB] = 2u, [0xDD] = 1u, [0xED] = 2u, [0xFD] = 1u,
};

/* Why the MPZ80 traps: one bit is low, as in its status register */
#define TRAP_RESET   0xBFu
#define TRAP_HALT    0xBBu /* A system call */
#define TRAP_INT     0xB7u
#define TRAP_MEMORY  0xF7u
#define TRAP_BYTES   16u   /* The trap ROM answers this many reads, wherever the Z80 reads */

/* Bits of the mask register */
#define MASK_USER_INT  0x04u /* A user task traps instead of being interrupted */
#define MASK_USER_HALT 0x10u
#define MASK_SUPER_INT 0x20u /* No interrupts in task 0 */

/* Rights of a page */
#define PAGE_READ  0x01u
#define PAGE_EXEC  0x02u /* Together with PAGE_READ: write */
#define PAGE_TRAP  0x04u

#define IRQ_NET    2u
#define IRQ_UART   3u /* Port 0 of 3 */
#define IRQ_CLOCK  7u

#define PORT_NET 0x60u /* Data, and one higher the status */

#define DISK_OK          0xFFu
#define DISK_NOT_READY   4u
#define DISK_NO_SECTOR   5u
#define DISK_WRITE_FAULT 8u

static inline bool is_super(const jes_micronix_t *m) { return (m->task & 15u) == 0u; }

/* ============================================================================
 * 8259 interrupt controller
 * ============================================================================ */

/* The line that may interrupt now, or -1. A line that is being served holds back itself and all behind it. */
static int __not_in_flash_func(pic_level)(const jes_mnx_pic_t *p) {
    const uint32_t wanted = p->irr & (uint32_t)~p->imr;
    if (wanted == 0u) return -1;
    for (uint32_t i = 0; i < 8u; i++) {
        const uint32_t line = (p->first + i) & 7u;
        if ((p->isr >> line) & 1u) return -1;
        if ((wanted >> line) & 1u) return (int)line;
    }
    return -1;
}

static void __not_in_flash_func(pic_command)(jes_mnx_pic_t *p, uint8_t v) {
    if (v & 0x10u) { /* ICW1 */
        p->icw1  = v;
        p->state = 1u;
        p->first = p->irr = p->isr = 0u;
        p->poll  = false;
    } else if (v & 0x08u) { /* OCW3 */
        p->ocw3 = v;
        if (v & 0x04u) p->poll = true;
    } else { /* OCW2 */
        uint32_t line = v & 7u;
        if ((v & 0x40u) == 0u) { /* The one that is being served */
            uint32_t i = 0u;
            while (i < 8u && ((p->isr >> ((p->first + i) & 7u)) & 1u) == 0u) i++;
            if (i == 8u) return;
            line = (p->first + i) & 7u;
        }
        if (v & 0x20u) p->isr &= (uint8_t)~(1u << line); /* End of interrupt */
        if ((v & 0x80u) && (v & 0x60u)) p->first = (line + 1u) & 7u;
    }
}

static void __not_in_flash_func(pic_data)(jes_mnx_pic_t *p, uint8_t v) {
    switch (p->state) {
        case 1u:
            p->icw2  = v;
            p->state = !(p->icw1 & 2u) ? 2u : (p->icw1 & 1u) ? 3u : 0u;
            break;
        case 2u: p->state = (p->icw1 & 1u) ? 3u : 0u; break; /* ICW3 */
        case 3u: p->state = 0u; break;                       /* ICW4 */
        default: p->imr = v; break;
    }
}

static uint8_t __not_in_flash_func(pic_read)(jes_mnx_pic_t *p) {
    if (p->poll) {
        const int line = pic_level(p);
        p->poll = false;
        if (line < 0) return 0u;
        p->irr &= (uint8_t)~(1u << line);
        return (uint8_t)(0x80u | (uint32_t)line);
    }
    if ((p->ocw3 & 2u) == 0u) return 0u;
    return (p->ocw3 & 1u) ? p->isr : p->irr;
}

static inline void set_irq(jes_micronix_t *m, uint32_t line, bool on) {
    if (on) m->pic.irr |= (uint8_t)(1u << line);
    else    m->pic.irr &= (uint8_t)~(1u << line);
}

/* The network card holds its line until everything is read, whatever happens to the request in the controller */
static inline void net_line(jes_micronix_t *m) { set_irq(m, IRQ_NET, jes_net_wants(&m->net)); }

/* ============================================================================
 * MPZ80 processor card
 * ============================================================================ */

/* After every change of the task, the traps or the interrupts */
static void __not_in_flash_func(update)(jes_micronix_t *m) {
    const bool super  = is_super(m);
    const bool wanted = pic_level(&m->pic) >= 0;
    const bool to_trap = wanted && !super && (m->mask & MASK_USER_INT);
    const bool busy = m->trap_left != 0u || m->delay != 0u || m->vector_left != 0u || m->fault || to_trap ||
                      (m->task & 0xF0u) != 0u; /* Memory above 1 MB: there is only the boot ROM */
    m->map      = busy ? &m->closed : &m->maps[m->task & 15u];
    m->int_line = wanted && m->trap_left == 0u && m->delay == 0u && !(m->mask & (super ? MASK_SUPER_INT : MASK_USER_INT));
}

/* The pointers behind one map register */
static void __not_in_flash_func(set_page)(jes_micronix_t *m, uint32_t task, uint32_t page) {
    const uint8_t  *reg    = &m->pages[task << 5 | page << 1];
    const uint8_t   rights = reg[1];
    const uintptr_t at     = (uintptr_t)m->ram + ((uintptr_t)reg[0] << 12) - ((uintptr_t)page << 12);
    uintptr_t rd = m->none, wr = m->none;
    if (task == 0u) {
        if (page != 0u) rd = wr = at;
    } else if ((rights & PAGE_TRAP) == 0u && (rights & PAGE_READ)) {
        rd = at;
        if (rights & PAGE_EXEC) wr = at;
    }
    m->maps[task].rd[page] = rd;
    m->maps[task].wr[page] = wr;
}

static uint8_t __not_in_flash_func(phys_read)(const jes_micronix_t *m, uint32_t addr) {
    if (addr < JES_MNX_RAM_SIZE) return m->ram[addr];
    if (addr >> 12 == 0xFF0u) return m->rom_l1[addr & 0xFFFu];
    return 0xFFu;
}

static uint32_t __not_in_flash_func(phys_read24)(const jes_micronix_t *m, uint32_t addr) {
    return phys_read(m, addr) | (uint32_t)phys_read(m, addr + 1u) << 8 | (uint32_t)phys_read(m, addr + 2u) << 16;
}

static void __not_in_flash_func(phys_write)(jes_micronix_t *m, uint32_t addr, uint8_t v) {
    if (addr < JES_MNX_RAM_SIZE) m->ram[addr] = v;
}

/* The top digits of the last two addresses */
static inline uint8_t last_pages(const jes_micronix_t *m) {
    return (uint8_t)(((m->history >> 12) & 0x0Fu) << 4 | m->history >> 28);
}

typedef struct {
    uint8_t v;
    bool    fault;
} look_t;

/* What is at this address. Changes nothing. */
static look_t __not_in_flash_func(look)(const jes_micronix_t *m, uint32_t task, uint16_t addr, bool fetch) {
    const uint32_t low = task & 15u;
    look_t r = { 0xFFu, false };
    if (low == 0u && addr < 0x1000u) { /* The card itself */
        if (addr < 0x400u) {
            r.v = m->local[addr];
        } else if (addr < 0x600u) {
            switch (addr & 3u) {
                case 0u: r.v = last_pages(m); break;
                case 1u: r.v = 0u; break;
                case 2u: r.v = m->switches; break;
                default: r.v = m->trap_why; break;
            }
        } else if (addr >= 0x800u && addr < 0xC00u) {
            r.v = m->rom[(m->rom_high ? 0x400u : 0u) + (addr - 0x800u)];
        }
        return r;
    }
    const uint8_t *reg  = &m->pages[low << 5 | (uint32_t)(addr >> 12) << 1];
    const uint32_t phys = (task & 0xF0u) << 16 | (uint32_t)reg[0] << 12 | (addr & 0xFFFu);
    if (low == 0u) {
        r.v = phys_read(m, phys);
    } else if (reg[1] & (fetch ? (PAGE_READ | PAGE_EXEC) : PAGE_READ)) {
        r.v     = phys_read(m, phys);
        r.fault = (reg[1] & PAGE_TRAP) != 0u;
    } else {
        r.fault = true;
    }
    return r;
}

static void __not_in_flash_func(note_fault)(jes_micronix_t *m) {
    m->fault       = true;
    m->fault_pages = last_pages(m);
    m->count_faults++;
}

/* From here the trap ROM answers, and it is task 0 */
static void __not_in_flash_func(enter_trap)(jes_micronix_t *m, uint8_t why, uint8_t left) {
    m->task      = 0u;
    m->trap_why  = why;
    m->trap_left = left;
    m->delay     = 0u;
    m->rom_high  = true;
}

static inline uint8_t trap_byte(const jes_micronix_t *m, uint32_t left) {
    return m->rom[(m->rom_high ? 0x7F0u : 0x3F0u) + TRAP_BYTES - 1u - left];
}

/* A user task wants to be interrupted by a trap, and there is an interrupt */
static inline bool int_trap(const jes_micronix_t *m) {
    return !is_super(m) && (m->mask & MASK_USER_INT) && pic_level(&m->pic) >= 0;
}

uint32_t __not_in_flash_func(jes_mnx_offer)(jes_micronix_t *m, uint16_t addr) {
    uint8_t fetch, data;
    if (m->trap_left != 0u) {
        fetch = data = trap_byte(m, m->trap_left);
    } else if (m->vector_left != 0u) {
        fetch = data = m->vector[2u - m->vector_left];
    } else {
        data = look(m, m->task, addr, false).v;
        if (m->prefix == 0u && m->delay == 0u && (m->fault || int_trap(m))) {
            fetch = m->rom[0x7F0]; /* The first byte of the trap */
        } else {
            const uint32_t task = (m->delay == 1u) ? m->next_task : m->task;
            fetch = look(m, task, addr, true).v;
            if (fetch == 0x76u && m->prefix == 0u && ((task & 15u) == 0u || (m->mask & MASK_USER_HALT))) {
                fetch = 0x00u; /* The Z80 never sees the HALT */
            }
        }
    }
    m->offer_fetch = fetch;
    m->offer_data  = data;
    return fetch | (uint32_t)data << 8;
}

static void __not_in_flash_func(took)(jes_micronix_t *m, uint16_t addr, bool fetch) {
    if (m->trap_left != 0u) {
        m->trap_left--;
        m->prefix = 0u;
        return;
    }
    if (m->vector_left != 0u) {
        if (--m->vector_left == 0u) m->pic.isr |= m->vector_bit;
        return;
    }
    if (fetch && m->prefix == 0u && m->delay == 0u) {
        if (m->fault) {
            m->fault = false;
            m->history = (uint32_t)(m->fault_pages >> 4) << 12 | (uint32_t)(m->fault_pages & 15u) << 28;
            enter_trap(m, TRAP_MEMORY, TRAP_BYTES - 2u);
            return;
        }
        if (int_trap(m)) {
            enter_trap(m, TRAP_INT, TRAP_BYTES - 2u);
            return;
        }
    }
    if (fetch && m->delay != 0u && --m->delay == 0u) m->task = m->next_task;

    const look_t r = look(m, m->task, addr, fetch);
    const bool super = is_super(m);
    if (!super || addr >= 0x1000u) m->history = m->history << 16 | addr;
    if (r.fault) note_fault(m);
    if (fetch && r.v == 0x76u && m->prefix == 0u) {
        if (super) {
            m->stopped = true;
        } else if (m->mask & MASK_USER_HALT) {
            m->count_calls++;
            enter_trap(m, TRAP_HALT, TRAP_BYTES - 1u);
            return;
        }
    }
    m->prefix = (uint8_t)jes_mnx_next_prefix(m->prefix, k_jes_mnx_kind[m->offer_fetch], fetch);
}

void __not_in_flash_func(jes_mnx_took)(jes_micronix_t *m, uint16_t addr, bool fetch) {
    took(m, addr, fetch);
    update(m);
}

void __not_in_flash_func(jes_mnx_write_slow)(jes_micronix_t *m, uint16_t addr, uint8_t v) {
    const uint32_t task = m->task & 15u;
    if (task == 0u && addr < 0x1000u) {
        if (addr < 0x400u) {
            m->local[addr] = v;
        } else if (addr < 0x600u) {
            if ((addr & 3u) == 2u) { /* The task changes with the eighth instruction fetch from now */
                m->next_task = v;
                m->delay     = 8u;
                m->rom_high  = true;
                update(m);
            } else if ((addr & 3u) == 3u) {
                m->mask = v;
                update(m);
            } /* 0 and 1: digits on the front panel */
        } else if (addr < 0x800u) {
            const uint32_t reg = addr & 0x1FFu;
            m->pages[reg] = v;
            set_page(m, reg >> 5, (reg >> 1) & 15u);
        }
        return;
    }
    const uint8_t *reg  = &m->pages[task << 5 | (uint32_t)(addr >> 12) << 1];
    const uint32_t phys = (uint32_t)(m->task & 0xF0u) << 16 | (uint32_t)reg[0] << 12 | (addr & 0xFFFu);
    const bool allowed  = task == 0u || (reg[1] & (PAGE_READ | PAGE_EXEC)) == (PAGE_READ | PAGE_EXEC);
    m->history = m->history << 16 | addr;
    if (allowed) phys_write(m, phys, v);
    if (task != 0u && (!allowed || (reg[1] & PAGE_TRAP))) {
        note_fault(m);
        update(m);
    }
}

/* ============================================================================
 * HD-DMA hard disk controller
 * ============================================================================ */

static uint8_t __not_in_flash_func(disk_transfer)(jes_micronix_t *m, bool write, const uint8_t *cmd, uint32_t dma) {
    const uint32_t cylinder = cmd[7] | (uint32_t)cmd[8] << 8;
    if (cylinder >= m->cylinders || cmd[9] >= m->heads || cmd[10] >= m->sectors) return DISK_NO_SECTOR;
    const uint32_t sector = (cylinder * m->heads + cmd[9]) * m->sectors + cmd[10];
    const bool     direct = dma + JES_MNX_SECTOR <= JES_MNX_RAM_SIZE;
    uint8_t       *buf    = direct ? m->ram + dma : m->sector_buf;
    if (write) {
        m->count_writes++;
        if (!direct) {
            for (uint32_t i = 0; i < JES_MNX_SECTOR; i++) buf[i] = phys_read(m, dma + i);
        }
        return m->host.disk(m->host.user, true, sector, buf) ? DISK_OK : DISK_WRITE_FAULT;
    }
    m->count_reads++;
    if (!m->host.disk(m->host.user, false, sector, buf)) return DISK_NO_SECTOR;
    if (!direct) {
        for (uint32_t i = 0; i < JES_MNX_SECTOR; i++) phys_write(m, dma + i, buf[i]);
    }
    return DISK_OK;
}

/* A write to port 55: do the command that the channel points to, then go on to the next one */
static void __not_in_flash_func(disk_attention)(jes_micronix_t *m) {
    set_irq(m, m->disk_irq, false);
    if (m->disk_reset) {
        m->disk_reset = false;
        m->channel    = phys_read24(m, 0x50u);
    }
    const uint32_t at = m->channel;
    uint8_t cmd[16];
    for (uint32_t i = 0; i < 16u; i++) cmd[i] = phys_read(m, at + i);
    m->channel = phys_read24(m, at + 13u);

    const uint32_t dma   = cmd[4] | (uint32_t)cmd[5] << 8 | (uint32_t)cmd[6] << 16;
    const uint32_t steps = cmd[1] | (uint32_t)cmd[2] << 8;
    const uint32_t head  = (((cmd[3] & 0x1Cu) >> 2) ^ 7u) | ((cmd[3] & 0x40u) ? 0u : 8u);
    const bool     there = (cmd[0] & 3u) == 0u && m->cylinders != 0u; /* One drive */
    uint8_t status = DISK_OK;
    if (!there) {
        status = (cmd[11] == 5u) ? 0xE6u : 0xA0u;
    } else {
        if (cmd[0] & 0x10u) m->cylinder = (m->cylinder > steps) ? m->cylinder - steps : 0u;
        else                m->cylinder += steps;
        switch (cmd[11]) {
            case 0u: status = disk_transfer(m, false, cmd, dma); break;
            case 1u: status = disk_transfer(m, true, cmd, dma); break;
            case 2u: /* The header of the sector that comes by next */
                if (head >= m->heads || m->cylinder >= m->cylinders) {
                    status = DISK_NOT_READY;
                } else {
                    const uint8_t id[8] = { 0xA1u, 0xFEu, (uint8_t)m->cylinder, (uint8_t)(m->cylinder >> 8), (uint8_t)head,
                                            (uint8_t)(m->next_id % m->sectors), 0u, 0u };
                    m->next_id = (uint8_t)((m->next_id + 1u) % m->sectors);
                    for (uint32_t i = 0; i < 8u; i++) phys_write(m, dma + i, id[i]);
                }
                break;
            case 3u: status = DISK_WRITE_FAULT; break; /* No formatting here */
            case 4u: m->disk_int = (cmd[8] & 0x80u) != 0u; break;
            case 5u: status = (uint8_t)(0xE2u | (m->cylinder != 0u ? 1u : 0u)); break;
            case 6u: break;
            default: status = 0xA0u; break;
        }
    }
    phys_write(m, at + 12u, status);
    if (m->disk_int && there) set_irq(m, m->disk_irq, true);
}

/* ============================================================================
 * MultIO: ports 48..4F, four groups of them
 * ============================================================================ */

static void __not_in_flash_func(uart_int)(jes_micronix_t *m, uint32_t n) {
    jes_mnx_uart_t *u   = &m->uart[n];
    const uint8_t   was = u->inti;
    if ((u->inte & 1u) && (u->lsr & 1u))                         u->inti = 4u;
    else if ((u->inte & 2u) && (u->lsr & 0x20u) && !u->tx_noted) u->inti = 2u;
    else                                                         u->inti = 1u;
    if (was != u->inti) set_irq(m, IRQ_UART + n, u->inti != 1u);
}

static uint8_t __not_in_flash_func(uart_in)(jes_micronix_t *m, uint32_t n, uint32_t reg) {
    jes_mnx_uart_t *u = &m->uart[n];
    switch (reg) {
        case 0u:
            if (u->lcr & 0x80u) return u->dll;
            if ((u->lsr & 1u) == 0u) return 0u;
            u->lsr &= (uint8_t)~1u;
            uart_int(m, n);
            return u->rx;
        case 1u: return (u->lcr & 0x80u) ? u->dlm : u->inte;
        case 2u: {
            const uint8_t v = u->inti;
            if (v == 2u) { /* Reading it is the answer to "the transmitter is empty" */
                u->inti     = 1u;
                u->tx_noted = true;
                set_irq(m, IRQ_UART + n, false);
            }
            return v;
        }
        case 3u: return u->lcr;
        case 4u: return u->mcr;
        case 5u: return u->lsr;
        case 6u: return 0xB0u; /* The other side is there */
        default: return 0u;
    }
}

static void __not_in_flash_func(uart_out)(jes_micronix_t *m, uint32_t n, uint32_t reg, uint8_t v) {
    jes_mnx_uart_t *u = &m->uart[n];
    switch (reg) {
        case 0u:
            if (u->lcr & 0x80u) {
                u->dll = v;
                return;
            }
            u->tx_done_us = m->now_us + 87u; /* A character at 115200 baud */
            u->sending    = true;
            u->tx_noted   = false;
            u->lsr       &= (uint8_t)~0x20u;
            if (u->mcr & 0x10u) { /* Loopback */
                u->rx   = v;
                u->lsr |= 1u;
            } else {
                m->host.tx(m->host.user, n, v);
            }
            break;
        case 1u:
            if (u->lcr & 0x80u) {
                u->dlm = v;
                return;
            }
            if ((v & 2u) && (u->lsr & 0x20u)) u->tx_noted = false;
            u->inte = v;
            break;
        case 3u: u->lcr = v; return;
        case 4u: u->mcr = v; return;
        default: return;
    }
    uart_int(m, n);
}

/* A serial clock chip: bit 1 shifts, bit 5 is the strobe, bits 2..4 say what to do */
static void __not_in_flash_func(clock_out)(jes_micronix_t *m, uint8_t v) {
    const uint8_t was = m->clock_reg;
    m->clock_reg = v;
    if ((v ^ was) & 0x1Cu) return;
    if ((was & 0x20u) && !(v & 0x20u)) {
        switch (v & 0x1Cu) {
            case 0x04u: m->clock_bit = 0u; break;
            case 0x10u: m->tick_us = 1000000u / 64u; break;
            case 0x14u: m->tick_us = 1000000u / 256u; break;
            case 0x18u: m->tick_us = 1000000u / 2048u; break;
            case 0x1Cu: m->tick_us = 1000000u / 32u; break;
            default: break;
        }
        if (v & 0x10u) m->tick_next_us = m->now_us + m->tick_us;
    }
    if ((was & 2u) && !(v & 2u)) m->clock_bit = (uint8_t)((m->clock_bit + 1u) % 40u);
}

uint8_t __not_in_flash_func(jes_mnx_in)(jes_micronix_t *m, uint16_t port) {
    const uint32_t p = port & 0xFFu, reg = p & 7u;
    uint8_t v = 0u;
    m->prefix = 0u;
    if (p == 0x24u) return 0u; /* The SCSI card of a newer Decision: nothing on its bus */
    if (p == PORT_NET + 1u) return jes_net_status(&m->net);
    if (p == PORT_NET) {
        v = jes_net_read(&m->net);
        net_line(m);
        update(m);
        return v;
    }
    if (p < 0x48u || p > 0x4Fu) return 0xFFu;
    if (m->group != 0u) {
        v = uart_in(m, m->group - 1u, reg);
    } else {
        switch (reg) {
            case 1u: v = 0xFFu; break; /* A MultIO and not a Wunderbus */
            case 2u:
                set_irq(m, IRQ_CLOCK, false);
                v = (m->clock[m->clock_bit >> 3] >> (m->clock_bit & 7u)) & 1u;
                break;
            case 4u: v = pic_read(&m->pic); net_line(m); break;
            case 5u: v = m->pic.imr; break;
            default: break;
        }
    }
    update(m);
    return v;
}

void __not_in_flash_func(jes_mnx_out)(jes_micronix_t *m, uint16_t port, uint8_t v) {
    const uint32_t p = port & 0xFFu, reg = p & 7u;
    m->prefix = 0u;
    if (p == 0x54u) {
        m->disk_reset = true;
    } else if (p == 0x55u) {
        disk_attention(m);
    } else if (p == PORT_NET) {
        jes_net_write(&m->net, v);
        net_line(m);
    } else if (p == 0x4Fu) {
        m->group = v & 3u;
    } else if (p >= 0x48u && p < 0x4Fu) {
        if (m->group != 0u)  uart_out(m, m->group - 1u, reg, v);
        else if (reg == 2u)  clock_out(m, v);
        else if (reg == 4u)  { pic_command(&m->pic, v); net_line(m); }
        else if (reg == 5u)  pic_data(&m->pic, v);
    }
    update(m);
}

/* The 8259 answers with CALL nn. The Z80 reads nn like two bytes of the program. */
uint8_t __not_in_flash_func(jes_mnx_int_ack)(jes_micronix_t *m) {
    const int line = pic_level(&m->pic);
    m->prefix = 0u;
    if (line < 0) return 0xFFu;
    const uint32_t at = (uint32_t)m->pic.icw2 << 8 | ((m->pic.icw1 & 0xE0u) + (uint32_t)line * ((m->pic.icw1 & 4u) ? 4u : 8u));
    m->pic.irr    &= (uint8_t)~(1u << line);
    net_line(m);
    m->vector[0]   = (uint8_t)at;
    m->vector[1]   = (uint8_t)(at >> 8);
    m->vector_left = 2u;
    m->vector_bit  = (uint8_t)(1u << line);
    update(m);
    return 0xCDu;
}

void __not_in_flash_func(jes_mnx_poll)(jes_micronix_t *m, uint32_t now_us) {
    m->now_us = now_us;
    /* A tick waits until Micronix has taken the one before. Then none gets lost while the disk is busy. */
    if (m->tick_us != 0u && (int32_t)(now_us - m->tick_next_us) >= 0 && ((m->pic.irr >> IRQ_CLOCK) & 1u) == 0u) {
        m->tick_next_us += m->tick_us;
        if (now_us - m->tick_next_us > 1000000u && (int32_t)(now_us - m->tick_next_us) > 0) {
            m->tick_next_us = now_us + m->tick_us; /* After a pause */
        }
        set_irq(m, IRQ_CLOCK, true);
    }
    for (uint32_t i = 0; i < 3u; i++) {
        jes_mnx_uart_t *u = &m->uart[i];
        if (u->sending && (int32_t)(now_us - u->tx_done_us) >= 0) {
            u->sending = false;
            u->lsr    |= 0x20u;
            uart_int(m, i);
        }
        if ((u->lsr & 1u) == 0u && (u->mcr & 0x10u) == 0u) {
            const int c = m->host.rx(m->host.user, i);
            if (c >= 0) {
                u->rx   = (uint8_t)c;
                u->lsr |= 1u;
                uart_int(m, i);
            }
        }
    }
    net_line(m); /* The wire brings something at any time */
    update(m);
}

/* ============================================================================
 * Start
 * ============================================================================ */

void jes_mnx_init(jes_micronix_t *m, uint8_t *ram, const void *anything, const jes_mnx_host_t *host) {
    memset(m, 0, sizeof(*m));
    m->ram  = ram;
    m->none = (uintptr_t)anything | 1u;
    m->host = *host;
    jes_net_init(&m->net, ram + JES_MNX_RAM_SIZE);
    for (uint32_t i = 0; i < JES_MNX_PAGES; i++) m->closed.rd[i] = m->closed.wr[i] = m->none;
    m->map = &m->closed;
}

bool jes_mnx_load(jes_micronix_t *m, const uint8_t *header, size_t size, uint64_t file_size) {
    if (size < JES_MNX_HEADER_SIZE || memcmp(header, "JESMNX\x1A\x01", 8) != 0) return false;
    const uint32_t cylinders = header[8] | (uint32_t)header[9] << 8, heads = header[10], sectors = header[11];
    if (cylinders == 0u || heads == 0u || heads > 16u || sectors == 0u || header[12] > 7u) return false;
    if (file_size < JES_MNX_HEADER_SIZE + (uint64_t)cylinders * heads * sectors * JES_MNX_SECTOR) return false;
    m->cylinders = cylinders;
    m->heads     = (uint8_t)heads;
    m->sectors   = (uint8_t)sectors;
    m->disk_irq  = header[12];
    m->switches  = header[13];
    m->time_at   = header[48] | (uint32_t)header[49] << 8 | (uint32_t)header[50] << 16 | (uint32_t)header[51] << 24;
    if (m->time_at % JES_MNX_SECTOR > JES_MNX_SECTOR - 4u) return false;
    memcpy(m->title, header + 16, sizeof(m->title) - 1u);
    m->title[sizeof(m->title) - 1u] = '\0';
    memcpy(m->rom, header + 0x800, sizeof(m->rom));
    memcpy(m->rom_l1, header + 0x1000, sizeof(m->rom_l1));
    return true;
}

void jes_mnx_reset(jes_micronix_t *m) {
    memset(m->ram, 0, JES_MNX_RAM_SIZE);
    memset(m->pages, 0, sizeof(m->pages));
    memset(m->local, 0, sizeof(m->local));
    memset(m->uart, 0, sizeof(m->uart));
    memset(&m->pic, 0, sizeof(m->pic));
    m->history = 0u;
    m->prefix  = m->task = m->next_task = m->mask = m->delay = m->vector_left = 0u;
    m->fault   = m->rom_high = m->stopped = m->disk_int = false;
    m->trap_left  = TRAP_BYTES - 1u; /* The first 16 reads come from the ROM */
    m->trap_why   = TRAP_RESET;
    m->disk_reset = true;
    m->tick_us    = 0u;
    jes_net_reset(&m->net);
    m->group = m->clock_reg = m->clock_bit = 0u;
    m->channel = m->cylinder = 0u;
    m->count_calls = m->count_faults = m->count_reads = m->count_writes = 0u;
    for (uint32_t i = 0; i < 3u; i++) {
        m->uart[i].lsr  = 0x20u;
        m->uart[i].inti = 1u;
    }
    for (uint32_t i = 0; i < 256u; i++) set_page(m, i >> 4, i & 15u);
    update(m);
}

static uint8_t bcd(uint32_t v) { return (uint8_t)((v / 10u % 10u) << 4 | v % 10u); }

/* The clock chip does not know the year. Micronix takes the year of its last change of the disk, and one more if the date
 * would be older than that. So the disk has to get the time as well. It has the upper 16 bits first. */
void jes_mnx_set_time(jes_micronix_t *m, uint32_t seconds) {
    uint8_t *at = &m->sector_buf[m->time_at % JES_MNX_SECTOR];
    if (m->time_at != 0u && m->host.disk(m->host.user, false, m->time_at / JES_MNX_SECTOR, m->sector_buf)) {
        if (seconds == 0u) {
            seconds = ((uint32_t)at[1] << 24 | (uint32_t)at[0] << 16 | (uint32_t)at[3] << 8 | at[2]) + 1u;
        } else {
            at[0] = (uint8_t)(seconds >> 16);
            at[1] = (uint8_t)(seconds >> 24);
            at[2] = (uint8_t)seconds;
            at[3] = (uint8_t)(seconds >> 8);
            (void)m->host.disk(m->host.user, true, m->time_at / JES_MNX_SECTOR, m->sector_buf);
        }
    }
    uint32_t days = seconds / 86400u, rest = seconds % 86400u;
    m->clock[0] = bcd(rest % 60u);
    m->clock[1] = bcd(rest / 60u % 60u);
    m->clock[2] = bcd(rest / 3600u);
    const uint32_t weekday = (days + 4u) % 7u; /* 0 = Sunday, and 1970 began on a Thursday */
    static const uint8_t k_days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    uint32_t year = 1970u, month = 0u;
    for (;; year++) {
        const uint32_t n = (year % 4u == 0u && (year % 100u != 0u || year % 400u == 0u)) ? 366u : 365u;
        if (days < n) {
            while (days >= k_days[month] + (uint32_t)(month == 1u && n == 366u)) {
                days -= k_days[month] + (uint32_t)(month == 1u && n == 366u);
                month++;
            }
            break;
        }
        days -= n;
    }
    m->clock[3] = bcd(days + 1u);
    m->clock[4] = (uint8_t)(month << 4 | weekday);
}
