#include "cpu_z80.h"
#include "jes_micronix.h"
#include <string.h>

/* Z80 Flag Bits: S(7) Z(6) Y(5) H(4) X(3) P/V(2) N(1) C(0) */
#define Z80_CF 0x01u
#define Z80_NF 0x02u
#define Z80_PF 0x04u
#define Z80_VF 0x04u
#define Z80_HF 0x10u
#define Z80_ZF 0x40u
#define Z80_SF 0x80u

static uint8_t szp_table[256];
static bool    tables_ready = false;

static void init_z80_tables(void) {
    if (tables_ready) return;
    for (int i = 0; i < 256; i++) {
        uint8_t f = (uint8_t)(i & (Z80_SF | 0x28u));
        if (i == 0) f |= Z80_ZF;
        int bits = 0;
        for (int b = 0; b < 8; b++) bits += (i >> b) & 1;
        if ((bits & 1) == 0) f |= Z80_PF;
        szp_table[i] = f;
    }
    tables_ready = true;
}

static inline uint16_t get_af(const cpu_z80_t *c) { return ((uint16_t)c->a << 8) | c->f; }
static inline uint16_t get_bc(const cpu_z80_t *c) { return ((uint16_t)c->b << 8) | c->c; }
static inline uint16_t get_de(const cpu_z80_t *c) { return ((uint16_t)c->d << 8) | c->e; }
static inline uint16_t get_hl(const cpu_z80_t *c) { return ((uint16_t)c->h << 8) | c->l; }

static inline void set_af(cpu_z80_t *c, uint16_t v) { c->a = (uint8_t)(v >> 8); c->f = (uint8_t)v; }
static inline void set_bc(cpu_z80_t *c, uint16_t v) { c->b = (uint8_t)(v >> 8); c->c = (uint8_t)v; }
static inline void set_de(cpu_z80_t *c, uint16_t v) { c->d = (uint8_t)(v >> 8); c->e = (uint8_t)v; }
static inline void set_hl(cpu_z80_t *c, uint16_t v) { c->h = (uint8_t)(v >> 8); c->l = (uint8_t)v; }

static inline uint8_t rd8(jes_system_t *sys, uint16_t a) {
    return jes_z80_mem_read(sys, a);
}
static inline void wr8(jes_system_t *sys, uint16_t a, uint8_t v) {
    jes_z80_mem_write(sys, a, v);
}
static inline uint16_t rd16(jes_system_t *sys, uint16_t a) {
    uint8_t lo = rd8(sys, a);
    uint8_t hi = rd8(sys, (uint16_t)(a + 1u));
    return (uint16_t)lo | ((uint16_t)hi << 8);
}
static inline void wr16(jes_system_t *sys, uint16_t a, uint16_t v) {
    wr8(sys, a, (uint8_t)(v & 0xFFu));
    wr8(sys, (uint16_t)(a + 1u), (uint8_t)(v >> 8));
}
static inline uint8_t fetch8(cpu_z80_t *c, jes_system_t *sys) {
    return rd8(sys, c->pc++);
}
/* The first byte of an instruction, and the byte after a prefix */
static inline uint8_t fetch_op(cpu_z80_t *c, jes_system_t *sys) {
    return jes_z80_mem_fetch(sys, c->pc++);
}
static inline uint16_t fetch16(cpu_z80_t *c, jes_system_t *sys) {
    uint8_t lo = fetch8(c, sys);
    uint8_t hi = fetch8(c, sys);
    return (uint16_t)lo | ((uint16_t)hi << 8);
}
static inline void push16(cpu_z80_t *c, jes_system_t *sys, uint16_t v) {
    wr8(sys, --c->sp, (uint8_t)(v >> 8)); /* The Z80 writes the upper half first */
    wr8(sys, --c->sp, (uint8_t)v);
}
static inline uint16_t pop16(cpu_z80_t *c, jes_system_t *sys) {
    uint16_t v = rd16(sys, c->sp);
    c->sp = (uint16_t)(c->sp + 2u);
    return v;
}
static inline void inc_r(cpu_z80_t *c) {
    c->r = (uint8_t)((c->r & 0x80u) | ((c->r + 1u) & 0x7Fu));
}

/* --- ALU Helpers --- */
static inline uint8_t alu_inc8(cpu_z80_t *c, uint8_t v) {
    uint8_t res = (uint8_t)(v + 1u);
    c->f = (uint8_t)((c->f & Z80_CF)
         | (res & (Z80_SF | 0x28u))
         | (res == 0 ? Z80_ZF : 0)
         | ((v & 0x0Fu) == 0x0Fu ? Z80_HF : 0)
         | (v == 0x7Fu ? Z80_VF : 0));
    return res;
}

static inline uint8_t alu_dec8(cpu_z80_t *c, uint8_t v) {
    uint8_t res = (uint8_t)(v - 1u);
    c->f = (uint8_t)((c->f & Z80_CF) | Z80_NF
         | (res & (Z80_SF | 0x28u))
         | (res == 0 ? Z80_ZF : 0)
         | ((v & 0x0Fu) == 0x00u ? Z80_HF : 0)
         | (v == 0x80u ? Z80_VF : 0));
    return res;
}

static inline void alu_add8(cpu_z80_t *c, uint8_t v, uint8_t cy) {
    uint16_t sum = (uint16_t)c->a + (uint16_t)v + cy;
    uint8_t res = (uint8_t)sum;
    uint8_t ovf = (uint8_t)((~(c->a ^ v) & (c->a ^ res) & 0x80u) ? Z80_VF : 0);
    c->f = (uint8_t)((res & (Z80_SF | 0x28u))
         | (res == 0 ? Z80_ZF : 0)
         | (((c->a & 0x0Fu) + (v & 0x0Fu) + cy) > 0x0Fu ? Z80_HF : 0)
         | ovf
         | (sum > 0xFFu ? Z80_CF : 0));
    c->a = res;
}

static inline void alu_sub8(cpu_z80_t *c, uint8_t v, uint8_t cy, bool store) {
    int16_t diff = (int16_t)c->a - (int16_t)v - (int16_t)cy;
    uint8_t res = (uint8_t)diff;
    uint8_t ovf = (uint8_t)(((c->a ^ v) & (c->a ^ res) & 0x80u) ? Z80_VF : 0);
    c->f = (uint8_t)(Z80_NF
         | (res & (Z80_SF | 0x28u))
         | (res == 0 ? Z80_ZF : 0)
         | (((int)(c->a & 0x0Fu) - (int)(v & 0x0Fu) - (int)cy) < 0 ? Z80_HF : 0)
         | ovf
         | (diff < 0 ? Z80_CF : 0));
    if (store) c->a = res;
}

static inline void alu_op8(cpu_z80_t *c, uint8_t op, uint8_t v) {
    switch (op & 7u) {
        case 0: alu_add8(c, v, 0); break;
        case 1: alu_add8(c, v, (uint8_t)(c->f & Z80_CF)); break;
        case 2: alu_sub8(c, v, 0, true); break;
        case 3: alu_sub8(c, v, (uint8_t)(c->f & Z80_CF), true); break;
        case 4: c->a &= v; c->f = (uint8_t)(szp_table[c->a] | Z80_HF); break;
        case 5: c->a ^= v; c->f = szp_table[c->a]; break;
        case 6: c->a |= v; c->f = szp_table[c->a]; break;
        case 7: alu_sub8(c, v, 0, false); break;
    }
}

static inline uint16_t alu_add16(cpu_z80_t *c, uint16_t a, uint16_t b) {
    uint32_t sum = (uint32_t)a + (uint32_t)b;
    c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF))
         | (((sum >> 8) & 0x28u))
         | (((a & 0x0FFFu) + (b & 0x0FFFu)) > 0x0FFFu ? Z80_HF : 0)
         | (sum > 0xFFFFu ? Z80_CF : 0));
    return (uint16_t)sum;
}

static inline uint8_t cb_shift_op(cpu_z80_t *c, uint8_t op, uint8_t v) {
    uint8_t cy = 0, res = v;
    switch (op & 7u) {
        case 0: cy = v >> 7; res = (uint8_t)((v << 1) | cy); break;                 /* RLC */
        case 1: cy = v & 1u; res = (uint8_t)((v >> 1) | (cy << 7)); break;          /* RRC */
        case 2: cy = v >> 7; res = (uint8_t)((v << 1) | (c->f & Z80_CF)); break;    /* RL  */
        case 3: cy = v & 1u; res = (uint8_t)((v >> 1) | ((c->f & Z80_CF) << 7)); break; /* RR */
        case 4: cy = v >> 7; res = (uint8_t)(v << 1); break;                        /* SLA */
        case 5: cy = v & 1u; res = (uint8_t)((v >> 1) | (v & 0x80u)); break;        /* SRA */
        case 6: cy = v >> 7; res = (uint8_t)((v << 1) | 1u); break;                 /* SLL */
        case 7: cy = v & 1u; res = (uint8_t)(v >> 1); break;                        /* SRL */
    }
    c->f = (uint8_t)(szp_table[res] | cy);
    return res;
}

static inline bool check_cc(const cpu_z80_t *c, uint8_t cc) {
    switch (cc & 7u) {
        case 0: return (c->f & Z80_ZF) == 0; /* NZ */
        case 1: return (c->f & Z80_ZF) != 0; /* Z  */
        case 2: return (c->f & Z80_CF) == 0; /* NC */
        case 3: return (c->f & Z80_CF) != 0; /* C  */
        case 4: return (c->f & Z80_PF) == 0; /* PO */
        case 5: return (c->f & Z80_PF) != 0; /* PE */
        case 6: return (c->f & Z80_SF) == 0; /* P  */
        case 7: return (c->f & Z80_SF) != 0; /* M  */
    }
    return false;
}

static uint8_t read_reg8(const cpu_z80_t *c, jes_system_t *sys, uint8_t idx, uint16_t hl_addr, bool has_disp, int8_t disp) {
    switch (idx & 7u) {
        case 0: return c->b;
        case 1: return c->c;
        case 2: return c->d;
        case 3: return c->e;
        case 4: return has_disp ? c->h : (uint8_t)(hl_addr >> 8);
        case 5: return has_disp ? c->l : (uint8_t)(hl_addr & 0xFFu);
        case 6: return rd8(sys, has_disp ? (uint16_t)(hl_addr + disp) : hl_addr);
        case 7: return c->a;
    }
    return 0;
}

static void write_reg8(cpu_z80_t *c, jes_system_t *sys, uint8_t idx, uint8_t v, uint16_t *hl_reg, bool has_disp, int8_t disp) {
    switch (idx & 7u) {
        case 0: c->b = v; break;
        case 1: c->c = v; break;
        case 2: c->d = v; break;
        case 3: c->e = v; break;
        case 4:
            if (has_disp) c->h = v;
            else *hl_reg = (uint16_t)((*hl_reg & 0x00FFu) | ((uint16_t)v << 8));
            break;
        case 5:
            if (has_disp) c->l = v;
            else *hl_reg = (uint16_t)((*hl_reg & 0xFF00u) | v);
            break;
        case 6:
            wr8(sys, has_disp ? (uint16_t)(*hl_reg + disp) : *hl_reg, v);
            break;
        case 7: c->a = v; break;
    }
}

void cpu_z80_reset(cpu_z80_t *cpu) {
    init_z80_tables();
    uint64_t prev_t = cpu->total_tstates;
    memset(cpu, 0, sizeof(*cpu));
    cpu->pc = 0x0000;
    cpu->sp = 0xDFF0;
    cpu->a  = 0xFF;
    cpu->f  = 0xFF;
    cpu->total_tstates = prev_t;
}

static uint32_t exec_cb(cpu_z80_t *c, jes_system_t *sys, bool indexed, uint16_t idx_base) {
    int8_t disp = indexed ? (int8_t)fetch8(c, sys) : 0;
    uint8_t op = indexed ? fetch8(c, sys) : fetch_op(c, sys); /* Behind DD CB d it is a plain read */
    if (!indexed) inc_r(c);

    uint16_t ea = indexed ? (uint16_t)(idx_base + disp) : get_hl(c);
    uint8_t r = op & 7u;
    uint8_t v = indexed ? rd8(sys, ea) : read_reg8(c, sys, r, ea, false, 0);

    uint8_t grp = op >> 6;
    uint8_t b = (op >> 3) & 7u;

    if (grp == 0) {
        uint8_t res = cb_shift_op(c, b, v);
        if (indexed) {
            wr8(sys, ea, res);
            if (r != 6) {
                uint16_t dummy = get_hl(c);
                write_reg8(c, sys, r, res, &dummy, true, 0);
            }
            return 23;
        } else {
            uint16_t hl = get_hl(c);
            write_reg8(c, sys, r, res, &hl, false, 0);
            set_hl(c, hl);
            return (r == 6) ? 15 : 8;
        }
    } else if (grp == 1) { /* BIT b, r */
        bool zero = (v & (1u << b)) == 0;
        c->f = (uint8_t)((c->f & Z80_CF) | Z80_HF
             | (zero ? (Z80_ZF | Z80_PF) : ((b == 7) ? Z80_SF : 0)));
        return indexed ? 20 : ((r == 6) ? 12 : 8);
    } else { /* RES / SET */
        uint8_t res = (grp == 2) ? (uint8_t)(v & ~(1u << b)) : (uint8_t)(v | (1u << b));
        if (indexed) {
            wr8(sys, ea, res);
            if (r != 6) {
                uint16_t dummy = get_hl(c);
                write_reg8(c, sys, r, res, &dummy, true, 0);
            }
            return 23;
        } else {
            uint16_t hl = get_hl(c);
            write_reg8(c, sys, r, res, &hl, false, 0);
            set_hl(c, hl);
            return (r == 6) ? 15 : 8;
        }
    }
}

static uint32_t exec_ed(cpu_z80_t *c, jes_system_t *sys) {
    uint8_t op = fetch_op(c, sys);
    inc_r(c);

    switch (op) {
        /* 16-bit IN r,(C) and OUT (C),r */
        case 0x40: case 0x48: case 0x50: case 0x58: case 0x60: case 0x68: case 0x70: case 0x78: {
            uint8_t r = (op >> 3) & 7u;
            uint8_t v = jes_z80_io_read(sys, get_bc(c));
            c->f = (uint8_t)((c->f & Z80_CF) | szp_table[v]);
            if (r != 6) {
                uint16_t hl = get_hl(c);
                write_reg8(c, sys, r, v, &hl, false, 0);
                set_hl(c, hl);
            }
            return 12;
        }
        case 0x41: case 0x49: case 0x51: case 0x59: case 0x61: case 0x69: case 0x71: case 0x79: {
            uint8_t r = (op >> 3) & 7u;
            uint8_t v = (r == 6) ? 0 : read_reg8(c, sys, r, get_hl(c), false, 0);
            jes_z80_io_write(sys, get_bc(c), v);
            return 12;
        }
        /* SBC HL, rr / ADC HL, rr */
        case 0x42: case 0x52: case 0x62: case 0x72:
        case 0x4A: case 0x5A: case 0x6A: case 0x7A: {
            uint8_t rr_id = (op >> 4) & 3u;
            uint16_t rr = (rr_id == 0) ? get_bc(c) : (rr_id == 1) ? get_de(c) : (rr_id == 2) ? get_hl(c) : c->sp;
            uint16_t hl = get_hl(c);
            uint32_t cy = c->f & Z80_CF;
            if (op & 0x08u) { /* ADC HL, rr */
                uint32_t sum = (uint32_t)hl + (uint32_t)rr + cy;
                uint16_t res = (uint16_t)sum;
                uint8_t ovf = ((~(hl ^ rr) & (hl ^ res) & 0x8000u) != 0) ? Z80_VF : 0;
                c->f = (uint8_t)(((res >> 8) & (Z80_SF | 0x28u))
                     | (res == 0 ? Z80_ZF : 0)
                     | (((hl & 0x0FFFu) + (rr & 0x0FFFu) + cy) > 0x0FFFu ? Z80_HF : 0)
                     | ovf | (sum > 0xFFFFu ? Z80_CF : 0));
                set_hl(c, res);
            } else { /* SBC HL, rr */
                int32_t diff = (int32_t)hl - (int32_t)rr - (int32_t)cy;
                uint16_t res = (uint16_t)diff;
                uint8_t ovf = (((hl ^ rr) & (hl ^ res) & 0x8000u) != 0) ? Z80_VF : 0;
                c->f = (uint8_t)(Z80_NF | ((res >> 8) & (Z80_SF | 0x28u))
                     | (res == 0 ? Z80_ZF : 0)
                     | (((int)(hl & 0x0FFFu) - (int)(rr & 0x0FFFu) - (int)cy) < 0 ? Z80_HF : 0)
                     | ovf | (diff < 0 ? Z80_CF : 0));
                set_hl(c, res);
            }
            return 15;
        }
        /* LD (nn), rr & LD rr, (nn) */
        case 0x43: wr16(sys, fetch16(c, sys), get_bc(c)); return 20;
        case 0x53: wr16(sys, fetch16(c, sys), get_de(c)); return 20;
        case 0x63: wr16(sys, fetch16(c, sys), get_hl(c)); return 20;
        case 0x73: wr16(sys, fetch16(c, sys), c->sp);     return 20;
        case 0x4B: set_bc(c, rd16(sys, fetch16(c, sys))); return 20;
        case 0x5B: set_de(c, rd16(sys, fetch16(c, sys))); return 20;
        case 0x6B: set_hl(c, rd16(sys, fetch16(c, sys))); return 20;
        case 0x7B: c->sp = rd16(sys, fetch16(c, sys));    return 20;

        /* NEG */
        case 0x44: case 0x4C: case 0x54: case 0x5C: case 0x64: case 0x6C: case 0x74: case 0x7C: {
            uint8_t v = c->a;
            c->a = 0;
            alu_sub8(c, v, 0, true);
            return 8;
        }
        /* RETN / RETI */
        case 0x45: case 0x55: case 0x65: case 0x75:
        case 0x4D: case 0x5D: case 0x6D: case 0x7D:
            c->iff1 = c->iff2;
            c->pc = pop16(c, sys);
            return 14;

        /* IM 0 / 1 / 2 */
        case 0x46: case 0x4E: case 0x66: case 0x6E: c->im = 0; return 8;
        case 0x56: case 0x76:                       c->im = 1; return 8;
        case 0x5E: case 0x7E:                       c->im = 2; return 8;

        case 0x47: c->i = c->a; return 9;
        case 0x4F: c->r = c->a; return 9;
        case 0x57:
            c->a = c->i;
            c->f = (uint8_t)((c->f & Z80_CF) | (c->a & (Z80_SF | 0x28u)) | (c->a == 0 ? Z80_ZF : 0) | (c->iff2 ? Z80_VF : 0));
            return 9;
        case 0x5F:
            c->a = c->r;
            c->f = (uint8_t)((c->f & Z80_CF) | (c->a & (Z80_SF | 0x28u)) | (c->a == 0 ? Z80_ZF : 0) | (c->iff2 ? Z80_VF : 0));
            return 9;

        /* RRD / RLD */
        case 0x67: { /* RRD */
            uint16_t hl = get_hl(c);
            uint8_t m = rd8(sys, hl);
            wr8(sys, hl, (uint8_t)((m >> 4) | ((c->a & 0x0Fu) << 4)));
            c->a = (uint8_t)((c->a & 0xF0u) | (m & 0x0Fu));
            c->f = (uint8_t)((c->f & Z80_CF) | szp_table[c->a]);
            return 18;
        }
        case 0x6F: { /* RLD */
            uint16_t hl = get_hl(c);
            uint8_t m = rd8(sys, hl);
            wr8(sys, hl, (uint8_t)((m << 4) | (c->a & 0x0Fu)));
            c->a = (uint8_t)((c->a & 0xF0u) | (m >> 4));
            c->f = (uint8_t)((c->f & Z80_CF) | szp_table[c->a]);
            return 18;
        }

        /* Block Memory: LDI, LDD, LDIR, LDDR */
        case 0xA0: case 0xA8: case 0xB0: case 0xB8: {
            int step = (op & 0x08u) ? -1 : 1;
            uint16_t hl = get_hl(c), de = get_de(c), bc = get_bc(c);
            uint8_t v = rd8(sys, hl);
            wr8(sys, de, v);
            set_hl(c, (uint16_t)(hl + step));
            set_de(c, (uint16_t)(de + step));
            bc--;
            set_bc(c, bc);
            c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_CF)) | (bc != 0 ? Z80_VF : 0));
            if ((op & 0x10u) && bc != 0) {
                c->pc = (uint16_t)(c->pc - 2u);
                return 21;
            }
            return 16;
        }

        /* Block Compare: CPI, CPD, CPIR, CPDR */
        case 0xA1: case 0xA9: case 0xB1: case 0xB9: {
            int step = (op & 0x08u) ? -1 : 1;
            uint16_t hl = get_hl(c), bc = get_bc(c);
            uint8_t v = rd8(sys, hl);
            uint8_t res = (uint8_t)(c->a - v);
            set_hl(c, (uint16_t)(hl + step));
            bc--;
            set_bc(c, bc);
            c->f = (uint8_t)((c->f & Z80_CF) | Z80_NF
                 | (res & Z80_SF) | (res == 0 ? Z80_ZF : 0)
                 | ((c->a & 0x0Fu) < (v & 0x0Fu) ? Z80_HF : 0)
                 | (bc != 0 ? Z80_VF : 0));
            if ((op & 0x10u) && bc != 0 && res != 0) {
                c->pc = (uint16_t)(c->pc - 2u);
                return 21;
            }
            return 16;
        }

        /* Block I/O Input: INI, IND, INIR, INDR */
        case 0xA2: case 0xAA: case 0xB2: case 0xBA: {
            int step = (op & 0x08u) ? -1 : 1;
            uint16_t hl = get_hl(c);
            uint8_t v = jes_z80_io_read(sys, get_bc(c));
            wr8(sys, hl, v);
            set_hl(c, (uint16_t)(hl + step));
            c->b--;
            c->f = (uint8_t)(Z80_NF | (c->b == 0 ? Z80_ZF : 0));
            if ((op & 0x10u) && c->b != 0) {
                c->pc = (uint16_t)(c->pc - 2u);
                return 21;
            }
            return 16;
        }

        /* Block I/O Output: OUTI, OUTD, OTIR, OTDR */
        case 0xA3: case 0xAB: case 0xB3: case 0xBB: {
            int step = (op & 0x08u) ? -1 : 1;
            uint16_t hl = get_hl(c);
            uint8_t v = rd8(sys, hl);
            c->b--;
            jes_z80_io_write(sys, get_bc(c), v);
            set_hl(c, (uint16_t)(hl + step));
            c->f = (uint8_t)(Z80_NF | (c->b == 0 ? Z80_ZF : 0));
            if ((op & 0x10u) && c->b != 0) {
                c->pc = (uint16_t)(c->pc - 2u);
                return 21;
            }
            return 16;
        }

        default:
            return 8;
    }
}

uint32_t cpu_z80_step(cpu_z80_t *c, jes_system_t *sys) {
    sys->z80_bus_active = true;

    /* 0. Hardware Reset request from 65C02 or cold boot */
    if (sys->z80_reset_req) {
        sys->z80_reset_req = false;
        cpu_z80_reset(c);
    }

    /* 1. Non-Maskable Interrupt (/NMI -> $0066) */
    if (sys->z80_nmi_pending) {
        sys->z80_nmi_pending = false;
        c->halted = false;
        c->ei_delay = false;
        c->iff1 = false;
        inc_r(c);
        push16(c, sys, c->pc);
        c->pc = 0x0066;
        c->total_tstates += 11;
        sys->z80_bus_active = false;
        return 11;
    }

    /* 2. Maskable Interrupt (/INT -> $0038 in IM 0/1, vector table in IM 2) */
    bool irq_line = sys->z80_int_pending
                 || ((sys->cpu_mode == JES_CPU_MODE_Z80_SOLO || sys->cpu_mode == JES_CPU_MODE_SMS)
                     && sys->irq_line_low)
                 || (sys->cpu_mode == JES_CPU_MODE_MICRONIX && sys->mnx->int_line);
    if (c->iff1 && !c->ei_delay && irq_line) {
        sys->z80_int_pending = false;
        c->halted = false;
        c->iff1 = false;
        c->iff2 = false;
        inc_r(c);
        if (sys->cpu_mode == JES_CPU_MODE_MICRONIX && c->im == 0) { /* The 8259 puts CALL nn on the bus */
            uint32_t to = c->pc;
            if (jes_mnx_int_ack(sys->mnx) == 0xCDu) {
                to = rd8(sys, c->pc);
                to |= (uint32_t)rd8(sys, c->pc) << 8;
                push16(c, sys, c->pc);
            }
            c->pc = (uint16_t)to;
            c->total_tstates += 19;
            sys->z80_bus_active = false;
            return 19;
        }
        push16(c, sys, c->pc);
        uint32_t ts = 13;
        if (c->im == 2) {
            uint16_t vec_addr = ((uint16_t)c->i << 8) | 0xFFu;
            c->pc = rd16(sys, vec_addr);
            ts = 19;
        } else {
            c->pc = 0x0038;
        }
        c->total_tstates += ts;
        sys->z80_bus_active = false;
        return ts;
    }

    c->ei_delay = false;

    if (c->halted) {
        inc_r(c);
        c->total_tstates += 4;
        sys->z80_bus_active = false;
        return 4;
    }

    /* 3. Optional DD (IX) / FD (IY) Index Prefix Loop */
    uint8_t op = fetch_op(c, sys);
    inc_r(c);

    bool indexed = false;
    bool use_iy  = false;
    uint32_t prefix_ts = 0;

    while (op == 0xDDu || op == 0xFDu) {
        indexed = true;
        use_iy  = (op == 0xFDu);
        prefix_ts += 4;
        op = fetch_op(c, sys);
        inc_r(c);
    }

    if (op == 0xEDu) {
        uint32_t ts = prefix_ts + exec_ed(c, sys);
        c->total_tstates += ts;
        sys->z80_bus_active = false;
        return ts;
    }

    uint16_t hl_like = indexed ? (use_iy ? c->iy : c->ix) : get_hl(c);
    if (op == 0xCBu) {
        uint32_t ts = prefix_ts + exec_cb(c, sys, indexed, hl_like);
        c->total_tstates += ts;
        sys->z80_bus_active = false;
        return ts;
    }

    uint32_t ts = 4;

    /* Group 0x40..0x7F: 8-bit LD r, r' and HALT */
    if ((op & 0xC0u) == 0x40u) {
        if (op == 0x76u) {
            c->halted = true;
            ts = 4;
        } else {
            uint8_t dst = (op >> 3) & 7u;
            uint8_t src = op & 7u;
            bool uses_mem = indexed && (dst == 6 || src == 6);
            int8_t disp = uses_mem ? (int8_t)fetch8(c, sys) : 0;
            uint8_t v = read_reg8(c, sys, src, hl_like, uses_mem, disp);
            write_reg8(c, sys, dst, v, &hl_like, uses_mem, disp);
            ts = uses_mem ? 15 : ((dst == 6 || src == 6) ? 7 : 4);
        }
    }
    /* Group 0x80..0xBF: 8-bit ALU A, r */
    else if ((op & 0xC0u) == 0x80u) {
        uint8_t alu = (op >> 3) & 7u;
        uint8_t src = op & 7u;
        bool uses_mem = indexed && (src == 6);
        int8_t disp = uses_mem ? (int8_t)fetch8(c, sys) : 0;
        uint8_t v = read_reg8(c, sys, src, hl_like, uses_mem, disp);
        alu_op8(c, alu, v);
        ts = uses_mem ? 15 : ((src == 6) ? 7 : 4);
    }
    else {
        switch (op) {
            case 0x00: ts = 4; break; /* NOP */
            case 0x08: { /* EX AF, AF' */
                uint8_t ta = c->a, tf = c->f;
                c->a = c->a2; c->f = c->f2;
                c->a2 = ta;   c->f2 = tf;
                ts = 4;
                break;
            }
            case 0x10: { /* DJNZ e */
                int8_t rel = (int8_t)fetch8(c, sys);
                c->b--;
                if (c->b != 0) { c->pc = (uint16_t)(c->pc + rel); ts = 13; }
                else ts = 8;
                break;
            }
            case 0x18: { /* JR e */
                int8_t rel = (int8_t)fetch8(c, sys);
                c->pc = (uint16_t)(c->pc + rel);
                ts = 12;
                break;
            }
            case 0x20: case 0x28: case 0x30: case 0x38: { /* JR cc, e */
                int8_t rel = (int8_t)fetch8(c, sys);
                if (check_cc(c, (op >> 3) & 3u)) { c->pc = (uint16_t)(c->pc + rel); ts = 12; }
                else ts = 7;
                break;
            }

            /* 16-bit LD rr, nn */
            case 0x01: set_bc(c, fetch16(c, sys)); ts = 10; break;
            case 0x11: set_de(c, fetch16(c, sys)); ts = 10; break;
            case 0x21: hl_like = fetch16(c, sys);  ts = 10; break;
            case 0x31: c->sp   = fetch16(c, sys);  ts = 10; break;

            /* ADD HL/IX/IY, rr */
            case 0x09: hl_like = alu_add16(c, hl_like, get_bc(c)); ts = 11; break;
            case 0x19: hl_like = alu_add16(c, hl_like, get_de(c)); ts = 11; break;
            case 0x29: hl_like = alu_add16(c, hl_like, hl_like);   ts = 11; break;
            case 0x39: hl_like = alu_add16(c, hl_like, c->sp);     ts = 11; break;

            /* Indirect loads */
            case 0x02: wr8(sys, get_bc(c), c->a); ts = 7; break;
            case 0x12: wr8(sys, get_de(c), c->a); ts = 7; break;
            case 0x0A: c->a = rd8(sys, get_bc(c)); ts = 7; break;
            case 0x1A: c->a = rd8(sys, get_de(c)); ts = 7; break;
            case 0x22: wr16(sys, fetch16(c, sys), hl_like); ts = 16; break;
            case 0x2A: hl_like = rd16(sys, fetch16(c, sys)); ts = 16; break;
            case 0x32: wr8(sys, fetch16(c, sys), c->a); ts = 13; break;
            case 0x3A: c->a = rd8(sys, fetch16(c, sys)); ts = 13; break;

            /* 16-bit INC / DEC rr */
            case 0x03: set_bc(c, (uint16_t)(get_bc(c) + 1u)); ts = 6; break;
            case 0x13: set_de(c, (uint16_t)(get_de(c) + 1u)); ts = 6; break;
            case 0x23: hl_like = (uint16_t)(hl_like + 1u);    ts = 6; break;
            case 0x33: c->sp   = (uint16_t)(c->sp + 1u);      ts = 6; break;
            case 0x0B: set_bc(c, (uint16_t)(get_bc(c) - 1u)); ts = 6; break;
            case 0x1B: set_de(c, (uint16_t)(get_de(c) - 1u)); ts = 6; break;
            case 0x2B: hl_like = (uint16_t)(hl_like - 1u);    ts = 6; break;
            case 0x3B: c->sp   = (uint16_t)(c->sp - 1u);      ts = 6; break;

            /* 8-bit INC r / DEC r / LD r, n */
            case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x34: case 0x3C: {
                uint8_t r = (op >> 3) & 7u;
                bool uses_mem = indexed && (r == 6);
                int8_t disp = uses_mem ? (int8_t)fetch8(c, sys) : 0;
                uint8_t v = alu_inc8(c, read_reg8(c, sys, r, hl_like, uses_mem, disp));
                write_reg8(c, sys, r, v, &hl_like, uses_mem, disp);
                ts = uses_mem ? 19 : ((r == 6) ? 11 : 4);
                break;
            }
            case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x3D: {
                uint8_t r = (op >> 3) & 7u;
                bool uses_mem = indexed && (r == 6);
                int8_t disp = uses_mem ? (int8_t)fetch8(c, sys) : 0;
                uint8_t v = alu_dec8(c, read_reg8(c, sys, r, hl_like, uses_mem, disp));
                write_reg8(c, sys, r, v, &hl_like, uses_mem, disp);
                ts = uses_mem ? 19 : ((r == 6) ? 11 : 4);
                break;
            }
            case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x36: case 0x3E: {
                uint8_t r = (op >> 3) & 7u;
                bool uses_mem = indexed && (r == 6);
                int8_t disp = uses_mem ? (int8_t)fetch8(c, sys) : 0;
                uint8_t imm = fetch8(c, sys);
                write_reg8(c, sys, r, imm, &hl_like, uses_mem, disp);
                ts = uses_mem ? 15 : ((r == 6) ? 10 : 7);
                break;
            }

            /* Accumulator Rotates & Misc */
            case 0x07: { /* RLCA */
                uint8_t cy = c->a >> 7;
                c->a = (uint8_t)((c->a << 1) | cy);
                c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF)) | (c->a & 0x28u) | cy);
                ts = 4;
                break;
            }
            case 0x0F: { /* RRCA */
                uint8_t cy = c->a & 1u;
                c->a = (uint8_t)((c->a >> 1) | (cy << 7));
                c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF)) | (c->a & 0x28u) | cy);
                ts = 4;
                break;
            }
            case 0x17: { /* RLA */
                uint8_t cy = c->a >> 7;
                c->a = (uint8_t)((c->a << 1) | (c->f & Z80_CF));
                c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF)) | (c->a & 0x28u) | cy);
                ts = 4;
                break;
            }
            case 0x1F: { /* RRA */
                uint8_t cy = c->a & 1u;
                c->a = (uint8_t)((c->a >> 1) | ((c->f & Z80_CF) << 7));
                c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF)) | (c->a & 0x28u) | cy);
                ts = 4;
                break;
            }
            case 0x27: { /* DAA */
                uint8_t a = c->a;
                uint8_t corr = 0;
                uint8_t cf = c->f & Z80_CF;
                if ((c->f & Z80_HF) || (a & 0x0Fu) > 9) corr |= 0x06u;
                if (cf || a > 0x99u) { corr |= 0x60u; cf = Z80_CF; }
                uint8_t prev = a;
                a = (c->f & Z80_NF) ? (uint8_t)(a - corr) : (uint8_t)(a + corr);
                c->a = a;
                c->f = (uint8_t)(szp_table[a] | (c->f & Z80_NF) | ((prev ^ a) & Z80_HF) | cf);
                ts = 4;
                break;
            }
            case 0x2F: /* CPL */
                c->a = (uint8_t)~c->a;
                c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF | Z80_CF)) | Z80_HF | Z80_NF | (c->a & 0x28u));
                ts = 4;
                break;
            case 0x37: /* SCF */
                c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF)) | (c->a & 0x28u) | Z80_CF);
                ts = 4;
                break;
            case 0x3F: { /* CCF */
                uint8_t old_c = c->f & Z80_CF;
                c->f = (uint8_t)((c->f & (Z80_SF | Z80_ZF | Z80_PF)) | (c->a & 0x28u) | (old_c ? Z80_HF : Z80_CF));
                ts = 4;
                break;
            }

            /* Immediate ALU A, n */
            case 0xC6: case 0xCE: case 0xD6: case 0xDE:
            case 0xE6: case 0xEE: case 0xF6: case 0xFE:
                alu_op8(c, (op >> 3) & 7u, fetch8(c, sys));
                ts = 7;
                break;

            /* RET & RET cc */
            case 0xC9: c->pc = pop16(c, sys); ts = 10; break;
            case 0xC0: case 0xC8: case 0xD0: case 0xD8:
            case 0xE0: case 0xE8: case 0xF0: case 0xF8:
                if (check_cc(c, (op >> 3) & 7u)) { c->pc = pop16(c, sys); ts = 11; }
                else ts = 5;
                break;

            /* POP / PUSH */
            case 0xC1: set_bc(c, pop16(c, sys)); ts = 10; break;
            case 0xD1: set_de(c, pop16(c, sys)); ts = 10; break;
            case 0xE1: hl_like = pop16(c, sys);  ts = 10; break;
            case 0xF1: set_af(c, pop16(c, sys)); ts = 10; break;
            case 0xC5: push16(c, sys, get_bc(c)); ts = 11; break;
            case 0xD5: push16(c, sys, get_de(c)); ts = 11; break;
            case 0xE5: push16(c, sys, hl_like);   ts = 11; break;
            case 0xF5: push16(c, sys, get_af(c)); ts = 11; break;

            /* JP nn & JP cc, nn & JP (HL/IX/IY) */
            case 0xC3: c->pc = fetch16(c, sys); ts = 10; break;
            case 0xC2: case 0xCA: case 0xD2: case 0xDA:
            case 0xE2: case 0xEA: case 0xF2: case 0xFA: {
                uint16_t dst = fetch16(c, sys);
                if (check_cc(c, (op >> 3) & 7u)) c->pc = dst;
                ts = 10;
                break;
            }
            case 0xE9: c->pc = hl_like; ts = 4; break;

            /* CALL nn & CALL cc, nn & RST p */
            case 0xCD: {
                uint16_t dst = fetch16(c, sys);
                push16(c, sys, c->pc);
                c->pc = dst;
                ts = 17;
                break;
            }
            case 0xC4: case 0xCC: case 0xD4: case 0xDC:
            case 0xE4: case 0xEC: case 0xF4: case 0xFC: {
                uint16_t dst = fetch16(c, sys);
                if (check_cc(c, (op >> 3) & 7u)) {
                    push16(c, sys, c->pc);
                    c->pc = dst;
                    ts = 17;
                } else {
                    ts = 10;
                }
                break;
            }
            case 0xC7: case 0xCF: case 0xD7: case 0xDF:
            case 0xE7: case 0xEF: case 0xF7: case 0xFF:
                push16(c, sys, c->pc);
                c->pc = (uint16_t)(op & 0x38u);
                ts = 11;
                break;

            /* 8-bit Port I/O: OUT (n), A & IN A, (n) */
            case 0xD3: {
                uint8_t port = fetch8(c, sys);
                jes_z80_io_write(sys, ((uint16_t)c->a << 8) | port, c->a);
                ts = 11;
                break;
            }
            case 0xDB: {
                uint8_t port = fetch8(c, sys);
                c->a = jes_z80_io_read(sys, ((uint16_t)c->a << 8) | port);
                ts = 11;
                break;
            }

            /* Exchanges, Stack & Interrupt Enable */
            case 0xD9: { /* EXX */
                uint8_t tb = c->b, tc = c->c, td = c->d, te = c->e, th = c->h, tl = c->l;
                c->b = c->b2; c->c = c->c2; c->d = c->d2; c->e = c->e2; c->h = c->h2; c->l = c->l2;
                c->b2 = tb;   c->c2 = tc;   c->d2 = td;   c->e2 = te;   c->h2 = th;   c->l2 = tl;
                if (!indexed) hl_like = get_hl(c);
                ts = 4;
                break;
            }
            case 0xE3: { /* EX (SP), HL/IX/IY */
                uint16_t top = rd16(sys, c->sp);
                wr8(sys, (uint16_t)(c->sp + 1u), (uint8_t)(hl_like >> 8)); /* Upper half first */
                wr8(sys, c->sp, (uint8_t)hl_like);
                hl_like = top;
                ts = 19;
                break;
            }
            case 0xEB: { /* EX DE, HL (always exchanges DE and HL, unaffected by DD/FD!) */
                uint16_t de = get_de(c);
                uint16_t hl = indexed ? get_hl(c) : hl_like;
                set_de(c, hl);
                if (indexed) set_hl(c, de);
                else         hl_like = de;
                ts = 4;
                break;
            }
            case 0xF3: c->iff1 = c->iff2 = false; ts = 4; break; /* DI */
            case 0xFB: c->iff1 = c->iff2 = true; c->ei_delay = true; ts = 4; break; /* EI */
            case 0xF9: c->sp = hl_like; ts = 6; break; /* LD SP, HL/IX/IY */
            default: ts = 4; break;
        }
    }

    if (indexed) {
        if (use_iy) c->iy = hl_like;
        else        c->ix = hl_like;
    } else {
        set_hl(c, hl_like);
    }

    uint32_t total = prefix_ts + ts;
    c->total_tstates += total;
    sys->z80_bus_active = false;
    return total;
}
