#ifndef JES_TERM80_H
#define JES_TERM80_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A terminal with 80 columns and 24 lines for the full 640x480 picture. It knows the part of the VT100 that Micronix uses
 * (termcap entry "vt100"), and a bit more. It draws one line of pixels at a time, so the console needs no frame buffer.
 */
#define JES_TERM80_COLS    80u
#define JES_TERM80_ROWS    24u
#define JES_TERM80_WIDTH   640u
#define JES_TERM80_HEIGHT  480u

#define JES_TERM80_BAR     24u /* Pixel lines above the text: a bar with the name of the machine */
#define JES_TERM80_LINE    18u /* Pixel lines per text line: 16 for the letters, 2 between them */

typedef struct jes_term80 {
    uint16_t cell[JES_TERM80_ROWS][JES_TERM80_COLS]; /* Character, and attributes in the upper half */
    uint8_t  order[JES_TERM80_ROWS];                 /* Which cell[] a line of the screen is. Scrolling only changes this. */
    char     bar[JES_TERM80_COLS];
    uint32_t pixels[4][16][2];                       /* 4 bits of a letter -> 4 pixels as RGB565, for each kind of colour */
    uint32_t divider;

    uint8_t  row, col, top, bottom, attr;
    uint8_t  saved_row, saved_col, saved_attr;
    bool     wrap_next;                              /* The last column is written: the next character starts a new line */
    bool     wrap_on, origin, cursor_on;
    uint8_t  theme;
    volatile uint8_t blink;

    uint8_t  state, private_mark, params;
    uint16_t param[8];

    void   (*reply)(void *user, uint8_t ch);         /* Answers to the program, as if they were typed */
    void    *user;
} jes_term80_t;

void jes_term80_init(jes_term80_t *t, uint8_t theme, void (*reply)(void *user, uint8_t ch), void *user);
void jes_term80_set_theme(jes_term80_t *t, uint8_t theme); /* JES_TERM_THEME_... */
void jes_term80_set_bar(jes_term80_t *t, const char *left, const char *right);

/* True if it was the bell */
bool jes_term80_putc(jes_term80_t *t, uint8_t ch);

/* 60 times a second, for the cursor */
void jes_term80_frame(jes_term80_t *t);

/* Pixel line 0..479 as 320 words. Each word is two pixels in RGB565, the left one in the lower half. */
void jes_term80_draw(const jes_term80_t *t, uint32_t y, uint32_t *out);

#ifdef __cplusplus
}
#endif

#endif /* JES_TERM80_H */
