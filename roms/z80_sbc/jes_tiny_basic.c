/*
 * JES-01 Z80 Tiny BASIC v1.0 (MIT License — 100% Original)
 * Targets Z84C00 @ 4.00 MHz + Motorola MC6850 ACIA ($80/$81) + IM 1 Interrupts.
 * Fits cleanly in 16 KB ROM ($0000-$3FFF) with 48 KB flat RAM ($4000-$FFFF).
 *
 * Statements: PRINT, LET, INPUT, IF..THEN, GOTO, GOSUB/RETURN, FOR..TO..STEP/NEXT,
 *             POKE, REM, END, STOP, CLS, LIST, RUN, NEW, DEMO, HELP
 * Functions:  ABS(x), RND(n), PEEK(addr), CHR$(n), TAB(n)
 */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

extern void    sbc_putc(uint8_t c);
extern uint8_t sbc_getc(void);
extern uint8_t sbc_kbhit(void);
#ifdef CPM_COM
extern void    cpm_exit(void);
extern uint8_t cpm_bdos_open(void *fcb);
extern uint8_t cpm_bdos_read(void *fcb);
extern void    cpm_bdos_setdma(void *dma);
#endif

#define MAX_LINES      128u
#define LINE_TEXT_MAX  56u
#define GOSUB_MAX      16u
#define FOR_MAX        8u

typedef struct {
    uint16_t num; /* 0 = unused */
    char     text[LINE_TEXT_MAX];
} basic_line_t;

typedef struct {
    uint8_t var_idx;
    int16_t limit;
    int16_t step;
    int16_t line_idx;
} for_frame_t;

static basic_line_t g_prog[MAX_LINES];
static uint8_t      g_prog_cnt = 0u;
static int16_t      g_vars[26];
static int16_t      g_gosub_sp[GOSUB_MAX];
static uint8_t      g_gosub_depth = 0u;
static for_frame_t  g_for_stk[FOR_MAX];
static uint8_t      g_for_depth = 0u;
static uint16_t     g_rng = 0xACE1u;
static char         g_inbuf[64];
static uint8_t      g_col = 0u;
static bool         g_running = false;
static bool         g_err = false;
static int16_t      g_cur_idx = -1;
static int16_t      g_next_idx = -1;

static void b_putc(uint8_t c) {
    sbc_putc(c);
    if (c == '\r' || c == 0x0Cu) g_col = 0u;
    else if (c >= 0x20u && c <= 0x7Eu) g_col++;
}

static void b_puts(const char *s) {
    while (*s) b_putc((uint8_t)*s++);
}

static void b_crlf(void) {
    b_putc('\r');
    b_putc('\n');
}

static void b_put_i16(int16_t v) {
    char buf[8];
    uint8_t n = 0u;
    uint16_t u;
    if (v < 0) {
        b_putc('-');
        u = (uint16_t)(-(int32_t)v);
    } else {
        u = (uint16_t)v;
    }
    if (u == 0u) {
        b_putc('0');
        return;
    }
    while (u > 0u) {
        buf[n++] = (char)('0' + (u % 10u));
        u /= 10u;
    }
    while (n > 0u) b_putc((uint8_t)buf[--n]);
}

static void b_error(const char *msg) {
    b_puts("?ERROR: ");
    b_puts(msg);
    if (g_running && g_cur_idx >= 0 && (uint8_t)g_cur_idx < g_prog_cnt) {
        b_puts(" IN ");
        b_put_i16((int16_t)g_prog[g_cur_idx].num);
    }
    b_crlf();
    g_err = true;
    g_running = false;
}

static uint8_t g_rx_q[32];
static uint8_t g_rx_rd = 0u;
static uint8_t g_rx_wr = 0u;

static uint8_t b_getc_raw(void) {
    if (g_rx_rd != g_rx_wr) {
        uint8_t c = g_rx_q[g_rx_rd];
        g_rx_rd = (uint8_t)((g_rx_rd + 1u) & 31u);
        return c;
    }
    return sbc_getc();
}

static bool poll_break(void) {
    while (sbc_kbhit()) {
        uint8_t k = sbc_getc();
        if (k == 0x03u) {
            g_rx_rd = g_rx_wr = 0u;
            return true;
        }
        uint8_t nxt = (uint8_t)((g_rx_wr + 1u) & 31u);
        if (nxt != g_rx_rd) {
            g_rx_q[g_rx_wr] = k;
            g_rx_wr = nxt;
        }
    }
    return false;
}

static uint8_t b_readline(void) {
    uint8_t len = 0u;
    for (;;) {
        uint8_t c = b_getc_raw();
        if (c == 0x03u) {
            b_puts("^C\r\n");
            g_inbuf[0] = '\0';
            return 0u;
        }
        if (c == '\r' || c == '\n') {
            b_crlf();
            g_inbuf[len] = '\0';
            return len;
        }
        if (c == '\b' || c == 0x7Fu) {
            if (len > 0u) {
                len--;
                sbc_putc('\b');
                sbc_putc(' ');
                sbc_putc('\b');
            }
            continue;
        }
        if (c >= 0x20u && c <= 0x7Eu && len < 54u) {
            g_inbuf[len++] = (char)c;
            b_putc(c);
        }
    }
}

static char upc(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static const char *skip_sp(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

static bool match_kw(const char **pp, const char *kw) {
    const char *p = skip_sp(*pp);
    const char *k = kw;
    while (*k) {
        if (upc(*p) != *k) return false;
        p++;
        k++;
    }
    /* Prevent matching prefix of a longer identifier (e.g. "PRINTX") */
    char nxt = upc(*p);
    if ((nxt >= 'A' && nxt <= 'Z') && upc(kw[strlen(kw) - 1u]) != '$') {
        return false;
    }
    *pp = p;
    return true;
}

/* --- Recursive-Descent 16-bit Signed Expression Parser --- */
static int16_t parse_expr(const char **pp);

static int16_t parse_factor(const char **pp) {
    const char *p = skip_sp(*pp);
    if (*p == '+') {
        p++;
        *pp = p;
        return parse_factor(pp);
    }
    if (*p == '-') {
        p++;
        *pp = p;
        return (int16_t)(-parse_factor(pp));
    }
    if (*p == '(') {
        p++;
        *pp = p;
        int16_t v = parse_expr(pp);
        p = skip_sp(*pp);
        if (*p == ')') p++;
        else b_error("MISSING )");
        *pp = p;
        return v;
    }
    if (match_kw(&p, "ABS")) {
        p = skip_sp(p);
        if (*p == '(') p++;
        *pp = p;
        int16_t v = parse_expr(pp);
        p = skip_sp(*pp);
        if (*p == ')') p++;
        *pp = p;
        return (v < 0) ? (int16_t)(-v) : v;
    }
    if (match_kw(&p, "RND")) {
        p = skip_sp(p);
        if (*p == '(') p++;
        *pp = p;
        int16_t n = parse_expr(pp);
        p = skip_sp(*pp);
        if (*p == ')') p++;
        *pp = p;
        g_rng ^= (uint16_t)(g_rng << 7);
        g_rng ^= (uint16_t)(g_rng >> 9);
        g_rng ^= (uint16_t)(g_rng << 8);
        if (n <= 1) return 0;
        return (int16_t)(g_rng % (uint16_t)n);
    }
    if (match_kw(&p, "PEEK")) {
        p = skip_sp(p);
        if (*p == '(') p++;
        *pp = p;
        uint16_t a = (uint16_t)parse_expr(pp);
        p = skip_sp(*pp);
        if (*p == ')') p++;
        *pp = p;
        return (int16_t)(*((volatile uint8_t *)a));
    }
    if (*p >= '0' && *p <= '9') {
        int16_t v = 0;
        while (*p >= '0' && *p <= '9') {
            v = (int16_t)(v * 10 + (*p - '0'));
            p++;
        }
        *pp = p;
        return v;
    }
    char ch = upc(*p);
    if (ch >= 'A' && ch <= 'Z') {
        *pp = p + 1;
        return g_vars[ch - 'A'];
    }
    b_error("SYNTAX");
    return 0;
}

static int16_t parse_term(const char **pp) {
    int16_t lhs = parse_factor(pp);
    while (!g_err) {
        const char *p = skip_sp(*pp);
        char op = *p;
        if (op != '*' && op != '/' && op != '%') break;
        *pp = p + 1;
        int16_t rhs = parse_factor(pp);
        if (op == '*') {
            lhs = (int16_t)(lhs * rhs);
        } else if (rhs == 0) {
            b_error("DIV BY ZERO");
            return 0;
        } else if (op == '/') {
            lhs = (int16_t)(lhs / rhs);
        } else {
            lhs = (int16_t)(lhs % rhs);
        }
    }
    return lhs;
}

static int16_t parse_expr(const char **pp) {
    int16_t lhs = parse_term(pp);
    while (!g_err) {
        const char *p = skip_sp(*pp);
        char op = *p;
        if (op != '+' && op != '-') break;
        *pp = p + 1;
        int16_t rhs = parse_term(pp);
        lhs = (op == '+') ? (int16_t)(lhs + rhs) : (int16_t)(lhs - rhs);
    }
    return lhs;
}

/* --- Program Line Store Helpers --- */
static int16_t find_line_idx(uint16_t num) {
    for (uint8_t i = 0u; i < g_prog_cnt; i++) {
        if (g_prog[i].num == num) return (int16_t)i;
    }
    return -1;
}

static void store_line(uint16_t num, const char *text) {
    text = skip_sp(text);
    int16_t idx = find_line_idx(num);
    if (*text == '\0') {
        /* Delete line */
        if (idx >= 0) {
            for (uint8_t i = (uint8_t)idx; i + 1u < g_prog_cnt; i++) {
                g_prog[i] = g_prog[i + 1u];
            }
            g_prog_cnt--;
        }
        return;
    }
    if (idx >= 0) {
        strncpy(g_prog[idx].text, text, LINE_TEXT_MAX - 1u);
        g_prog[idx].text[LINE_TEXT_MAX - 1u] = '\0';
        return;
    }
    if (g_prog_cnt >= MAX_LINES) {
        b_error("OUT OF MEMORY");
        return;
    }
    uint8_t pos = 0u;
    while (pos < g_prog_cnt && g_prog[pos].num < num) pos++;
    for (uint8_t i = g_prog_cnt; i > pos; i--) {
        g_prog[i] = g_prog[i - 1u];
    }
    g_prog[pos].num = num;
    strncpy(g_prog[pos].text, text, LINE_TEXT_MAX - 1u);
    g_prog[pos].text[LINE_TEXT_MAX - 1u] = '\0';
    g_prog_cnt++;
}

static void load_demo_program(void) {
    g_prog_cnt = 0u;
    store_line(10, "REM JES-01 Z80 SINE WAVE DEMO");
    store_line(20, "CLS");
    store_line(30, "PRINT \"JES-01 Z84C00 4 MHZ SINE WAVE\"");
    store_line(40, "FOR Y = 0 TO 20");
    store_line(50, "LET X = Y % 12");
    store_line(60, "IF X > 6 THEN LET X = 12 - X");
    store_line(70, "LET P = 4 + X * 5");
    store_line(80, "PRINT TAB(P); \"* JES *\"");
    store_line(90, "NEXT Y");
    store_line(100, "PRINT \"DONE! TYPE LIST OR RUN.\"");
    b_puts("Loaded 10-line DEMO. Type LIST or RUN.\r\n");
}

/* --- Statement Executor --- */
static void exec_stmt(const char *p);

static void run_program(void) {
    if (g_prog_cnt == 0u) return;
    g_running = true;
    g_err = false;
    g_gosub_depth = 0u;
    g_for_depth = 0u;
    g_cur_idx = 0;

    while (g_running && g_cur_idx >= 0 && (uint8_t)g_cur_idx < g_prog_cnt) {
        /* Poll Ctrl+C break between lines without losing type-ahead */
        if (poll_break()) {
            b_puts("\r\nBREAK IN ");
            b_put_i16((int16_t)g_prog[g_cur_idx].num);
            b_crlf();
            g_running = false;
            return;
        }
        g_next_idx = g_cur_idx + 1;
        exec_stmt(g_prog[g_cur_idx].text);
        if (!g_running || g_err) break;
        g_cur_idx = g_next_idx;
    }
    g_running = false;
}

static void exec_stmt(const char *p) {
    p = skip_sp(p);
    if (*p == '\0' || *p == '\'') return;

    if (match_kw(&p, "REM")) return;

    if (match_kw(&p, "CLS")) {
        b_putc(0x0Cu);
        return;
    }

    if (match_kw(&p, "HELP")) {
        b_puts("JES Z80 TINY BASIC Commands:\r\n");
        b_puts(" PRINT, LET, INPUT, IF..THEN, GOTO\r\n");
        b_puts(" GOSUB/RETURN, FOR..TO..STEP/NEXT\r\n");
        b_puts(" PEEK, POKE, ABS, RND, TAB, CHR$\r\n");
        b_puts(" LIST, RUN, NEW, CLS, DEMO (Ctrl+C)\r\n");
        return;
    }

    if (match_kw(&p, "NEW")) {
        g_prog_cnt = 0u;
        memset(g_vars, 0, sizeof(g_vars));
        b_puts("Cleared.\r\n");
        return;
    }

    if (match_kw(&p, "DEMO")) {
        load_demo_program();
        return;
    }

#ifdef CPM_COM
    if (match_kw(&p, "BYE") || match_kw(&p, "SYSTEM")) {
        cpm_exit();
        return;
    }

    if (match_kw(&p, "LOAD")) {
        static uint8_t fcb[36];
        static uint8_t dma[128];
        p = skip_sp(p);
        if (*p == '"') p++;
        memset(fcb, 0, sizeof(fcb));
        memset(fcb + 1, ' ', 11u);
        uint8_t ni = 0u;
        while (*p && *p != '"' && *p != ' ' && *p != '.') {
            if (ni < 8u) fcb[1u + ni++] = (uint8_t)upc(*p);
            p++;
        }
        if (*p == '.') {
            p++;
            uint8_t ei = 0u;
            while (*p && *p != '"' && *p != ' ') {
                if (ei < 3u) fcb[9u + ei++] = (uint8_t)upc(*p);
                p++;
            }
        } else {
            fcb[9] = 'B'; fcb[10] = 'A'; fcb[11] = 'S';
        }
        if (cpm_bdos_open(fcb) == 0xFFu) {
            b_error("FILE NOT FOUND");
            return;
        }
        g_prog_cnt = 0u;
        cpm_bdos_setdma(dma);
        char lbuf[64];
        uint8_t llen = 0u;
        bool done = false;
        while (!done && cpm_bdos_read(fcb) == 0u) {
            for (uint8_t i = 0u; i < 128u; i++) {
                uint8_t ch = dma[i];
                if (ch == 0x1Au || ch == 0x00u) { done = true; break; }
                if (ch == '\r') continue;
                if (ch == '\n') {
                    lbuf[llen] = '\0';
                    const char *lp = skip_sp(lbuf);
                    if (*lp >= '0' && *lp <= '9') {
                        uint16_t ln = 0u;
                        while (*lp >= '0' && *lp <= '9') { ln = (uint16_t)(ln * 10u + (uint16_t)(*lp - '0')); lp++; }
                        if (ln > 0u) store_line(ln, lp);
                    }
                    llen = 0u;
                } else if (ch >= 0x20u && ch <= 0x7Eu && llen < 62u) {
                    lbuf[llen++] = (char)ch;
                }
            }
        }
        if (llen > 0u) {
            lbuf[llen] = '\0';
            const char *lp = skip_sp(lbuf);
            if (*lp >= '0' && *lp <= '9') {
                uint16_t ln = 0u;
                while (*lp >= '0' && *lp <= '9') { ln = (uint16_t)(ln * 10u + (uint16_t)(*lp - '0')); lp++; }
                if (ln > 0u) store_line(ln, lp);
            }
        }
        b_puts("Loaded ");
        b_put_i16((int16_t)g_prog_cnt);
        b_puts(" lines.\r\n");
        return;
    }
#endif

    if (match_kw(&p, "LIST")) {
        for (uint8_t i = 0u; i < g_prog_cnt; i++) {
            b_put_i16((int16_t)g_prog[i].num);
            b_putc(' ');
            b_puts(g_prog[i].text);
            b_crlf();
        }
        return;
    }

    if (match_kw(&p, "RUN")) {
        run_program();
        return;
    }

    if (match_kw(&p, "END") || match_kw(&p, "STOP")) {
        g_running = false;
        return;
    }

    if (match_kw(&p, "PRINT") || *p == '?') {
        if (*p == '?') p++;
        bool trailing_semi = false;
        p = skip_sp(p);
        while (*p && *p != ':' && !g_err) {
            trailing_semi = false;
            if (*p == '"') {
                p++;
                while (*p && *p != '"') b_putc((uint8_t)*p++);
                if (*p == '"') p++;
            } else if (match_kw(&p, "CHR$")) {
                p = skip_sp(p);
                if (*p == '(') p++;
                int16_t ch = parse_expr(&p);
                p = skip_sp(p);
                if (*p == ')') p++;
                b_putc((uint8_t)(ch & 0x7Fu));
            } else if (match_kw(&p, "TAB")) {
                p = skip_sp(p);
                if (*p == '(') p++;
                int16_t target = parse_expr(&p);
                p = skip_sp(p);
                if (*p == ')') p++;
                if (target < 0) target = 0;
                if (target > 40) target = 40;
                while (g_col < (uint8_t)target) b_putc(' ');
            } else {
                int16_t v = parse_expr(&p);
                if (!g_err) b_put_i16(v);
            }
            p = skip_sp(p);
            if (*p == ';') {
                trailing_semi = true;
                p = skip_sp(p + 1);
            } else if (*p == ',') {
                trailing_semi = true;
                uint8_t next_tab = (uint8_t)((g_col + 8u) & ~7u);
                if (next_tab >= 40u) b_crlf();
                else while (g_col < next_tab) b_putc(' ');
                p = skip_sp(p + 1);
            } else {
                break;
            }
        }
        if (!trailing_semi && !g_err) b_crlf();
        return;
    }

    if (match_kw(&p, "GOTO")) {
        int16_t target = parse_expr(&p);
        if (g_err) return;
        int16_t idx = find_line_idx((uint16_t)target);
        if (idx < 0) { b_error("NO SUCH LINE"); return; }
        g_next_idx = idx;
        return;
    }

    if (match_kw(&p, "GOSUB")) {
        int16_t target = parse_expr(&p);
        if (g_err) return;
        if (g_gosub_depth >= GOSUB_MAX) { b_error("STACK FULL"); return; }
        int16_t idx = find_line_idx((uint16_t)target);
        if (idx < 0) { b_error("NO SUCH LINE"); return; }
        g_gosub_sp[g_gosub_depth++] = g_next_idx;
        g_next_idx = idx;
        return;
    }

    if (match_kw(&p, "RETURN")) {
        if (g_gosub_depth == 0u) { b_error("RETURN WITHOUT GOSUB"); return; }
        g_next_idx = g_gosub_sp[--g_gosub_depth];
        return;
    }

    if (match_kw(&p, "IF")) {
        int16_t lhs = parse_expr(&p);
        if (g_err) return;
        p = skip_sp(p);
        uint8_t rel = 0u; /* 1:= 2:<> 3:< 4:<= 5:> 6:>= */
        if (p[0] == '<' && p[1] == '>')      { rel = 2u; p += 2; }
        else if (p[0] == '<' && p[1] == '=') { rel = 4u; p += 2; }
        else if (p[0] == '>' && p[1] == '=') { rel = 6u; p += 2; }
        else if (p[0] == '=')                { rel = 1u; p += 1; }
        else if (p[0] == '<')                { rel = 3u; p += 1; }
        else if (p[0] == '>')                { rel = 5u; p += 1; }
        else { b_error("RELOP"); return; }
        int16_t rhs = parse_expr(&p);
        if (g_err) return;

        bool cond = false;
        switch (rel) {
            case 1u: cond = (lhs == rhs); break;
            case 2u: cond = (lhs != rhs); break;
            case 3u: cond = (lhs <  rhs); break;
            case 4u: cond = (lhs <= rhs); break;
            case 5u: cond = (lhs >  rhs); break;
            case 6u: cond = (lhs >= rhs); break;
        }
        (void)match_kw(&p, "THEN");
        if (!cond) return;
        p = skip_sp(p);
        if (*p >= '0' && *p <= '9') {
            int16_t target = parse_expr(&p);
            int16_t idx = find_line_idx((uint16_t)target);
            if (idx < 0) b_error("NO SUCH LINE");
            else g_next_idx = idx;
        } else {
            exec_stmt(p);
        }
        return;
    }

    if (match_kw(&p, "FOR")) {
        p = skip_sp(p);
        char v = upc(*p++);
        if (v < 'A' || v > 'Z') { b_error("FOR VAR"); return; }
        p = skip_sp(p);
        if (*p != '=') { b_error("FOR ="); return; }
        p++;
        int16_t start = parse_expr(&p);
        if (!match_kw(&p, "TO")) { b_error("FOR TO"); return; }
        int16_t limit = parse_expr(&p);
        int16_t step = 1;
        if (match_kw(&p, "STEP")) step = parse_expr(&p);
        if (g_err) return;

        g_vars[v - 'A'] = start;
        if (g_for_depth >= FOR_MAX) { b_error("FOR OVERFLOW"); return; }
        for_frame_t *f = &g_for_stk[g_for_depth++];
        f->var_idx  = (uint8_t)(v - 'A');
        f->limit    = limit;
        f->step     = step;
        f->line_idx = g_next_idx;
        return;
    }

    if (match_kw(&p, "NEXT")) {
        if (g_for_depth == 0u) { b_error("NEXT WITHOUT FOR"); return; }
        for_frame_t *f = &g_for_stk[g_for_depth - 1u];
        int16_t nv = (int16_t)(g_vars[f->var_idx] + f->step);
        g_vars[f->var_idx] = nv;
        bool cont = (f->step >= 0) ? (nv <= f->limit) : (nv >= f->limit);
        if (cont) {
            g_next_idx = f->line_idx;
        } else {
            g_for_depth--;
        }
        return;
    }

    if (match_kw(&p, "INPUT")) {
        p = skip_sp(p);
        if (*p == '"') {
            p++;
            while (*p && *p != '"') b_putc((uint8_t)*p++);
            if (*p == '"') p++;
            p = skip_sp(p);
            if (*p == ';' || *p == ',') p = skip_sp(p + 1);
        }
        char v = upc(*p);
        if (v < 'A' || v > 'Z') { b_error("INPUT VAR"); return; }
        b_puts("? ");
        b_readline();
        const char *ip = skip_sp(g_inbuf);
        g_vars[v - 'A'] = parse_expr(&ip);
        return;
    }

    if (match_kw(&p, "POKE")) {
        uint16_t addr = (uint16_t)parse_expr(&p);
        p = skip_sp(p);
        if (*p != ',') { b_error("POKE ,"); return; }
        p++;
        uint8_t val = (uint8_t)(parse_expr(&p) & 0xFF);
        if (!g_err) *((volatile uint8_t *)addr) = val;
        return;
    }

    /* Assignment: [LET] <A..Z> = <expr> */
    (void)match_kw(&p, "LET");
    p = skip_sp(p);
    char v = upc(*p);
    if (v >= 'A' && v <= 'Z') {
        const char *q = skip_sp(p + 1);
        if (*q == '=') {
            q++;
            int16_t val = parse_expr(&q);
            if (!g_err) g_vars[v - 'A'] = val;
            return;
        }
    }
    b_error("SYNTAX");
}

void main(void) {
    b_putc(0x0Cu);
    b_puts("========================================\r\n");
#ifdef CPM_COM
    b_puts("  JES-01 Z80 TINY BASIC (CP/M .COM)\r\n");
    b_puts("  Z84C00 4.00 MHz | BDOS ($0005)\r\n");
    b_puts("  Type LOAD SINE.BAS, DEMO, or BYE\r\n");
    b_puts("========================================\r\n\r\n");
#else
    b_puts("  JES-01 Z80 TINY BASIC v1.0 (MIT)\r\n");
    b_puts("  Z84C00 4.00 MHz | MC6850 ($80/$81)\r\n");
    b_puts("  48 KB RAM Free  | 16-bit Integer\r\n");
    b_puts("========================================\r\n");
    b_puts("Type HELP, DEMO then RUN, or code!\r\n\r\n");
#endif

    for (;;) {
        b_puts("OK\r\n");
        if (b_readline() == 0u) continue;
        const char *p = skip_sp(g_inbuf);
        if (*p == '\0') continue;
        if (*p >= '0' && *p <= '9') {
            uint16_t lnum = 0u;
            while (*p >= '0' && *p <= '9') {
                lnum = (uint16_t)(lnum * 10u + (uint16_t)(*p - '0'));
                p++;
            }
            if (lnum == 0u) { b_error("LINE 0"); continue; }
            store_line(lnum, p);
        } else {
            g_err = false;
            g_cur_idx = -1;
            exec_stmt(p);
        }
    }
}
