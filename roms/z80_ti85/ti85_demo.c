/*
 * JES-01 MIT-Licensed TI-85 Hardware Self-Test & Graphing Demo (Z80 C11 / SDCC)
 *
 * Exercises every TI-85 ASIC subsystem on JES-01 Z80 silicon:
 *   - Port $00: LCD VRAM base ($3C -> $FC00-$FFFF, 128x64 1bpp MSB-first)
 *   - Port $01: 7x8 active-low keypad matrix (F1-F4 curve select on row 6)
 *   - Port $02: 5-bit contrast control
 *   - Port $03: LCD power-on + 240 Hz IM 1 timer IRQ
 *   - Port $05: 16 KB ROM bank switching (reads signature & sine LUT from Page 3)
 *   - 32 KB RAM ($8000-$FFFF) with test telemetry at $8000-$8003
 */

#include <stdint.h>

extern void     ti85_out(uint8_t port, uint8_t val);
extern uint8_t  ti85_in(uint8_t port);
extern void     ti85_halt(void);
extern volatile uint16_t ti85_ticks;

#define LCD_VRAM   ((volatile uint8_t *)0xFC00)
#define TEST_MAGIC ((volatile uint8_t *)0x8000) /* [0]='J' [1]='S' [2]=page3_ok [3]=active_curve */
#define PAGE3_BASE ((const volatile uint8_t *)0x4000)

/* Compact 3x5 uppercase/digit micro-font for crisp 128x64 LCD labels */
static const uint8_t k_font3x5[][5] = {
    /* 0:' ' */ {0,0,0,0,0},
    /* 1:'0' */ {7,5,5,5,7},
    /* 2:'1' */ {2,6,2,2,7},
    /* 3:'2' */ {7,1,7,4,7},
    /* 4:'3' */ {7,1,7,1,7},
    /* 5:'4' */ {5,5,7,1,1},
    /* 6:'A' */ {2,5,7,5,5},
    /* 7:'C' */ {7,4,4,4,7},
    /* 8:'D' */ {6,5,5,5,6},
    /* 9:'E' */ {7,4,6,4,7},
    /* 10:'F' */ {7,4,6,4,4},
    /* 11:'I' */ {7,2,2,2,7},
    /* 12:'M' */ {5,7,5,5,5},
    /* 13:'N' */ {5,7,7,5,5},
    /* 14:'O' */ {7,5,5,5,7},
    /* 15:'P' */ {7,5,7,4,4},
    /* 16:'S' */ {7,4,7,1,7},
    /* 17:'X' */ {5,5,2,5,5},
    /* 18:'Y' */ {5,5,2,2,2},
    /* 19:'=' */ {0,7,0,7,0},
    /* 20:'^' */ {2,5,0,0,0},
    /* 21:':' */ {0,2,0,2,0},
    /* 22:'+' */ {0,2,7,2,0},
    /* 23:'(' */ {2,4,4,4,2},
    /* 24:')' */ {2,1,1,1,2},
};

static uint8_t glyph_idx(char c) {
    switch (c) {
        case '0': return 1; case '1': return 2; case '2': return 3; case '3': return 4; case '4': return 5;
        case 'A': return 6; case 'C': return 7; case 'D': return 8; case 'E': return 9; case 'F': return 10;
        case 'I': return 11; case 'M': return 12; case 'N': return 13; case 'O': return 14; case 'P': return 15;
        case 'S': return 16; case 'X': return 17; case 'Y': return 18; case '=': return 19; case '^': return 20;
        case ':': return 21; case '+': return 22; case '(': return 23; case ')': return 24;
        default: return 0;
    }
}

static void lcd_clear(void) {
    for (uint16_t i = 0; i < 1024; i++) {
        LCD_VRAM[i] = 0;
    }
}

static void lcd_pset(uint8_t x, uint8_t y, uint8_t on) {
    if (x >= 128 || y >= 64) return;
    uint16_t off = ((uint16_t)y << 4) | (x >> 3);
    uint8_t mask = (uint8_t)(0x80u >> (x & 7u));
    if (on) LCD_VRAM[off] |= mask;
    else    LCD_VRAM[off] &= (uint8_t)~mask;
}

static void lcd_draw_str(uint8_t x, uint8_t y, const char *s, uint8_t inv) {
    while (*s) {
        uint8_t gi = glyph_idx(*s++);
        for (uint8_t row = 0; row < 5; row++) {
            uint8_t bits = k_font3x5[gi][row];
            for (uint8_t col = 0; col < 3; col++) {
                uint8_t px = (bits & (4u >> col)) ? 1u : 0u;
                lcd_pset((uint8_t)(x + col), (uint8_t)(y + row), inv ? (uint8_t)(1u - px) : px);
            }
        }
        x += 4;
    }
}

static void lcd_vline(uint8_t x, uint8_t y0, uint8_t y1) {
    if (y0 > y1) { uint8_t t = y0; y0 = y1; y1 = t; }
    for (uint8_t y = y0; y <= y1; y++) lcd_pset(x, y, 1);
}

static int8_t g_sin_lut[128];

static void load_page3_lut(void) {
    ti85_out(0x05, 3); /* Switch $4000-$7FFF to ROM Page 3 */
    uint8_t ok = (PAGE3_BASE[0] == 'J' && PAGE3_BASE[1] == 'S' &&
                  PAGE3_BASE[2] == '8' && PAGE3_BASE[3] == '5') ? 1u : 0u;
    for (uint8_t i = 0; i < 128; i++) {
        g_sin_lut[i] = (int8_t)PAGE3_BASE[4u + i];
    }
    ti85_out(0x05, 1); /* Restore Page 1 */
    TEST_MAGIC[0] = 'J';
    TEST_MAGIC[1] = 'S';
    TEST_MAGIC[2] = ok;
}

static void draw_graph(uint8_t mode) {
    lcd_clear();

    /* Coordinate axes (plot area y = 8..54, origin at (64, 31)) */
    for (uint8_t x = 0; x < 128; x++) lcd_pset(x, 31, 1);
    for (uint8_t y = 8; y < 55; y++) lcd_pset(64, y, 1);
    /* Axis tick marks */
    for (uint8_t x = 8; x < 128; x += 16) { lcd_pset(x, 30, 1); lcd_pset(x, 32, 1); }
    for (uint8_t y = 11; y < 55; y += 10) { lcd_pset(63, y, 1); lcd_pset(65, y, 1); }

    /* Equation header */
    if (mode == 0)      lcd_draw_str(2, 1, "Y1=SIN(X)+COS(2X)", 0);
    else if (mode == 1) lcd_draw_str(2, 1, "Y2=COS(2X)", 0);
    else if (mode == 2) lcd_draw_str(2, 1, "Y3=X^2", 0);
    else                lcd_draw_str(2, 1, "Y4=DAMPED SIN(X)", 0);

    /* Plot connected curve across all 128 LCD columns */
    uint8_t prev_y = 31;
    for (uint8_t x = 0; x < 128; x++) {
        int16_t val = 0;
        if (mode == 0) {
            int16_t s1 = g_sin_lut[(x * 2u) & 127u];
            int16_t c2 = g_sin_lut[((x * 4u) + 32u) & 127u];
            val = (s1 * 14 + c2 * 7) / 127;
        } else if (mode == 1) {
            int16_t c2 = g_sin_lut[((x * 4u) + 32u) & 127u];
            val = (c2 * 19) / 127;
        } else if (mode == 2) {
            int16_t dx = (int16_t)x - 64;
            val = ((dx * dx) / 96) - 18;
        } else {
            int16_t s = g_sin_lut[(x * 3u) & 127u];
            int16_t env = 22 - (x / 7);
            if (env < 2) env = 2;
            val = (s * env) / 127;
        }
        int16_t py = 31 - val;
        if (py < 8)  py = 8;
        if (py > 54) py = 54;
        if (x > 0) lcd_vline(x, prev_y, (uint8_t)py);
        else       lcd_pset(x, (uint8_t)py, 1);
        prev_y = (uint8_t)py;
    }

    /* Bottom TI-85 softkey bar (rows 56..63) */
    for (uint8_t x = 0; x < 128; x++) lcd_pset(x, 56, 1);
    const char *labels[4] = { "F1:SIN", "F2:COS", "F3:X^2", "F4:DMP" };
    for (uint8_t i = 0; i < 4; i++) {
        uint8_t x0 = (uint8_t)(i * 32u);
        uint8_t active = (i == mode) ? 1u : 0u;
        if (active) {
            for (uint8_t y = 57; y < 64; y++) {
                for (uint8_t x = x0; x < x0 + 31u; x++) lcd_pset(x, y, 1);
            }
        }
        lcd_draw_str((uint8_t)(x0 + 3u), 58, labels[i], active);
    }

    TEST_MAGIC[3] = mode;
}

void main(void) {
    /* Initialize TI-85 ASIC ports */
    ti85_out(0x00, 0x3C); /* LCD base = $FC00 */
    ti85_out(0x02, 0x16); /* Crisp contrast */
    ti85_out(0x03, 0x0B); /* LCD ON + timer/ON interrupts enabled */

    load_page3_lut();

    uint8_t mode = 0;
    draw_graph(mode);

    while (1) {
        ti85_halt(); /* Wake every 240 Hz IM 1 timer tick */

        /* Scan TI-85 keypad Row 6 (bit 6 = 0 -> mask = 0x3F): F1=col4, F2=col3, F3=col2, F4=col1 */
        ti85_out(0x01, 0x3F);
        uint8_t cols = ti85_in(0x01);
        uint8_t next = mode;
        if (!(cols & (1u << 4)))      next = 0; /* F1 */
        else if (!(cols & (1u << 3))) next = 1; /* F2 */
        else if (!(cols & (1u << 2))) next = 2; /* F3 */
        else if (!(cols & (1u << 1))) next = 3; /* F4 */

        if (next != mode) {
            mode = next;
            draw_graph(mode);
        }
    }
}
