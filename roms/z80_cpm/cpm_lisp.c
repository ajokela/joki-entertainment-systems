/*
 * JES-01 Z80 Tiny LISP v1.0 (CP/M 2.2 .COM — MIT License, 100% Original)
 * Runs natively at $0100 on Z84C00 @ 4.00 MHz via CP/M BDOS ($0005).
 *
 * Symbolic S-expression LISP with lexical closures & mark-sweep GC:
 *   Forms   : QUOTE ('), DEFINE, LAMBDA, IF, COND, LET, PROGN
 *   Lists   : CONS, CAR, CDR, LIST, ATOM, NULL, EQ
 *   Math    : +, -, *, /, MOD, =, <, >, NOT
 *   System  : PRINT, (DEMO), (HELP), (BYE)
 */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

extern void    sbc_putc(uint8_t c);
extern uint8_t sbc_getc(void);
extern uint8_t sbc_kbhit(void);
extern void    cpm_exit(void);

/* Tagged 16-bit LISP value:
 *   bits [15:13] = tag:
 *     0 = INT  (13-bit signed: -4096..+4095)
 *     1 = SYM  (symbol table index)
 *     2 = CONS (cell index 0..CELL_MAX-1)
 *     3 = PRIM (built-in primitive id)
 *     4 = CLOS (cell index holding (params . (body . env)))
 */
#define TAG_SHIFT 13u
#define TAG_MASK  0xE000u
#define VAL_MASK  0x1FFFu

#define TAG_INT   0x0000u
#define TAG_SYM   0x2000u
#define TAG_CONS  0x4000u
#define TAG_PRIM  0x6000u
#define TAG_CLOS  0x8000u

#define MK_INT(n)  ((uint16_t)(TAG_INT | ((uint16_t)(n) & VAL_MASK)))
#define MK_SYM(i)  ((uint16_t)(TAG_SYM | ((uint16_t)(i) & VAL_MASK)))
#define MK_CONS(i) ((uint16_t)(TAG_CONS | ((uint16_t)(i) & VAL_MASK)))
#define MK_PRIM(i) ((uint16_t)(TAG_PRIM | ((uint16_t)(i) & VAL_MASK)))
#define MK_CLOS(i) ((uint16_t)(TAG_CLOS | ((uint16_t)(i) & VAL_MASK)))

#define GET_TAG(v) ((v) & TAG_MASK)
#define GET_VAL(v) ((v) & VAL_MASK)

#define CELL_MAX 448u
#define SYM_MAX   64u

static uint16_t g_car[CELL_MAX];
static uint16_t g_cdr[CELL_MAX];
static uint8_t  g_mark[CELL_MAX];
static uint16_t g_free_head = 0u;

static char     g_syms[SYM_MAX][10];
static uint8_t  g_sym_cnt = 0u;

static uint16_t S_NIL, S_T, S_QUOTE, S_DEFINE, S_LAMBDA, S_IF, S_COND, S_LET, S_PROGN;
static uint16_t g_global_env;
static bool     g_err = false;
static char     g_in[112];
static const char *g_rp;

/* Root stack for safe GC during recursive eval */
#define ROOTS_MAX 128u
static uint16_t g_roots[ROOTS_MAX];
static uint8_t  g_rcnt = 0u;

enum {
    PR_CAR = 0, PR_CDR, PR_CONS, PR_LIST, PR_ATOM, PR_NULL, PR_EQ,
    PR_ADD, PR_SUB, PR_MUL, PR_DIV, PR_MOD, PR_NUM_EQ, PR_LT, PR_GT, PR_NOT,
    PR_PRINT, PR_DEMO, PR_HELP, PR_BYE
};

static void l_puts(const char *s) { while (*s) sbc_putc((uint8_t)*s++); }
static void l_crlf(void) { sbc_putc('\r'); sbc_putc('\n'); }
static char upc(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

static int16_t to_int(uint16_t v) {
    int16_t x = (int16_t)(v & VAL_MASK);
    if (x & 0x1000) x |= (int16_t)0xE000; /* sign-extend 13-bit */
    return x;
}

static void l_put_i16(int16_t v) {
    char buf[8];
    uint8_t n = 0u;
    uint16_t u;
    if (v < 0) { sbc_putc('-'); u = (uint16_t)(-(int32_t)v); }
    else       { u = (uint16_t)v; }
    if (u == 0u) { sbc_putc('0'); return; }
    while (u > 0u) { buf[n++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (n > 0u) sbc_putc((uint8_t)buf[--n]);
}

static void l_err(const char *m) {
    if (!g_err) { l_puts("?ERR: "); l_puts(m); l_crlf(); g_err = true; }
}

static void gc_mark(uint16_t v) {
    for (;;) {
        uint16_t t = GET_TAG(v);
        if (t != TAG_CONS && t != TAG_CLOS) return;
        uint16_t idx = GET_VAL(v);
        if (idx >= CELL_MAX || g_mark[idx]) return;
        g_mark[idx] = 1u;
        gc_mark(g_car[idx]);
        v = g_cdr[idx];
    }
}

static void gc_collect(void) {
    memset(g_mark, 0, sizeof(g_mark));
    gc_mark(g_global_env);
    for (uint8_t i = 0u; i < g_rcnt; i++) gc_mark(g_roots[i]);
    g_free_head = 0xFFFFu;
    for (int16_t i = (int16_t)CELL_MAX - 1; i >= 0; i--) {
        if (!g_mark[i]) {
            g_cdr[i] = g_free_head;
            g_free_head = (uint16_t)i;
        }
    }
}

static uint16_t cons(uint16_t a, uint16_t d) {
    if (g_free_head == 0xFFFFu) {
        if (g_rcnt + 2u <= ROOTS_MAX) { g_roots[g_rcnt++] = a; g_roots[g_rcnt++] = d; }
        gc_collect();
        if (g_rcnt >= 2u) g_rcnt -= 2u;
        if (g_free_head == 0xFFFFu) { l_err("HEAP FULL"); return S_NIL; }
    }
    uint16_t idx = g_free_head;
    g_free_head = g_cdr[idx];
    g_car[idx] = a;
    g_cdr[idx] = d;
    return MK_CONS(idx);
}

static uint16_t car(uint16_t v) { return (GET_TAG(v) == TAG_CONS) ? g_car[GET_VAL(v)] : S_NIL; }
static uint16_t cdr(uint16_t v) { return (GET_TAG(v) == TAG_CONS) ? g_cdr[GET_VAL(v)] : S_NIL; }

static uint16_t intern(const char *s) {
    char up[10];
    uint8_t i = 0u;
    while (s[i] && i < 9u) { up[i] = upc(s[i]); i++; }
    up[i] = '\0';
    for (uint8_t k = 0u; k < g_sym_cnt; k++) {
        if (strcmp(g_syms[k], up) == 0) return MK_SYM(k);
    }
    if (g_sym_cnt >= SYM_MAX) { l_err("SYM FULL"); return S_NIL; }
    strcpy(g_syms[g_sym_cnt], up);
    return MK_SYM(g_sym_cnt++);
}

static void skip_ws(void) {
    while (*g_rp == ' ' || *g_rp == '\t' || *g_rp == '\r' || *g_rp == '\n') g_rp++;
}

static uint16_t read_expr(void);

static uint16_t read_list(void) {
    skip_ws();
    if (*g_rp == '\0') { l_err("MISSING )"); return S_NIL; }
    if (*g_rp == ')') { g_rp++; return S_NIL; }
    uint16_t h = read_expr();
    if (g_err) return S_NIL;
    uint8_t r = g_rcnt;
    if (g_rcnt < ROOTS_MAX) g_roots[g_rcnt++] = h;
    uint16_t t = read_list();
    g_rcnt = r;
    return cons(h, t);
}

static uint16_t read_expr(void) {
    skip_ws();
    if (*g_rp == '\0') return S_NIL;
    if (*g_rp == '(') { g_rp++; return read_list(); }
    if (*g_rp == '\'') {
        g_rp++;
        uint16_t e = read_expr();
        return cons(S_QUOTE, cons(e, S_NIL));
    }
    char tok[16];
    uint8_t n = 0u;
    while (*g_rp && *g_rp != ' ' && *g_rp != '\t' && *g_rp != '(' && *g_rp != ')' && *g_rp != '\r' && *g_rp != '\n') {
        if (n < 15u) tok[n++] = *g_rp;
        g_rp++;
    }
    tok[n] = '\0';
    /* Check integer */
    const char *p = tok;
    bool neg = false;
    if (*p == '-' && p[1] >= '0' && p[1] <= '9') { neg = true; p++; }
    if (*p >= '0' && *p <= '9') {
        int16_t v = 0;
        bool ok = true;
        while (*p) {
            if (*p < '0' || *p > '9') { ok = false; break; }
            v = (int16_t)(v * 10 + (*p - '0'));
            p++;
        }
        if (ok) return MK_INT(neg ? -v : v);
    }
    return intern(tok);
}

static void print_expr(uint16_t v) {
    uint16_t t = GET_TAG(v);
    if (t == TAG_INT) {
        l_put_i16(to_int(v));
    } else if (t == TAG_SYM) {
        l_puts(g_syms[GET_VAL(v)]);
    } else if (t == TAG_PRIM) {
        l_puts("#<PRIM>");
    } else if (t == TAG_CLOS) {
        l_puts("#<LAMBDA>");
    } else if (t == TAG_CONS) {
        sbc_putc('(');
        while (GET_TAG(v) == TAG_CONS) {
            print_expr(car(v));
            v = cdr(v);
            if (GET_TAG(v) == TAG_CONS) sbc_putc(' ');
            else if (v != S_NIL) { l_puts(" . "); print_expr(v); }
        }
        sbc_putc(')');
    }
}

static uint16_t env_lookup(uint16_t sym, uint16_t env) {
    uint16_t e = env;
    while (e != S_NIL) {
        uint16_t pair = car(e);
        if (car(pair) == sym) return cdr(pair);
        e = cdr(e);
    }
    e = g_global_env;
    while (e != S_NIL) {
        uint16_t pair = car(e);
        if (car(pair) == sym) return cdr(pair);
        e = cdr(e);
    }
    l_puts("?UNBOUND: "); l_puts(g_syms[GET_VAL(sym)]); l_crlf();
    g_err = true;
    return S_NIL;
}

static void env_define(uint16_t sym, uint16_t val) {
    uint16_t e = g_global_env;
    while (e != S_NIL) {
        uint16_t pair = car(e);
        if (car(pair) == sym) { g_cdr[GET_VAL(pair)] = val; return; }
        e = cdr(e);
    }
    g_global_env = cons(cons(sym, val), g_global_env);
}

static uint16_t eval(uint16_t exp, uint16_t env);

static void eval_str_print(const char *src) {
    l_puts("> "); l_puts(src); l_crlf();
    g_err = false;
    g_rp = src;
    uint16_t e = read_expr();
    if (!g_err) {
        uint16_t r = eval(e, g_global_env);
        if (!g_err) { print_expr(r); l_crlf(); }
    }
}

static void run_demo(void) {
    eval_str_print("(DEFINE FACT (LAMBDA (N) (IF (= N 0) 1 (* N (FACT (- N 1))))))");
    eval_str_print("(FACT 6)");
    eval_str_print("(DEFINE FIB (LAMBDA (N) (IF (< N 2) N (+ (FIB (- N 1)) (FIB (- N 2))))))");
    eval_str_print("(FIB 8)");
    eval_str_print("(DEFINE MAP (LAMBDA (F L) (IF (NULL L) NIL (CONS (F (CAR L)) (MAP F (CDR L))))))");
    eval_str_print("(MAP (LAMBDA (X) (* X X)) '(1 2 3 4 5))");
}

static uint16_t eval_list(uint16_t lst, uint16_t env) {
    if (lst == S_NIL || g_err) return S_NIL;
    uint8_t r = g_rcnt;
    if (g_rcnt + 2u <= ROOTS_MAX) { g_roots[g_rcnt++] = lst; g_roots[g_rcnt++] = env; }
    uint16_t h = eval(car(lst), env);
    if (g_rcnt < ROOTS_MAX) g_roots[g_rcnt++] = h;
    uint16_t t = eval_list(cdr(lst), env);
    g_rcnt = r;
    return cons(h, t);
}

static uint16_t eval(uint16_t exp, uint16_t env) {
    uint8_t r = g_rcnt;
    if (g_err) return S_NIL;

    uint16_t tag = GET_TAG(exp);
    if (tag == TAG_INT || tag == TAG_PRIM || tag == TAG_CLOS) return exp;
    if (tag == TAG_SYM) {
        if (exp == S_NIL || exp == S_T) return exp;
        return env_lookup(exp, env);
    }

    if (g_rcnt + 2u <= ROOTS_MAX) { g_roots[g_rcnt++] = exp; g_roots[g_rcnt++] = env; }
    uint16_t op = car(exp);
    uint16_t args = cdr(exp);
    uint16_t res = S_NIL;

    if (op == S_QUOTE) {
        res = car(args);
    } else if (op == S_IF) {
        uint16_t c = eval(car(args), env);
        res = (c != S_NIL) ? eval(car(cdr(args)), env) : eval(car(cdr(cdr(args))), env);
    } else if (op == S_COND) {
        while (args != S_NIL && !g_err) {
            uint16_t cl = car(args);
            if (eval(car(cl), env) != S_NIL) { res = eval(car(cdr(cl)), env); break; }
            args = cdr(args);
        }
    } else if (op == S_DEFINE) {
        uint16_t sym = car(args);
        uint16_t val = eval(car(cdr(args)), env);
        if (!g_err) env_define(sym, val);
        res = sym;
    } else if (op == S_LAMBDA) {
        uint16_t cell = cons(car(args), cons(car(cdr(args)), env));
        res = MK_CLOS(GET_VAL(cell));
    } else if (op == S_LET) {
        uint16_t binds = car(args);
        uint16_t nenv = env;
        while (binds != S_NIL && !g_err) {
            uint16_t b = car(binds);
            uint16_t bv = eval(car(cdr(b)), env);
            nenv = cons(cons(car(b), bv), nenv);
            binds = cdr(binds);
        }
        res = eval(car(cdr(args)), nenv);
    } else if (op == S_PROGN) {
        while (args != S_NIL && !g_err) {
            res = eval(car(args), env);
            args = cdr(args);
        }
    } else {
        uint16_t fn = eval(op, env);
        if (g_rcnt < ROOTS_MAX) g_roots[g_rcnt++] = fn;
        uint16_t ev = eval_list(args, env);
        if (g_rcnt < ROOTS_MAX) g_roots[g_rcnt++] = ev;

        if (!g_err) {
            if (GET_TAG(fn) == TAG_PRIM) {
                uint8_t pid = (uint8_t)GET_VAL(fn);
                switch (pid) {
                    case PR_CAR:   res = car(car(ev)); break;
                    case PR_CDR:   res = cdr(car(ev)); break;
                    case PR_CONS:  res = cons(car(ev), car(cdr(ev))); break;
                    case PR_LIST:  res = ev; break;
                    case PR_ATOM:  res = (GET_TAG(car(ev)) != TAG_CONS) ? S_T : S_NIL; break;
                    case PR_NULL:  res = (car(ev) == S_NIL) ? S_T : S_NIL; break;
                    case PR_EQ:    res = (car(ev) == car(cdr(ev))) ? S_T : S_NIL; break;
                    case PR_NOT:   res = (car(ev) == S_NIL) ? S_T : S_NIL; break;
                    case PR_ADD: {
                        int16_t acc = 0;
                        while (ev != S_NIL) { acc = (int16_t)(acc + to_int(car(ev))); ev = cdr(ev); }
                        res = MK_INT(acc);
                        break;
                    }
                    case PR_SUB: {
                        int16_t a = to_int(car(ev));
                        ev = cdr(ev);
                        if (ev == S_NIL) res = MK_INT(-a);
                        else {
                            while (ev != S_NIL) { a = (int16_t)(a - to_int(car(ev))); ev = cdr(ev); }
                            res = MK_INT(a);
                        }
                        break;
                    }
                    case PR_MUL: {
                        int16_t acc = 1;
                        while (ev != S_NIL) { acc = (int16_t)(acc * to_int(car(ev))); ev = cdr(ev); }
                        res = MK_INT(acc);
                        break;
                    }
                    case PR_DIV: {
                        int16_t a = to_int(car(ev)), b = to_int(car(cdr(ev)));
                        if (b == 0) l_err("DIV/0"); else res = MK_INT(a / b);
                        break;
                    }
                    case PR_MOD: {
                        int16_t a = to_int(car(ev)), b = to_int(car(cdr(ev)));
                        if (b == 0) l_err("DIV/0"); else res = MK_INT(a % b);
                        break;
                    }
                    case PR_NUM_EQ: res = (to_int(car(ev)) == to_int(car(cdr(ev)))) ? S_T : S_NIL; break;
                    case PR_LT:     res = (to_int(car(ev)) <  to_int(car(cdr(ev)))) ? S_T : S_NIL; break;
                    case PR_GT:     res = (to_int(car(ev)) >  to_int(car(cdr(ev)))) ? S_T : S_NIL; break;
                    case PR_PRINT:  res = car(ev); print_expr(res); l_crlf(); break;
                    case PR_DEMO:   run_demo(); res = S_T; break;
                    case PR_HELP:
                        l_puts("Try: (+ 10 20 30) or (DEMO) or (BYE)\r\n");
                        res = S_T;
                        break;
                    case PR_BYE:    cpm_exit(); break;
                    default: break;
                }
            } else if (GET_TAG(fn) == TAG_CLOS) {
                uint16_t idx = GET_VAL(fn);
                uint16_t params = g_car[idx];
                uint16_t body_env = g_cdr[idx];
                uint16_t body = car(body_env);
                uint16_t cenv = cdr(body_env);
                while (params != S_NIL && ev != S_NIL) {
                    cenv = cons(cons(car(params), car(ev)), cenv);
                    params = cdr(params);
                    ev = cdr(ev);
                }
                res = eval(body, cenv);
            } else {
                l_err("NOT A FUNCTION");
            }
        }
    }

    g_rcnt = r;
    return res;
}

static uint8_t l_readline(void) {
    uint8_t len = 0u;
    for (;;) {
        uint8_t c = sbc_getc();
        if (c == 0x03u) { l_puts("^C\r\n"); g_in[0] = '\0'; return 0u; }
        if (c == '\r' || c == '\n') { l_crlf(); g_in[len] = '\0'; return len; }
        if (c == '\b' || c == 0x7Fu) {
            if (len > 0u) { len--; sbc_putc('\b'); sbc_putc(' '); sbc_putc('\b'); }
            continue;
        }
        if (c >= 0x20u && c <= 0x7Eu && len < 108u) {
            g_in[len++] = (char)c;
            sbc_putc(c);
        }
    }
}

static void init_lisp(void) {
    for (uint16_t i = 0u; i < CELL_MAX; i++) {
        g_cdr[i] = (i + 1u < CELL_MAX) ? (i + 1u) : 0xFFFFu;
    }
    g_free_head = 0u;
    g_sym_cnt = 0u;

    S_NIL    = intern("NIL");
    S_T      = intern("T");
    S_QUOTE  = intern("QUOTE");
    S_DEFINE = intern("DEFINE");
    S_LAMBDA = intern("LAMBDA");
    S_IF     = intern("IF");
    S_COND   = intern("COND");
    S_LET    = intern("LET");
    S_PROGN  = intern("PROGN");
    g_global_env = S_NIL;

    env_define(intern("CAR"),   MK_PRIM(PR_CAR));
    env_define(intern("CDR"),   MK_PRIM(PR_CDR));
    env_define(intern("CONS"),  MK_PRIM(PR_CONS));
    env_define(intern("LIST"),  MK_PRIM(PR_LIST));
    env_define(intern("ATOM"),  MK_PRIM(PR_ATOM));
    env_define(intern("NULL"),  MK_PRIM(PR_NULL));
    env_define(intern("EQ"),    MK_PRIM(PR_EQ));
    env_define(intern("+"),     MK_PRIM(PR_ADD));
    env_define(intern("-"),     MK_PRIM(PR_SUB));
    env_define(intern("*"),     MK_PRIM(PR_MUL));
    env_define(intern("/"),     MK_PRIM(PR_DIV));
    env_define(intern("MOD"),   MK_PRIM(PR_MOD));
    env_define(intern("="),     MK_PRIM(PR_NUM_EQ));
    env_define(intern("<"),     MK_PRIM(PR_LT));
    env_define(intern(">"),     MK_PRIM(PR_GT));
    env_define(intern("NOT"),   MK_PRIM(PR_NOT));
    env_define(intern("PRINT"), MK_PRIM(PR_PRINT));
    env_define(intern("DEMO"),  MK_PRIM(PR_DEMO));
    env_define(intern("HELP"),  MK_PRIM(PR_HELP));
    env_define(intern("BYE"),   MK_PRIM(PR_BYE));
}

void main(void) {
    init_lisp();
    l_puts("JES-01 Z80 TINY LISP v1.0 (CP/M .COM)\r\n");
    l_puts("Type (DEMO), (HELP), or (BYE).\r\n");

    for (;;) {
        l_puts("> ");
        if (l_readline() == 0u) continue;
        g_err = false;
        g_rp = g_in;
        skip_ws();
        if (*g_rp == '\0') continue;
        uint16_t e = read_expr();
        if (!g_err) {
            uint16_t r = eval(e, g_global_env);
            if (!g_err) { print_expr(r); l_crlf(); }
        }
    }
}
