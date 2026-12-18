#include "cpu_65c02.h"

#define FLAG_C 0x01u
#define FLAG_Z 0x02u
#define FLAG_I 0x04u
#define FLAG_D 0x08u
#define FLAG_B 0x10u
#define FLAG_U 0x20u
#define FLAG_V 0x40u
#define FLAG_N 0x80u

static inline uint8_t rd(jes_system_t *sys, uint16_t addr) {
    return jes_bus_read(sys, addr, false);
}

static inline uint8_t rd_op(jes_system_t *sys, uint16_t addr) {
    return jes_bus_read(sys, addr, true);
}

static inline void wr(jes_system_t *sys, uint16_t addr, uint8_t val) {
    jes_bus_write(sys, addr, val);
}

static inline uint16_t rd16(jes_system_t *sys, uint16_t addr) {
    uint8_t lo = rd(sys, addr);
    uint8_t hi = rd(sys, (uint16_t)(addr + 1u));
    return (uint16_t)lo | ((uint16_t)hi << 8);
}

static inline uint16_t rd16_zp(jes_system_t *sys, uint8_t zp) {
    uint8_t lo = rd(sys, zp);
    uint8_t hi = rd(sys, (uint8_t)(zp + 1u));
    return (uint16_t)lo | ((uint16_t)hi << 8);
}

static inline void push8(cpu_65c02_t *c, jes_system_t *sys, uint8_t v) {
    wr(sys, (uint16_t)(0x0100u | c->sp--), v);
}

static inline uint8_t pull8(cpu_65c02_t *c, jes_system_t *sys) {
    return rd(sys, (uint16_t)(0x0100u | ++c->sp));
}

static inline void push16(cpu_65c02_t *c, jes_system_t *sys, uint16_t v) {
    push8(c, sys, (uint8_t)(v >> 8));
    push8(c, sys, (uint8_t)(v & 0xFFu));
}

static inline uint16_t pull16(cpu_65c02_t *c, jes_system_t *sys) {
    uint8_t lo = pull8(c, sys);
    uint8_t hi = pull8(c, sys);
    return (uint16_t)lo | ((uint16_t)hi << 8);
}

static inline void set_nz(cpu_65c02_t *c, uint8_t v) {
    c->p = (uint8_t)((c->p & ~(FLAG_N | FLAG_Z)) | (v & FLAG_N) | (v == 0 ? FLAG_Z : 0));
}

static void do_adc(cpu_65c02_t *c, uint8_t val) {
    uint16_t cin = (c->p & FLAG_C) ? 1u : 0u;
    if (c->p & FLAG_D) {
        int al = (c->a & 0x0F) + (val & 0x0F) + (int)cin;
        if (al > 9) al += 6;
        int ah = (c->a >> 4) + (val >> 4) + (al > 0x0F ? 1 : 0);
        uint16_t bin = (uint16_t)c->a + val + cin;
        c->p &= ~(FLAG_C | FLAG_V | FLAG_N | FLAG_Z);
        if ((~(c->a ^ val) & (c->a ^ bin)) & 0x80u) c->p |= FLAG_V;
        if (ah > 9) ah += 6;
        if (ah > 0x0F) c->p |= FLAG_C;
        c->a = (uint8_t)(((ah & 0x0F) << 4) | (al & 0x0F));
        set_nz(c, c->a);
    } else {
        uint16_t sum = (uint16_t)c->a + val + cin;
        c->p &= ~(FLAG_C | FLAG_V);
        if (sum > 0xFFu) c->p |= FLAG_C;
        if ((~(c->a ^ val) & (c->a ^ sum)) & 0x80u) c->p |= FLAG_V;
        c->a = (uint8_t)sum;
        set_nz(c, c->a);
    }
}

static void do_sbc(cpu_65c02_t *c, uint8_t val) {
    if (c->p & FLAG_D) {
        int borrow = (c->p & FLAG_C) ? 0 : 1;
        int diff = (int)c->a - (int)val - borrow;
        int al = (c->a & 0x0F) - (val & 0x0F) - borrow;
        int ah = (c->a >> 4) - (val >> 4);
        if (al < 0) { al -= 6; ah--; }
        if (ah < 0) { ah -= 6; }
        c->p &= ~(FLAG_C | FLAG_V);
        if (diff >= 0) c->p |= FLAG_C;
        if (((c->a ^ val) & (c->a ^ (uint8_t)diff)) & 0x80u) c->p |= FLAG_V;
        c->a = (uint8_t)(((ah & 0x0F) << 4) | (al & 0x0F));
        set_nz(c, c->a);
    } else {
        do_adc(c, (uint8_t)~val);
    }
}

static inline void do_cmp(cpu_65c02_t *c, uint8_t reg, uint8_t val) {
    uint16_t d = (uint16_t)reg - val;
    c->p = (uint8_t)((c->p & ~FLAG_C) | (reg >= val ? FLAG_C : 0));
    set_nz(c, (uint8_t)d);
}

void cpu_65c02_reset(cpu_65c02_t *c, jes_system_t *sys) {
    c->a = c->x = c->y = 0;
    c->sp = 0xFD;
    c->p = FLAG_U | FLAG_I;
    c->wai = false;
    c->stp = false;
    c->total_cycles = 7;
    c->pc = rd16(sys, 0xFFFCu);
}

/* Addressing Mode Helpers */
#define IMM()   (c->pc++)
#define ZP()    ((uint16_t)rd(sys, c->pc++))
#define ZPX()   ((uint16_t)(uint8_t)(rd(sys, c->pc++) + c->x))
#define ZPY()   ((uint16_t)(uint8_t)(rd(sys, c->pc++) + c->y))
#define ABS()   (c->pc += 2, rd16(sys, (uint16_t)(c->pc - 2)))
#define ABSX()  (c->pc += 2, (uint16_t)(rd16(sys, (uint16_t)(c->pc - 2)) + c->x))
#define ABSY()  (c->pc += 2, (uint16_t)(rd16(sys, (uint16_t)(c->pc - 2)) + c->y))
#define INDX()  (rd16_zp(sys, (uint8_t)(rd(sys, c->pc++) + c->x)))
#define INDY()  ((uint16_t)(rd16_zp(sys, rd(sys, c->pc++)) + c->y))
#define INDZP() (rd16_zp(sys, rd(sys, c->pc++)))

static uint32_t do_branch(cpu_65c02_t *c, jes_system_t *sys, bool cond) {
    int8_t rel = (int8_t)rd(sys, c->pc++);
    if (!cond) return 2;
    uint16_t old_pc = c->pc;
    c->pc = (uint16_t)(c->pc + rel);
    return ((old_pc ^ c->pc) & 0xFF00u) ? 4u : 3u;
}

uint32_t cpu_65c02_step(cpu_65c02_t *c, jes_system_t *sys) {
    if (sys->dma_stall_cycles > 0) {
        uint32_t st = sys->dma_stall_cycles;
        sys->dma_stall_cycles = 0;
        c->total_cycles += st;
        return st;
    }

    if (c->stp) {
        c->total_cycles += 2;
        return 2;
    }

    if (sys->nmi_delay > 0) {
        if (--sys->nmi_delay == 0) {
            /* Only fire NMI if $2002.7 wasn't already read/suppressed on the race cycle! */
            if ((sys->ppu_status & 0x80u) || sys->native_unlocked) {
                sys->nmi_pending = true;
            }
        }
    }

    /* Hardware NMI (edge-triggered) */
    if (sys->nmi_pending) {
        sys->nmi_pending = false;
        c->wai = false;
        push16(c, sys, c->pc);
        push8(c, sys, (uint8_t)((c->p & ~FLAG_B) | FLAG_U));
        c->p = (uint8_t)((c->p | FLAG_I) & ~FLAG_D); /* W65C02S clears D on interrupt! */
        c->pc = rd16(sys, 0xFFFAu);
        c->total_cycles += 7;
        return 7;
    }

    /* Hardware IRQ (level-sensitive) */
    if (sys->irq_line_low) {
        c->wai = false;
        if ((c->p & FLAG_I) == 0) {
            push16(c, sys, c->pc);
            push8(c, sys, (uint8_t)((c->p & ~FLAG_B) | FLAG_U));
            c->p = (uint8_t)((c->p | FLAG_I) & ~FLAG_D);
            c->pc = rd16(sys, 0xFFFEu);
            c->total_cycles += 7;
            return 7;
        }
    }

    if (c->wai) {
        c->total_cycles += 2;
        return 2;
    }

    uint8_t op = rd_op(sys, c->pc++);
    uint16_t addr;
    uint8_t m;
    uint32_t cyc = 2;

    /* WDC 65C02 Bit Manipulation & Bit-Branch Instructions: RMBx, SMBx, BBRx, BBSx */
    if ((op & 0x0Fu) == 0x07u) {
        uint8_t bit = (uint8_t)(1u << ((op >> 4) & 7u));
        uint16_t zp = ZP();
        uint8_t v = rd(sys, zp);
        v = (op & 0x80u) ? (uint8_t)(v | bit) : (uint8_t)(v & ~bit);
        wr(sys, zp, v);
        c->total_cycles += 5;
        return 5;
    }
    if ((op & 0x0Fu) == 0x0Fu) {
        uint8_t bit = (uint8_t)(1u << ((op >> 4) & 7u));
        uint8_t v = rd(sys, ZP());
        int8_t rel = (int8_t)rd(sys, c->pc++);
        bool take = (op & 0x80u) ? ((v & bit) != 0) : ((v & bit) == 0);
        if (take) c->pc = (uint16_t)(c->pc + rel);
        c->total_cycles += 5;
        return 5;
    }

    switch (op) {
        /* --- Load / Store --- */
        case 0xA9: c->a = rd(sys, IMM());   set_nz(c, c->a); cyc = 2; break;
        case 0xA5: c->a = rd(sys, ZP());    set_nz(c, c->a); cyc = 3; break;
        case 0xB5: c->a = rd(sys, ZPX());   set_nz(c, c->a); cyc = 4; break;
        case 0xAD: c->a = rd(sys, ABS());   set_nz(c, c->a); cyc = 4; break;
        case 0xBD: c->a = rd(sys, ABSX());  set_nz(c, c->a); cyc = 4; break;
        case 0xB9: c->a = rd(sys, ABSY());  set_nz(c, c->a); cyc = 4; break;
        case 0xA1: c->a = rd(sys, INDX());  set_nz(c, c->a); cyc = 6; break;
        case 0xB1: c->a = rd(sys, INDY());  set_nz(c, c->a); cyc = 5; break;
        case 0xB2: c->a = rd(sys, INDZP()); set_nz(c, c->a); cyc = 5; break; /* 65C02 LDA (zp) */

        case 0xA2: c->x = rd(sys, IMM());  set_nz(c, c->x); cyc = 2; break;
        case 0xA6: c->x = rd(sys, ZP());   set_nz(c, c->x); cyc = 3; break;
        case 0xB6: c->x = rd(sys, ZPY());  set_nz(c, c->x); cyc = 4; break;
        case 0xAE: c->x = rd(sys, ABS());  set_nz(c, c->x); cyc = 4; break;
        case 0xBE: c->x = rd(sys, ABSY()); set_nz(c, c->x); cyc = 4; break;

        case 0xA0: c->y = rd(sys, IMM());  set_nz(c, c->y); cyc = 2; break;
        case 0xA4: c->y = rd(sys, ZP());   set_nz(c, c->y); cyc = 3; break;
        case 0xB4: c->y = rd(sys, ZPX());  set_nz(c, c->y); cyc = 4; break;
        case 0xAC: c->y = rd(sys, ABS());  set_nz(c, c->y); cyc = 4; break;
        case 0xBC: c->y = rd(sys, ABSX()); set_nz(c, c->y); cyc = 4; break;

        case 0x85: wr(sys, ZP(), c->a);    cyc = 3; break;
        case 0x95: wr(sys, ZPX(), c->a);   cyc = 4; break;
        case 0x8D: wr(sys, ABS(), c->a);   cyc = 4; break;
        case 0x9D: wr(sys, ABSX(), c->a);  cyc = 5; break;
        case 0x99: wr(sys, ABSY(), c->a);  cyc = 5; break;
        case 0x81: wr(sys, INDX(), c->a);  cyc = 6; break;
        case 0x91: wr(sys, INDY(), c->a);  cyc = 6; break;
        case 0x92: wr(sys, INDZP(), c->a); cyc = 5; break; /* 65C02 STA (zp) */

        case 0x86: wr(sys, ZP(), c->x);    cyc = 3; break;
        case 0x96: wr(sys, ZPY(), c->x);   cyc = 4; break;
        case 0x8E: wr(sys, ABS(), c->x);   cyc = 4; break;

        case 0x84: wr(sys, ZP(), c->y);    cyc = 3; break;
        case 0x94: wr(sys, ZPX(), c->y);   cyc = 4; break;
        case 0x8C: wr(sys, ABS(), c->y);   cyc = 4; break;

        /* 65C02 STZ */
        case 0x64: wr(sys, ZP(), 0);   cyc = 3; break;
        case 0x74: wr(sys, ZPX(), 0);  cyc = 4; break;
        case 0x9C: wr(sys, ABS(), 0);  cyc = 4; break;
        case 0x9E: wr(sys, ABSX(), 0); cyc = 5; break;

        /* --- Register Transfers & Stack --- */
        case 0xAA: c->x = c->a; set_nz(c, c->x); break;
        case 0xA8: c->y = c->a; set_nz(c, c->y); break;
        case 0x8A: c->a = c->x; set_nz(c, c->a); break;
        case 0x98: c->a = c->y; set_nz(c, c->a); break;
        case 0xBA: c->x = c->sp; set_nz(c, c->x); break;
        case 0x9A: c->sp = c->x; break;

        case 0x48: push8(c, sys, c->a); cyc = 3; break;
        case 0x68: c->a = pull8(c, sys); set_nz(c, c->a); cyc = 4; break;
        case 0x08: push8(c, sys, (uint8_t)(c->p | FLAG_B | FLAG_U)); cyc = 3; break;
        case 0x28: c->p = (uint8_t)((pull8(c, sys) & ~FLAG_B) | FLAG_U); cyc = 4; break;
        case 0xDA: push8(c, sys, c->x); cyc = 3; break; /* 65C02 PHX */
        case 0xFA: c->x = pull8(c, sys); set_nz(c, c->x); cyc = 4; break; /* 65C02 PLX */
        case 0x5A: push8(c, sys, c->y); cyc = 3; break; /* 65C02 PHY */
        case 0x7A: c->y = pull8(c, sys); set_nz(c, c->y); cyc = 4; break; /* 65C02 PLY */

        /* --- Logical & BIT / TSB / TRB --- */
        case 0x29: c->a &= rd(sys, IMM());   set_nz(c, c->a); cyc = 2; break;
        case 0x25: c->a &= rd(sys, ZP());    set_nz(c, c->a); cyc = 3; break;
        case 0x35: c->a &= rd(sys, ZPX());   set_nz(c, c->a); cyc = 4; break;
        case 0x2D: c->a &= rd(sys, ABS());   set_nz(c, c->a); cyc = 4; break;
        case 0x3D: c->a &= rd(sys, ABSX());  set_nz(c, c->a); cyc = 4; break;
        case 0x39: c->a &= rd(sys, ABSY());  set_nz(c, c->a); cyc = 4; break;
        case 0x21: c->a &= rd(sys, INDX());  set_nz(c, c->a); cyc = 6; break;
        case 0x31: c->a &= rd(sys, INDY());  set_nz(c, c->a); cyc = 5; break;
        case 0x32: c->a &= rd(sys, INDZP()); set_nz(c, c->a); cyc = 5; break;

        case 0x09: c->a |= rd(sys, IMM());   set_nz(c, c->a); cyc = 2; break;
        case 0x05: c->a |= rd(sys, ZP());    set_nz(c, c->a); cyc = 3; break;
        case 0x15: c->a |= rd(sys, ZPX());   set_nz(c, c->a); cyc = 4; break;
        case 0x0D: c->a |= rd(sys, ABS());   set_nz(c, c->a); cyc = 4; break;
        case 0x1D: c->a |= rd(sys, ABSX());  set_nz(c, c->a); cyc = 4; break;
        case 0x19: c->a |= rd(sys, ABSY());  set_nz(c, c->a); cyc = 4; break;
        case 0x01: c->a |= rd(sys, INDX());  set_nz(c, c->a); cyc = 6; break;
        case 0x11: c->a |= rd(sys, INDY());  set_nz(c, c->a); cyc = 5; break;
        case 0x12: c->a |= rd(sys, INDZP()); set_nz(c, c->a); cyc = 5; break;

        case 0x49: c->a ^= rd(sys, IMM());   set_nz(c, c->a); cyc = 2; break;
        case 0x45: c->a ^= rd(sys, ZP());    set_nz(c, c->a); cyc = 3; break;
        case 0x55: c->a ^= rd(sys, ZPX());   set_nz(c, c->a); cyc = 4; break;
        case 0x4D: c->a ^= rd(sys, ABS());   set_nz(c, c->a); cyc = 4; break;
        case 0x5D: c->a ^= rd(sys, ABSX());  set_nz(c, c->a); cyc = 4; break;
        case 0x59: c->a ^= rd(sys, ABSY());  set_nz(c, c->a); cyc = 4; break;
        case 0x41: c->a ^= rd(sys, INDX());  set_nz(c, c->a); cyc = 6; break;
        case 0x51: c->a ^= rd(sys, INDY());  set_nz(c, c->a); cyc = 5; break;
        case 0x52: c->a ^= rd(sys, INDZP()); set_nz(c, c->a); cyc = 5; break;

        case 0x89: /* 65C02 BIT #imm (modifies Z only!) */
            m = rd(sys, IMM());
            c->p = (uint8_t)((c->p & ~FLAG_Z) | ((c->a & m) == 0 ? FLAG_Z : 0));
            cyc = 2;
            break;
        case 0x24: case 0x34: case 0x2C: case 0x3C:
            addr = (op == 0x24) ? ZP() : (op == 0x34) ? ZPX() : (op == 0x2C) ? ABS() : ABSX();
            m = rd(sys, addr);
            c->p = (uint8_t)((c->p & ~(FLAG_N | FLAG_V | FLAG_Z)) | (m & (FLAG_N | FLAG_V)) | ((c->a & m) == 0 ? FLAG_Z : 0));
            cyc = (op == 0x24) ? 3 : 4;
            break;
        case 0x04: case 0x0C: /* 65C02 TSB */
            addr = (op == 0x04) ? ZP() : ABS();
            m = rd(sys, addr);
            c->p = (uint8_t)((c->p & ~FLAG_Z) | ((c->a & m) == 0 ? FLAG_Z : 0));
            wr(sys, addr, (uint8_t)(m | c->a));
            cyc = (op == 0x04) ? 5 : 6;
            break;
        case 0x14: case 0x1C: /* 65C02 TRB */
            addr = (op == 0x14) ? ZP() : ABS();
            m = rd(sys, addr);
            c->p = (uint8_t)((c->p & ~FLAG_Z) | ((c->a & m) == 0 ? FLAG_Z : 0));
            wr(sys, addr, (uint8_t)(m & ~c->a));
            cyc = (op == 0x14) ? 5 : 6;
            break;

        /* --- Arithmetic & Compares --- */
        case 0x69: do_adc(c, rd(sys, IMM()));   cyc = 2; break;
        case 0x65: do_adc(c, rd(sys, ZP()));    cyc = 3; break;
        case 0x75: do_adc(c, rd(sys, ZPX()));   cyc = 4; break;
        case 0x6D: do_adc(c, rd(sys, ABS()));   cyc = 4; break;
        case 0x7D: do_adc(c, rd(sys, ABSX()));  cyc = 4; break;
        case 0x79: do_adc(c, rd(sys, ABSY()));  cyc = 4; break;
        case 0x61: do_adc(c, rd(sys, INDX()));  cyc = 6; break;
        case 0x71: do_adc(c, rd(sys, INDY()));  cyc = 5; break;
        case 0x72: do_adc(c, rd(sys, INDZP())); cyc = 5; break;

        case 0xE9: do_sbc(c, rd(sys, IMM()));   cyc = 2; break;
        case 0xE5: do_sbc(c, rd(sys, ZP()));    cyc = 3; break;
        case 0xF5: do_sbc(c, rd(sys, ZPX()));   cyc = 4; break;
        case 0xED: do_sbc(c, rd(sys, ABS()));   cyc = 4; break;
        case 0xFD: do_sbc(c, rd(sys, ABSX()));  cyc = 4; break;
        case 0xF9: do_sbc(c, rd(sys, ABSY()));  cyc = 4; break;
        case 0xE1: do_sbc(c, rd(sys, INDX()));  cyc = 6; break;
        case 0xF1: do_sbc(c, rd(sys, INDY()));  cyc = 5; break;
        case 0xF2: do_sbc(c, rd(sys, INDZP())); cyc = 5; break;

        case 0xC9: do_cmp(c, c->a, rd(sys, IMM()));   cyc = 2; break;
        case 0xC5: do_cmp(c, c->a, rd(sys, ZP()));    cyc = 3; break;
        case 0xD5: do_cmp(c, c->a, rd(sys, ZPX()));   cyc = 4; break;
        case 0xCD: do_cmp(c, c->a, rd(sys, ABS()));   cyc = 4; break;
        case 0xDD: do_cmp(c, c->a, rd(sys, ABSX()));  cyc = 4; break;
        case 0xD9: do_cmp(c, c->a, rd(sys, ABSY()));  cyc = 4; break;
        case 0xC1: do_cmp(c, c->a, rd(sys, INDX()));  cyc = 6; break;
        case 0xD1: do_cmp(c, c->a, rd(sys, INDY()));  cyc = 5; break;
        case 0xD2: do_cmp(c, c->a, rd(sys, INDZP())); cyc = 5; break;

        case 0xE0: do_cmp(c, c->x, rd(sys, IMM())); cyc = 2; break;
        case 0xE4: do_cmp(c, c->x, rd(sys, ZP()));  cyc = 3; break;
        case 0xEC: do_cmp(c, c->x, rd(sys, ABS())); cyc = 4; break;

        case 0xC0: do_cmp(c, c->y, rd(sys, IMM())); cyc = 2; break;
        case 0xC4: do_cmp(c, c->y, rd(sys, ZP()));  cyc = 3; break;
        case 0xCC: do_cmp(c, c->y, rd(sys, ABS())); cyc = 4; break;

        /* --- Inc / Dec --- */
        case 0x1A: c->a++; set_nz(c, c->a); break; /* 65C02 INC A */
        case 0x3A: c->a--; set_nz(c, c->a); break; /* 65C02 DEC A */
        case 0xE8: c->x++; set_nz(c, c->x); break;
        case 0xCA: c->x--; set_nz(c, c->x); break;
        case 0xC8: c->y++; set_nz(c, c->y); break;
        case 0x88: c->y--; set_nz(c, c->y); break;

        case 0xE6: case 0xF6: case 0xEE: case 0xFE:
            addr = (op == 0xE6) ? ZP() : (op == 0xF6) ? ZPX() : (op == 0xEE) ? ABS() : ABSX();
            m = rd(sys, addr);
            if (!sys->native_unlocked && addr >= 0x8000u && (m & 0x80u)) wr(sys, addr, m); /* NMOS RMW MMC1 reset */
            m++;
            wr(sys, addr, m);
            set_nz(c, m);
            cyc = (op == 0xE6) ? 5 : (op == 0xFE) ? 7 : 6;
            break;

        case 0xC6: case 0xD6: case 0xCE: case 0xDE:
            addr = (op == 0xC6) ? ZP() : (op == 0xD6) ? ZPX() : (op == 0xCE) ? ABS() : ABSX();
            m = rd(sys, addr);
            if (!sys->native_unlocked && addr >= 0x8000u && (m & 0x80u)) wr(sys, addr, m);
            m--;
            wr(sys, addr, m);
            set_nz(c, m);
            cyc = (op == 0xC6) ? 5 : (op == 0xDE) ? 7 : 6;
            break;

        /* --- Shifts & Rotates --- */
        case 0x0A:
            c->p = (uint8_t)((c->p & ~FLAG_C) | (c->a >> 7));
            c->a <<= 1;
            set_nz(c, c->a);
            break;
        case 0x06: case 0x16: case 0x0E: case 0x1E:
            addr = (op == 0x06) ? ZP() : (op == 0x16) ? ZPX() : (op == 0x0E) ? ABS() : ABSX();
            m = rd(sys, addr);
            c->p = (uint8_t)((c->p & ~FLAG_C) | (m >> 7));
            m <<= 1;
            wr(sys, addr, m);
            set_nz(c, m);
            cyc = (op == 0x06) ? 5 : (op == 0x1E) ? 7 : 6;
            break;

        case 0x4A:
            c->p = (uint8_t)((c->p & ~FLAG_C) | (c->a & 1u));
            c->a >>= 1;
            set_nz(c, c->a);
            break;
        case 0x46: case 0x56: case 0x4E: case 0x5E:
            addr = (op == 0x46) ? ZP() : (op == 0x56) ? ZPX() : (op == 0x4E) ? ABS() : ABSX();
            m = rd(sys, addr);
            c->p = (uint8_t)((c->p & ~FLAG_C) | (m & 1u));
            m >>= 1;
            wr(sys, addr, m);
            set_nz(c, m);
            cyc = (op == 0x46) ? 5 : (op == 0x5E) ? 7 : 6;
            break;

        case 0x2A: {
            uint8_t cin = c->p & FLAG_C;
            c->p = (uint8_t)((c->p & ~FLAG_C) | (c->a >> 7));
            c->a = (uint8_t)((c->a << 1) | cin);
            set_nz(c, c->a);
            break;
        }
        case 0x26: case 0x36: case 0x2E: case 0x3E: {
            addr = (op == 0x26) ? ZP() : (op == 0x36) ? ZPX() : (op == 0x2E) ? ABS() : ABSX();
            m = rd(sys, addr);
            uint8_t cin = c->p & FLAG_C;
            c->p = (uint8_t)((c->p & ~FLAG_C) | (m >> 7));
            m = (uint8_t)((m << 1) | cin);
            wr(sys, addr, m);
            set_nz(c, m);
            cyc = (op == 0x26) ? 5 : (op == 0x3E) ? 7 : 6;
            break;
        }

        case 0x6A: {
            uint8_t cin = (uint8_t)((c->p & FLAG_C) << 7);
            c->p = (uint8_t)((c->p & ~FLAG_C) | (c->a & 1u));
            c->a = (uint8_t)((c->a >> 1) | cin);
            set_nz(c, c->a);
            break;
        }
        case 0x66: case 0x76: case 0x6E: case 0x7E: {
            addr = (op == 0x66) ? ZP() : (op == 0x76) ? ZPX() : (op == 0x6E) ? ABS() : ABSX();
            m = rd(sys, addr);
            uint8_t cin = (uint8_t)((c->p & FLAG_C) << 7);
            c->p = (uint8_t)((c->p & ~FLAG_C) | (m & 1u));
            m = (uint8_t)((m >> 1) | cin);
            wr(sys, addr, m);
            set_nz(c, m);
            cyc = (op == 0x66) ? 5 : (op == 0x7E) ? 7 : 6;
            break;
        }

        /* --- Branches, Jumps & Subroutines --- */
        case 0x80: cyc = do_branch(c, sys, true); break;                    /* 65C02 BRA */
        case 0x10: cyc = do_branch(c, sys, (c->p & FLAG_N) == 0); break;
        case 0x30: cyc = do_branch(c, sys, (c->p & FLAG_N) != 0); break;
        case 0x50: cyc = do_branch(c, sys, (c->p & FLAG_V) == 0); break;
        case 0x70: cyc = do_branch(c, sys, (c->p & FLAG_V) != 0); break;
        case 0x90: cyc = do_branch(c, sys, (c->p & FLAG_C) == 0); break;
        case 0xB0: cyc = do_branch(c, sys, (c->p & FLAG_C) != 0); break;
        case 0xD0: cyc = do_branch(c, sys, (c->p & FLAG_Z) == 0); break;
        case 0xF0: cyc = do_branch(c, sys, (c->p & FLAG_Z) != 0); break;

        case 0x4C: c->pc = ABS(); cyc = 3; break;
        case 0x6C: addr = ABS(); c->pc = rd16(sys, addr); cyc = 6; break; /* 65C02 fixes $xxFF page bug! */
        case 0x7C: addr = ABSX(); c->pc = rd16(sys, addr); cyc = 6; break; /* 65C02 JMP (abs,X) */

        case 0x20:
            addr = ABS();
            push16(c, sys, (uint16_t)(c->pc - 1u));
            c->pc = addr;
            cyc = 6;
            break;
        case 0x60:
            c->pc = (uint16_t)(pull16(c, sys) + 1u);
            cyc = 6;
            break;
        case 0x40:
            c->p = (uint8_t)((pull8(c, sys) & ~FLAG_B) | FLAG_U);
            c->pc = pull16(c, sys);
            cyc = 6;
            break;
        case 0x00: /* BRK */
            c->pc++;
            push16(c, sys, c->pc);
            push8(c, sys, (uint8_t)(c->p | FLAG_B | FLAG_U));
            c->p = (uint8_t)((c->p | FLAG_I) & ~FLAG_D);
            c->pc = rd16(sys, 0xFFFEu);
            cyc = 7;
            break;

        /* --- Flags & Control --- */
        case 0x18: c->p &= ~FLAG_C; break;
        case 0x38: c->p |= FLAG_C;  break;
        case 0x58: c->p &= ~FLAG_I; break;
        case 0x78: c->p |= FLAG_I;  break;
        case 0xB8: c->p &= ~FLAG_V; break;
        case 0xD8: c->p &= ~FLAG_D; break;
        case 0xF8: c->p |= FLAG_D;  break;
        case 0xEA: cyc = 2; break;
        case 0xCB: c->wai = true; cyc = 3; break; /* 65C02 WAI */
        case 0xDB: c->stp = true; cyc = 3; break; /* 65C02 STP */

        /* WDC 65C02 multi-byte undefined opcodes execute cleanly as fast NOPs */
        case 0x02: case 0x22: case 0x42: case 0x62: case 0x82: case 0xC2: case 0xE2:
        case 0x44: case 0x54: case 0xD4: case 0xF4:
            c->pc++;
            cyc = 2;
            break;
        case 0x5C: case 0xDC: case 0xFC:
            c->pc += 2;
            cyc = 4;
            break;
        default:
            cyc = 2;
            break;
    }

    c->total_cycles += cyc;
    return cyc;
}
