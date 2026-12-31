#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#include "pico.h" /* First: the font belongs in the SRAM too */
#endif
#include "jes_term80.h"
#include "jes_font_8x16.h"
#include <string.h>

#ifndef __not_in_flash_func
#define __not_in_flash_func(fn) fn
#endif

/* Attributes, in the upper half of a cell */
#define ATTR_REVERSE   1u
#define ATTR_BOLD      2u
#define ATTR_UNDERLINE 4u

/* Kinds of colour in pixels[] */
enum { PIX_NORMAL = 0, PIX_REVERSE = 1, PIX_BOLD = 2, PIX_BAR = 3 };

enum { ST_TEXT = 0, ST_ESC, ST_CSI, ST_SKIP };

static uint32_t rgb565(uint32_t rgb) {
    return ((rgb >> 8) & 0xF800u) | ((rgb >> 5) & 0x07E0u) | ((rgb >> 3) & 0x001Fu);
}

static void make_pixels(uint32_t table[16][2], uint32_t fg_rgb, uint32_t bg_rgb) {
    const uint32_t fg = rgb565(fg_rgb), bg = rgb565(bg_rgb);
    for (uint32_t bits = 0; bits < 16u; bits++) {
        table[bits][0] = ((bits & 8u) ? fg : bg) | ((bits & 4u) ? fg : bg) << 16;
        table[bits][1] = ((bits & 2u) ? fg : bg) | ((bits & 1u) ? fg : bg) << 16;
    }
}

/* The colours of the 42-column terminal: amber, green, white on navy */
void jes_term80_set_theme(jes_term80_t *t, uint8_t theme) {
    static const uint32_t k_colour[3][6] = { /* text, screen, bold, bar text, bar, divider */
        { 0xFFB830u, 0x120A02u, 0xFFE8A0u, 0xFFD870u, 0x261504u, 0x7A460Au },
        { 0x48FF70u, 0x031206u, 0xC8FFD4u, 0x98FFB0u, 0x082410u, 0x1A6E2Cu },
        { 0xD8E4F8u, 0x081022u, 0xFFFFFFu, 0x58D8FFu, 0x122244u, 0x2A5890u },
    };
    t->theme = (uint8_t)(theme % 3u);
    const uint32_t *c = k_colour[t->theme];
    make_pixels(t->pixels[PIX_NORMAL], c[0], c[1]);
    make_pixels(t->pixels[PIX_REVERSE], c[1], c[0]);
    make_pixels(t->pixels[PIX_BOLD], c[2], c[1]);
    make_pixels(t->pixels[PIX_BAR], c[3], c[4]);
    t->divider = rgb565(c[5]) * 0x10001u;
}

void jes_term80_set_bar(jes_term80_t *t, const char *left, const char *right) {
    const size_t l = strlen(left), r = strlen(right);
    memset(t->bar, ' ', sizeof(t->bar));
    memcpy(t->bar + 1, left, (l < 50u) ? l : 50u);
    if (r <= 25u) memcpy(t->bar + JES_TERM80_COLS - 1u - r, right, r);
}

/* ============================================================================
 * Text
 * ============================================================================ */

static void __not_in_flash_func(clear)(jes_term80_t *t, uint32_t row, uint32_t from, uint32_t to) {
    uint16_t *c = t->cell[t->order[row]];
    for (uint32_t i = from; i < to && i < JES_TERM80_COLS; i++) c[i] = ' ';
}

/* Move the lines first..last by `n`, up if it is positive. New lines are empty. */
static void __not_in_flash_func(scroll)(jes_term80_t *t, uint32_t first, uint32_t last, int32_t n) {
    const uint32_t lines = last - first + 1u;
    uint8_t old[JES_TERM80_ROWS];
    uint32_t by = (uint32_t)((n < 0) ? -n : n);
    if (by > lines) by = lines;
    const uint32_t shift = (n < 0) ? lines - by : by;
    memcpy(old, t->order, sizeof(old));
    for (uint32_t i = 0; i < lines; i++) t->order[first + i] = old[first + (i + shift) % lines];
    for (uint32_t i = 0; i < by; i++) clear(t, (n < 0) ? first + i : last - i, 0u, JES_TERM80_COLS);
}

static void __not_in_flash_func(line_feed)(jes_term80_t *t) {
    if (t->row == t->bottom)                  scroll(t, t->top, t->bottom, 1);
    else if (t->row < JES_TERM80_ROWS - 1u) t->row++;
}

static void __not_in_flash_func(put_char)(jes_term80_t *t, uint8_t ch) {
    if (t->wrap_next) {
        t->wrap_next = false;
        t->col = 0u;
        line_feed(t);
    }
    t->cell[t->order[t->row]][t->col] = (uint16_t)(ch | (uint32_t)t->attr << 8);
    if (t->col < JES_TERM80_COLS - 1u) t->col++;
    else                               t->wrap_next = t->wrap_on;
}

static void go_to(jes_term80_t *t, int32_t row, int32_t col) {
    const int32_t first = t->origin ? t->top : 0, last = t->origin ? t->bottom : (int32_t)JES_TERM80_ROWS - 1;
    row += first;
    if (row < first) row = first;
    if (row > last)  row = last;
    if (col < 0) col = 0;
    if (col > (int32_t)JES_TERM80_COLS - 1) col = (int32_t)JES_TERM80_COLS - 1;
    t->row = (uint8_t)row;
    t->col = (uint8_t)col;
    t->wrap_next = false;
}

static void reset_modes(jes_term80_t *t) {
    t->row = t->col = t->attr = t->top = 0u;
    t->bottom = JES_TERM80_ROWS - 1u;
    t->saved_row = t->saved_col = t->saved_attr = 0u;
    t->wrap_next = t->origin = false;
    t->wrap_on   = t->cursor_on = true;
    t->state     = ST_TEXT;
    for (uint32_t r = 0; r < JES_TERM80_ROWS; r++) {
        t->order[r] = (uint8_t)r;
        clear(t, r, 0u, JES_TERM80_COLS);
    }
}

static void reply(jes_term80_t *t, const char *s) {
    while (t->reply && *s) t->reply(t->user, (uint8_t)*s++);
}

static void reply_position(jes_term80_t *t) {
    const uint32_t v[2] = { t->row + 1u - (t->origin ? t->top : 0u), t->col + 1u };
    char s[12];
    uint32_t n = 0u;
    s[n++] = 0x1B;
    s[n++] = '[';
    for (uint32_t i = 0; i < 2u; i++) {
        if (v[i] >= 10u) s[n++] = (char)('0' + v[i] / 10u);
        s[n++] = (char)('0' + v[i] % 10u);
        s[n++] = i ? 'R' : ';';
    }
    s[n] = '\0';
    reply(t, s);
}

static void set_attributes(jes_term80_t *t) {
    for (uint32_t i = 0; i < t->params; i++) {
        switch (t->param[i]) {
            case 0u:  t->attr = 0u; break;
            case 1u:  t->attr |= ATTR_BOLD; break;
            case 4u:  t->attr |= ATTR_UNDERLINE; break;
            case 7u:  t->attr |= ATTR_REVERSE; break;
            case 22u: t->attr &= (uint8_t)~ATTR_BOLD; break;
            case 24u: t->attr &= (uint8_t)~ATTR_UNDERLINE; break;
            case 27u: t->attr &= (uint8_t)~ATTR_REVERSE; break;
            default: break;
        }
    }
}

/* ESC [ ... `ch` */
static void control_sequence(jes_term80_t *t, uint8_t ch) {
    const int32_t  p0 = t->param[0], p1 = (t->params > 1u) ? t->param[1] : 0;
    const int32_t  n  = (p0 > 0) ? p0 : 1; /* How often. Nothing and 0 mean once. */
    const uint32_t many = (n > 80) ? 80u : (uint32_t)n;
    const int32_t  row = (int32_t)t->row - (t->origin ? t->top : 0);
    uint16_t *line = t->cell[t->order[t->row]];

    if (t->private_mark != 0u) { /* ESC [ ? ... h and l */
        if (t->private_mark != '?' || (ch != 'h' && ch != 'l')) return;
        for (uint32_t i = 0; i < t->params; i++) {
            if (t->param[i] == 6u) {
                t->origin = ch == 'h';
                go_to(t, 0, 0);
            }
            if (t->param[i] == 7u)  t->wrap_on = ch == 'h';
            if (t->param[i] == 25u) t->cursor_on = ch == 'h';
        }
        return;
    }
    switch (ch) {
        case 'A': go_to(t, (row - n < 0) ? 0 : row - n, t->col); break;
        case 'B': case 'e': go_to(t, row + n, t->col); break;
        case 'C': case 'a': go_to(t, row, t->col + n); break;
        case 'D': go_to(t, row, t->col - n); break;
        case 'E': go_to(t, row + n, 0); break;
        case 'F': go_to(t, (row - n < 0) ? 0 : row - n, 0); break;
        case 'G': case '`': go_to(t, row, n - 1); break;
        case 'd': go_to(t, n - 1, t->col); break;
        case 'H': case 'f': go_to(t, n - 1, (p1 > 0) ? p1 - 1 : 0); break;
        case 'J':
            if (p0 == 0) {
                clear(t, t->row, t->col, JES_TERM80_COLS);
                for (uint32_t r = t->row + 1u; r < JES_TERM80_ROWS; r++) clear(t, r, 0u, JES_TERM80_COLS);
            } else if (p0 == 1) {
                for (uint32_t r = 0; r < t->row; r++) clear(t, r, 0u, JES_TERM80_COLS);
                clear(t, t->row, 0u, t->col + 1u);
            } else {
                for (uint32_t r = 0; r < JES_TERM80_ROWS; r++) clear(t, r, 0u, JES_TERM80_COLS);
            }
            t->wrap_next = false;
            break;
        case 'K': clear(t, t->row, (p0 == 0) ? t->col : 0u, (p0 == 1) ? t->col + 1u : JES_TERM80_COLS); t->wrap_next = false; break;
        case 'L': case 'M':
            if (t->row < t->top || t->row > t->bottom) break;
            scroll(t, t->row, t->bottom, (ch == 'M') ? (int32_t)many : -(int32_t)many);
            t->col = 0u;
            t->wrap_next = false;
            break;
        case 'S': scroll(t, t->top, t->bottom, (int32_t)many); break;
        case 'T': scroll(t, t->top, t->bottom, -(int32_t)many); break;
        case 'P': case '@': {
            const uint32_t left = JES_TERM80_COLS - t->col, by = (many < left) ? many : left;
            if (ch == 'P') {
                memmove(line + t->col, line + t->col + by, (left - by) * sizeof(line[0]));
                clear(t, t->row, JES_TERM80_COLS - by, JES_TERM80_COLS);
            } else {
                memmove(line + t->col + by, line + t->col, (left - by) * sizeof(line[0]));
                clear(t, t->row, t->col, t->col + by);
            }
            t->wrap_next = false;
            break;
        }
        case 'X': clear(t, t->row, t->col, t->col + many); break;
        case 'm': set_attributes(t); break;
        case 'n':
            if (p0 == 5) reply(t, "\x1B[0n");
            if (p0 == 6) reply_position(t);
            break;
        case 'c': reply(t, "\x1B[?1;2c"); break;
        case 'r': {
            const int32_t last = (p1 > 0 && p1 < (int32_t)JES_TERM80_ROWS) ? p1 : (int32_t)JES_TERM80_ROWS;
            if (n < last) {
                t->top    = (uint8_t)(n - 1);
                t->bottom = (uint8_t)(last - 1);
                go_to(t, 0, 0);
            }
            break;
        }
        case 's': t->saved_row = t->row; t->saved_col = t->col; t->saved_attr = t->attr; break;
        case 'u': t->row = t->saved_row; t->col = t->saved_col; t->attr = t->saved_attr; t->wrap_next = false; break;
        default: break;
    }
}

static void escape(jes_term80_t *t, uint8_t ch) {
    t->state = ST_TEXT;
    switch (ch) {
        case '[':
            t->state = ST_CSI;
            t->private_mark = 0u;
            t->params = 1u;
            memset(t->param, 0, sizeof(t->param));
            break;
        case '(': case ')': case '#': case '%': case ' ': t->state = ST_SKIP; break; /* One more character, not used */
        case '7': t->saved_row = t->row; t->saved_col = t->col; t->saved_attr = t->attr; break;
        case '8': t->row = t->saved_row; t->col = t->saved_col; t->attr = t->saved_attr; t->wrap_next = false; break;
        case 'E': t->col = 0u; /* fall through */
        case 'D': t->wrap_next = false; line_feed(t); break;
        case 'M':
            t->wrap_next = false;
            if (t->row == t->top) scroll(t, t->top, t->bottom, -1);
            else if (t->row > 0u) t->row--;
            break;
        case 'Z': reply(t, "\x1B[?1;2c"); break;
        case 'c': reset_modes(t); break;
        default: break;
    }
}

bool __not_in_flash_func(jes_term80_putc)(jes_term80_t *t, uint8_t ch) {
    ch &= 0x7Fu;
    if (ch < 0x20u) { /* Control characters work in the middle of a sequence too */
        switch (ch) {
            case 0x07u: return true;
            case 0x08u:
                if (t->col > 0u && !t->wrap_next) t->col--;
                t->wrap_next = false;
                break;
            case 0x09u: {
                const uint32_t to = (t->col | 7u) + 1u;
                t->col = (uint8_t)((to < JES_TERM80_COLS) ? to : JES_TERM80_COLS - 1u);
                break;
            }
            case 0x0Au: case 0x0Bu: case 0x0Cu: t->wrap_next = false; line_feed(t); break;
            case 0x0Du: t->col = 0u; t->wrap_next = false; break;
            case 0x18u: case 0x1Au: t->state = ST_TEXT; break;
            case 0x1Bu: t->state = ST_ESC; break;
            default: break;
        }
        return false;
    }
    switch (t->state) {
        case ST_TEXT: if (ch != 0x7Fu) put_char(t, ch); break;
        case ST_ESC:  escape(t, ch); break;
        case ST_CSI:
            if (ch >= '0' && ch <= '9') {
                uint16_t *p = &t->param[t->params - 1u];
                if (*p < 1000u) *p = (uint16_t)(*p * 10u + (ch - '0'));
            } else if (ch == ';') {
                if (t->params < 8u) t->params++;
            } else if (ch >= 0x3Cu && ch <= 0x3Fu) {
                t->private_mark = ch;
            } else if (ch >= 0x40u) {
                t->state = ST_TEXT;
                control_sequence(t, ch);
            }
            break;
        default: t->state = ST_TEXT; break;
    }
    return false;
}

void jes_term80_init(jes_term80_t *t, uint8_t theme, void (*reply_fn)(void *user, uint8_t ch), void *user) {
    memset(t, 0, sizeof(*t));
    t->reply = reply_fn;
    t->user  = user;
    memset(t->bar, ' ', sizeof(t->bar));
    jes_term80_set_theme(t, theme);
    reset_modes(t);
}

void jes_term80_frame(jes_term80_t *t) {
    t->blink++;
}

/* ============================================================================
 * Picture
 * ============================================================================ */

static inline __attribute__((always_inline)) void draw_letter(uint32_t *out, uint32_t bits, const uint32_t (*pix)[2]) {
    const uint32_t *l = pix[bits >> 4], *r = pix[bits & 15u];
    out[0] = l[0];
    out[1] = l[1];
    out[2] = r[0];
    out[3] = r[1];
}

static inline __attribute__((always_inline)) void fill(uint32_t *out, uint32_t v) {
    for (uint32_t i = 0; i < JES_TERM80_WIDTH / 2u; i += 4u) out[i] = out[i + 1u] = out[i + 2u] = out[i + 3u] = v;
}

void __not_in_flash_func(jes_term80_draw)(const jes_term80_t *t, uint32_t y, uint32_t *out) {
    if (y < JES_TERM80_BAR) {
        if (y >= 3u && y < 19u) {
            const uint8_t *font = &k_jes_font_8x16[0][y - 3u];
            for (uint32_t c = 0; c < JES_TERM80_COLS; c++) {
                draw_letter(out + c * 4u, font[(uint32_t)(t->bar[c] & 0x7F) * 16u], t->pixels[PIX_BAR]);
            }
        } else {
            fill(out, (y == 21u) ? t->divider : (y > 21u) ? t->pixels[PIX_NORMAL][0][0] : t->pixels[PIX_BAR][0][0]);
        }
        return;
    }
    const uint32_t row = (y - JES_TERM80_BAR) / JES_TERM80_LINE, sub = (y - JES_TERM80_BAR) % JES_TERM80_LINE;
    if (row >= JES_TERM80_ROWS) {
        fill(out, t->pixels[PIX_NORMAL][0][0]);
        return;
    }
    const uint16_t *cell = t->cell[t->order[row] % JES_TERM80_ROWS];
    const uint8_t  *font = &k_jes_font_8x16[0][sub & 15u]; /* Lines 16 and 17 are empty, below */
    const uint32_t  ink  = (sub < 16u) ? 0xFFu : 0u, under = (sub == 16u) ? 0xFFu : 0u;
    for (uint32_t c = 0; c < JES_TERM80_COLS; c++) {
        const uint32_t v = cell[c];
        uint32_t bits = font[(v & 0x7Fu) * 16u] & ink;
        if (__builtin_expect(v < 0x100u, 1)) {
            draw_letter(out, bits, t->pixels[PIX_NORMAL]);
        } else {
            const uint32_t attr = v >> 8;
            if (attr & ATTR_UNDERLINE) bits |= under;
            if (attr & ATTR_BOLD)      bits |= bits >> 1;
            draw_letter(out, bits, t->pixels[(attr & ATTR_REVERSE) ? PIX_REVERSE : (attr & ATTR_BOLD) ? PIX_BOLD : PIX_NORMAL]);
        }
        out += 4;
    }
    if (row == t->row && t->cursor_on && (t->blink & 32u) == 0u) { /* A block, about once a second */
        const uint32_t v = cell[t->col], bits = font[(v & 0x7Fu) * 16u] & ink;
        draw_letter(out - (JES_TERM80_COLS - t->col) * 4u, bits, t->pixels[(v & (ATTR_REVERSE << 8)) ? PIX_NORMAL : PIX_REVERSE]);
    }
}
