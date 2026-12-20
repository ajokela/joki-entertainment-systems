/*
 * JES-01 Z80 Forth v1.0 (CP/M 2.2 .COM — MIT License, 100% Original)
 * Runs natively at $0100 on Z84C00 @ 4.00 MHz via CP/M BDOS ($0005).
 *
 * Interactive stack-based Forth supporting:
 *   Stack : DUP DROP SWAP OVER ROT 2DUP . .S DEPTH CLEAR
 *   Math  : + - * / MOD NEGATE ABS MIN MAX 1+ 1- 2* 2/
 *   Logic : = <> < > 0= AND OR XOR INVERT
 *   Flow  : : name ... ;  IF ... [ELSE ...] THEN  DO ... LOOP (I)  BEGIN ... UNTIL
 *   Mem   : @ ! C@ C! HERE ALLOT
 *   I/O   : CR EMIT SPACE SPACES ." text" WORDS DEMO HELP BYE
 */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

extern void    sbc_putc(uint8_t c);
extern uint8_t sbc_getc(void);
extern uint8_t sbc_kbhit(void);
extern void    cpm_exit(void);

#define DSTACK_MAX  64u
#define RSTACK_MAX  32u
#define DICT_MAX    96u
#define CODE_MAX    1024u
#define USER_RAM_SZ 1024u

/* Bytecode opcodes for compiled colon words */
enum {
    OP_EXIT = 0, OP_LIT, OP_CALL, OP_JMP, OP_JZ, OP_STR,
    OP_DO, OP_LOOP, OP_I,
    OP_DUP, OP_DROP, OP_SWAP, OP_OVER, OP_ROT, OP_2DUP,
    OP_DOT, OP_DOTS, OP_DEPTH, OP_CLEAR,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,
    OP_NEG, OP_ABS, OP_MIN, OP_MAX, OP_1P, OP_1M, OP_2MUL, OP_2DIV,
    OP_EQ, OP_NEQ, OP_LT, OP_GT, OP_ZEQ, OP_AND, OP_OR, OP_XOR, OP_INV,
    OP_CR, OP_EMIT, OP_SPACE, OP_SPACES,
    OP_AT, OP_STORE, OP_CAT, OP_CSTORE, OP_HERE, OP_ALLOT,
    OP_WORDS, OP_DEMO, OP_HELP, OP_BYE
};

typedef struct {
    char     name[12];
    uint8_t  is_prim;
    uint16_t addr; /* opcode for prim, code[] index for colon word */
} word_t;

static int16_t  g_ds[DSTACK_MAX];
static uint8_t  g_dsp = 0u;
static int16_t  g_rs[RSTACK_MAX];
static uint8_t  g_rsp = 0u;

static int16_t  g_code[CODE_MAX];
static uint16_t g_cp = 0u;
static char     g_strpool[512];
static uint16_t g_strp = 0u;

static uint8_t  g_uram[USER_RAM_SZ];
static uint16_t g_here = 0u;

static word_t   g_dict[DICT_MAX];
static uint8_t  g_dict_cnt = 0u;

static bool     g_compiling = false;
static uint8_t  g_cur_word = 0u;
static bool     g_err = false;
static uint16_t g_cstack[16];
static uint8_t  g_csp = 0u;
static char     g_line[96];

static void f_puts(const char *s) {
    while (*s) sbc_putc((uint8_t)*s++);
}

static void f_crlf(void) {
    sbc_putc('\r');
    sbc_putc('\n');
}

static void f_put_i16(int16_t v) {
    char buf[8];
    uint8_t n = 0u;
    uint16_t u;
    if (v < 0) {
        sbc_putc('-');
        u = (uint16_t)(-(int32_t)v);
    } else {
        u = (uint16_t)v;
    }
    if (u == 0u) { sbc_putc('0'); return; }
    while (u > 0u) { buf[n++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (n > 0u) sbc_putc((uint8_t)buf[--n]);
}

static void f_err(const char *m) {
    f_puts("? ");
    f_puts(m);
    f_crlf();
    g_err = true;
    g_compiling = false;
    g_dsp = 0u;
    g_rsp = 0u;
    g_csp = 0u;
}

static void dpush(int16_t v) {
    if (g_dsp >= DSTACK_MAX) { f_err("STACK OVERFLOW"); return; }
    g_ds[g_dsp++] = v;
}

static int16_t dpop(void) {
    if (g_dsp == 0u) { f_err("STACK UNDERFLOW"); return 0; }
    return g_ds[--g_dsp];
}

static void emit_cell(int16_t v) {
    if (g_cp >= CODE_MAX) { f_err("CODE FULL"); return; }
    g_code[g_cp++] = v;
}

static char upc(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static bool streq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (upc(*a++) != upc(*b++)) return false;
    }
    return *a == '\0' && *b == '\0';
}

static void add_prim(const char *name, uint8_t op) {
    if (g_dict_cnt >= DICT_MAX) return;
    word_t *w = &g_dict[g_dict_cnt++];
    strncpy(w->name, name, 11u);
    w->name[11] = '\0';
    w->is_prim = 1u;
    w->addr = op;
}

static int8_t find_word(const char *tok) {
    for (int8_t i = (int8_t)g_dict_cnt - 1; i >= 0; i--) {
        if (streq_ci(g_dict[i].name, tok)) return i;
    }
    return -1;
}

static bool parse_num(const char *tok, int16_t *out) {
    const char *p = tok;
    bool neg = false;
    if (*p == '-') { neg = true; p++; }
    else if (*p == '+') { p++; }
    if (*p == '\0') return false;
    int32_t v = 0;
    if (p[0] == '$') {
        p++;
        if (*p == '\0') return false;
        while (*p) {
            char c = upc(*p++);
            int d = (c >= '0' && c <= '9') ? (c - '0')
                  : (c >= 'A' && c <= 'F') ? (c - 'A' + 10) : -1;
            if (d < 0) return false;
            v = (v << 4) | d;
        }
    } else {
        while (*p) {
            if (*p < '0' || *p > '9') return false;
            v = v * 10 + (*p - '0');
            p++;
        }
    }
    *out = (int16_t)(neg ? -v : v);
    return true;
}

static void eval_line(const char *line);

static void run_demo(void) {
    f_puts("-- Defining SQUARE, STARS, FIB --\r\n");
    eval_line(": SQUARE DUP * ;");
    eval_line(": STARS 0 DO 42 EMIT LOOP ;");
    eval_line(": FIB 0 1 ROT 0 DO OVER . SWAP OVER + LOOP DROP DROP ;");
    f_puts("12 SQUARE .  => ");
    eval_line("12 SQUARE . CR");
    f_puts("10 STARS     => ");
    eval_line("10 STARS CR");
    f_puts("10 FIB       => ");
    eval_line("10 FIB CR");
}

static void exec_prim(uint8_t op) {
    int16_t a, b, c;
    switch (op) {
        case OP_DUP:
            if (g_dsp == 0u) { f_err("STACK UNDERFLOW"); return; }
            dpush(g_ds[g_dsp - 1u]);
            break;
        case OP_DROP: (void)dpop(); break;
        case OP_SWAP:
            a = dpop(); b = dpop(); if (!g_err) { dpush(a); dpush(b); }
            break;
        case OP_OVER:
            if (g_dsp < 2u) { f_err("STACK UNDERFLOW"); return; }
            dpush(g_ds[g_dsp - 2u]);
            break;
        case OP_ROT:
            c = dpop(); b = dpop(); a = dpop();
            if (!g_err) { dpush(b); dpush(c); dpush(a); }
            break;
        case OP_2DUP:
            if (g_dsp < 2u) { f_err("STACK UNDERFLOW"); return; }
            a = g_ds[g_dsp - 2u]; b = g_ds[g_dsp - 1u];
            dpush(a); dpush(b);
            break;
        case OP_DOT:
            a = dpop();
            if (!g_err) { f_put_i16(a); sbc_putc(' '); }
            break;
        case OP_DOTS:
            sbc_putc('<'); f_put_i16((int16_t)g_dsp); f_puts("> ");
            for (uint8_t i = 0u; i < g_dsp; i++) { f_put_i16(g_ds[i]); sbc_putc(' '); }
            break;
        case OP_DEPTH: dpush((int16_t)g_dsp); break;
        case OP_CLEAR: g_dsp = 0u; break;
        case OP_ADD: b = dpop(); a = dpop(); if (!g_err) dpush((int16_t)(a + b)); break;
        case OP_SUB: b = dpop(); a = dpop(); if (!g_err) dpush((int16_t)(a - b)); break;
        case OP_MUL: b = dpop(); a = dpop(); if (!g_err) dpush((int16_t)(a * b)); break;
        case OP_DIV:
            b = dpop(); a = dpop();
            if (!g_err) { if (b == 0) f_err("DIV/0"); else dpush((int16_t)(a / b)); }
            break;
        case OP_MOD:
            b = dpop(); a = dpop();
            if (!g_err) { if (b == 0) f_err("DIV/0"); else dpush((int16_t)(a % b)); }
            break;
        case OP_NEG: a = dpop(); if (!g_err) dpush((int16_t)(-a)); break;
        case OP_ABS: a = dpop(); if (!g_err) dpush(a < 0 ? (int16_t)(-a) : a); break;
        case OP_MIN: b = dpop(); a = dpop(); if (!g_err) dpush(a < b ? a : b); break;
        case OP_MAX: b = dpop(); a = dpop(); if (!g_err) dpush(a > b ? a : b); break;
        case OP_1P:  a = dpop(); if (!g_err) dpush((int16_t)(a + 1)); break;
        case OP_1M:  a = dpop(); if (!g_err) dpush((int16_t)(a - 1)); break;
        case OP_2MUL: a = dpop(); if (!g_err) dpush((int16_t)(a << 1)); break;
        case OP_2DIV: a = dpop(); if (!g_err) dpush((int16_t)(a >> 1)); break;
        case OP_EQ:  b = dpop(); a = dpop(); if (!g_err) dpush(a == b ? -1 : 0); break;
        case OP_NEQ: b = dpop(); a = dpop(); if (!g_err) dpush(a != b ? -1 : 0); break;
        case OP_LT:  b = dpop(); a = dpop(); if (!g_err) dpush(a <  b ? -1 : 0); break;
        case OP_GT:  b = dpop(); a = dpop(); if (!g_err) dpush(a >  b ? -1 : 0); break;
        case OP_ZEQ: a = dpop(); if (!g_err) dpush(a == 0 ? -1 : 0); break;
        case OP_AND: b = dpop(); a = dpop(); if (!g_err) dpush((int16_t)(a & b)); break;
        case OP_OR:  b = dpop(); a = dpop(); if (!g_err) dpush((int16_t)(a | b)); break;
        case OP_XOR: b = dpop(); a = dpop(); if (!g_err) dpush((int16_t)(a ^ b)); break;
        case OP_INV: a = dpop(); if (!g_err) dpush((int16_t)(~a)); break;
        case OP_CR:  f_crlf(); break;
        case OP_EMIT: a = dpop(); if (!g_err) sbc_putc((uint8_t)(a & 0x7Fu)); break;
        case OP_SPACE: sbc_putc(' '); break;
        case OP_SPACES:
            a = dpop();
            if (!g_err) { while (a-- > 0) sbc_putc(' '); }
            break;
        case OP_AT:
            a = dpop();
            if (!g_err) {
                uint16_t off = (uint16_t)a & (USER_RAM_SZ - 2u);
                dpush((int16_t)((uint16_t)g_uram[off] | ((uint16_t)g_uram[off + 1u] << 8)));
            }
            break;
        case OP_STORE:
            a = dpop(); b = dpop();
            if (!g_err) {
                uint16_t off = (uint16_t)a & (USER_RAM_SZ - 2u);
                g_uram[off] = (uint8_t)(b & 0xFF);
                g_uram[off + 1u] = (uint8_t)((b >> 8) & 0xFF);
            }
            break;
        case OP_CAT:
            a = dpop();
            if (!g_err) dpush(g_uram[(uint16_t)a & (USER_RAM_SZ - 1u)]);
            break;
        case OP_CSTORE:
            a = dpop(); b = dpop();
            if (!g_err) g_uram[(uint16_t)a & (USER_RAM_SZ - 1u)] = (uint8_t)b;
            break;
        case OP_HERE: dpush((int16_t)g_here); break;
        case OP_ALLOT:
            a = dpop();
            if (!g_err) g_here = (uint16_t)((g_here + (uint16_t)a) & (USER_RAM_SZ - 1u));
            break;
        case OP_WORDS:
            for (int8_t i = (int8_t)g_dict_cnt - 1; i >= 0; i--) {
                f_puts(g_dict[i].name);
                sbc_putc(' ');
            }
            f_crlf();
            break;
        case OP_DEMO: run_demo(); break;
        case OP_HELP:
            f_puts("Try: : SQ DUP * ; 9 SQ .\r\n");
            f_puts("Or type DEMO, WORDS, or BYE.\r\n");
            break;
        case OP_BYE: cpm_exit(); break;
        default: break;
    }
}

static void exec_colon(uint16_t start_pc) {
    uint16_t pc = start_pc;
    uint8_t base_rsp = g_rsp;

    for (;;) {
        if (g_err) return;
        uint8_t op = (uint8_t)g_code[pc++];
        if (op == OP_EXIT) {
            if (g_rsp <= base_rsp) return;
            pc = (uint16_t)g_rs[--g_rsp];
        } else if (op == OP_LIT) {
            dpush(g_code[pc++]);
        } else if (op == OP_CALL) {
            uint16_t target = (uint16_t)g_code[pc++];
            if (g_rsp >= RSTACK_MAX) { f_err("RSTACK FULL"); return; }
            g_rs[g_rsp++] = (int16_t)pc;
            pc = target;
        } else if (op == OP_JMP) {
            pc = (uint16_t)g_code[pc];
        } else if (op == OP_JZ) {
            uint16_t target = (uint16_t)g_code[pc++];
            if (dpop() == 0) pc = target;
        } else if (op == OP_STR) {
            uint16_t off = (uint16_t)g_code[pc++];
            f_puts(&g_strpool[off]);
        } else if (op == OP_DO) {
            int16_t idx = dpop();
            int16_t lim = dpop();
            if (g_err || g_rsp + 2u > RSTACK_MAX) { f_err("LOOP STACK"); return; }
            g_rs[g_rsp++] = lim;
            g_rs[g_rsp++] = idx;
        } else if (op == OP_LOOP) {
            uint16_t target = (uint16_t)g_code[pc++];
            int16_t idx = (int16_t)(g_rs[g_rsp - 1u] + 1);
            int16_t lim = g_rs[g_rsp - 2u];
            if (idx < lim) {
                g_rs[g_rsp - 1u] = idx;
                pc = target;
            } else {
                g_rsp -= 2u;
            }
        } else if (op == OP_I) {
            if (g_rsp == 0u) { f_err("NO LOOP"); return; }
            dpush(g_rs[g_rsp - 1u]);
        } else {
            exec_prim(op);
        }
    }
}

static bool next_token(const char **pp, char *tok) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '\0') { *pp = p; return false; }
    uint8_t n = 0u;
    while (*p && *p != ' ' && *p != '\t') {
        if (n < 23u) tok[n++] = *p;
        p++;
    }
    tok[n] = '\0';
    *pp = p;
    return true;
}

static void eval_line(const char *line) {
    const char *p = line;
    char tok[24];
    g_err = false;

    while (!g_err && next_token(&p, tok)) {
        if (streq_ci(tok, "(")) {
            while (*p && *p != ')') p++;
            if (*p == ')') p++;
            continue;
        }
        if (streq_ci(tok, "\\")) break;

        if (streq_ci(tok, ":")) {
            if (!next_token(&p, tok)) { f_err("NEED WORD NAME"); return; }
            if (g_dict_cnt >= DICT_MAX) { f_err("DICT FULL"); return; }
            g_cur_word = g_dict_cnt++;
            strncpy(g_dict[g_cur_word].name, tok, 11u);
            g_dict[g_cur_word].name[11] = '\0';
            for (uint8_t i = 0u; g_dict[g_cur_word].name[i]; i++)
                g_dict[g_cur_word].name[i] = upc(g_dict[g_cur_word].name[i]);
            g_dict[g_cur_word].is_prim = 0u;
            g_dict[g_cur_word].addr = g_cp;
            g_compiling = true;
            g_csp = 0u;
            continue;
        }
        if (streq_ci(tok, ";")) {
            if (!g_compiling) { f_err("NOT COMPILING"); return; }
            emit_cell(OP_EXIT);
            g_compiling = false;
            continue;
        }
        if (streq_ci(tok, ".\"")) {
            if (*p == ' ') p++;
            uint16_t start = g_strp;
            while (*p && *p != '"') {
                if (g_compiling) {
                    if (g_strp < sizeof(g_strpool) - 2u) g_strpool[g_strp++] = *p;
                } else {
                    sbc_putc((uint8_t)*p);
                }
                p++;
            }
            if (*p == '"') p++;
            if (g_compiling) {
                g_strpool[g_strp++] = '\0';
                emit_cell(OP_STR);
                emit_cell((int16_t)start);
            }
            continue;
        }

        if (g_compiling) {
            if (streq_ci(tok, "IF")) {
                emit_cell(OP_JZ);
                g_cstack[g_csp++] = g_cp;
                emit_cell(0);
                continue;
            }
            if (streq_ci(tok, "ELSE")) {
                if (g_csp == 0u) { f_err("ELSE?"); return; }
                uint16_t if_pos = g_cstack[--g_csp];
                emit_cell(OP_JMP);
                g_cstack[g_csp++] = g_cp;
                emit_cell(0);
                g_code[if_pos] = (int16_t)g_cp;
                continue;
            }
            if (streq_ci(tok, "THEN")) {
                if (g_csp == 0u) { f_err("THEN?"); return; }
                uint16_t pos = g_cstack[--g_csp];
                g_code[pos] = (int16_t)g_cp;
                continue;
            }
            if (streq_ci(tok, "DO")) {
                emit_cell(OP_DO);
                g_cstack[g_csp++] = g_cp;
                continue;
            }
            if (streq_ci(tok, "LOOP")) {
                if (g_csp == 0u) { f_err("LOOP?"); return; }
                uint16_t start = g_cstack[--g_csp];
                emit_cell(OP_LOOP);
                emit_cell((int16_t)start);
                continue;
            }
            if (streq_ci(tok, "I")) { emit_cell(OP_I); continue; }
            if (streq_ci(tok, "BEGIN")) { g_cstack[g_csp++] = g_cp; continue; }
            if (streq_ci(tok, "UNTIL")) {
                if (g_csp == 0u) { f_err("UNTIL?"); return; }
                uint16_t start = g_cstack[--g_csp];
                emit_cell(OP_JZ);
                emit_cell((int16_t)start);
                continue;
            }
        }

        int8_t wi = find_word(tok);
        if (wi >= 0) {
            word_t *w = &g_dict[wi];
            if (g_compiling) {
                if (w->is_prim) emit_cell((int16_t)w->addr);
                else { emit_cell(OP_CALL); emit_cell((int16_t)w->addr); }
            } else {
                if (w->is_prim) exec_prim((uint8_t)w->addr);
                else            exec_colon(w->addr);
            }
        } else {
            int16_t num = 0;
            if (parse_num(tok, &num)) {
                if (g_compiling) { emit_cell(OP_LIT); emit_cell(num); }
                else             { dpush(num); }
            } else {
                f_puts(tok);
                f_puts(" ?\r\n");
                g_err = true;
                g_compiling = false;
                return;
            }
        }
    }
}

static uint8_t f_readline(void) {
    uint8_t len = 0u;
    for (;;) {
        uint8_t c = sbc_getc();
        if (c == 0x03u) { f_puts("^C\r\n"); g_line[0] = '\0'; return 0u; }
        if (c == '\r' || c == '\n') { f_crlf(); g_line[len] = '\0'; return len; }
        if (c == '\b' || c == 0x7Fu) {
            if (len > 0u) { len--; sbc_putc('\b'); sbc_putc(' '); sbc_putc('\b'); }
            continue;
        }
        if (c >= 0x20u && c <= 0x7Eu && len < 94u) {
            g_line[len++] = (char)c;
            sbc_putc(c);
        }
    }
}

static void init_dict(void) {
    add_prim("DUP", OP_DUP); add_prim("DROP", OP_DROP); add_prim("SWAP", OP_SWAP);
    add_prim("OVER", OP_OVER); add_prim("ROT", OP_ROT); add_prim("2DUP", OP_2DUP);
    add_prim(".", OP_DOT); add_prim(".S", OP_DOTS); add_prim("DEPTH", OP_DEPTH);
    add_prim("CLEAR", OP_CLEAR);
    add_prim("+", OP_ADD); add_prim("-", OP_SUB); add_prim("*", OP_MUL);
    add_prim("/", OP_DIV); add_prim("MOD", OP_MOD); add_prim("NEGATE", OP_NEG);
    add_prim("ABS", OP_ABS); add_prim("MIN", OP_MIN); add_prim("MAX", OP_MAX);
    add_prim("1+", OP_1P); add_prim("1-", OP_1M); add_prim("2*", OP_2MUL); add_prim("2/", OP_2DIV);
    add_prim("=", OP_EQ); add_prim("<>", OP_NEQ); add_prim("<", OP_LT); add_prim(">", OP_GT);
    add_prim("0=", OP_ZEQ); add_prim("AND", OP_AND); add_prim("OR", OP_OR);
    add_prim("XOR", OP_XOR); add_prim("INVERT", OP_INV);
    add_prim("CR", OP_CR); add_prim("EMIT", OP_EMIT); add_prim("SPACE", OP_SPACE);
    add_prim("SPACES", OP_SPACES);
    add_prim("@", OP_AT); add_prim("!", OP_STORE); add_prim("C@", OP_CAT); add_prim("C!", OP_CSTORE);
    add_prim("HERE", OP_HERE); add_prim("ALLOT", OP_ALLOT);
    add_prim("WORDS", OP_WORDS); add_prim("DEMO", OP_DEMO);
    add_prim("HELP", OP_HELP); add_prim("BYE", OP_BYE);
}

void main(void) {
    init_dict();
    f_puts("JES-01 Z80 FORTH v1.0 (CP/M .COM)\r\n");
    f_puts("Type DEMO, WORDS, HELP, or BYE.\r\n");

    for (;;) {
        if (f_readline() > 0u) {
            eval_line(g_line);
        }
        if (!g_err && !g_compiling) {
            f_puts(" ok\r\n");
        }
    }
}
