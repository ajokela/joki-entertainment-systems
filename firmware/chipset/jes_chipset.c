#include "jes_chipset.h"
#include <string.h>

#if defined(PICO_RP2350) || defined(PICO_ON_DEVICE)
#include "pico.h"
#endif
#ifndef __not_in_flash_func
#define __not_in_flash_func(fn) fn
#endif

/* Official NTSC 2C02 64-color RGB palette (0xFFRRGGBB) */
static const uint32_t k_nes_palette_argb[64] = {
    0xFF626262, 0xFF001FB2, 0xFF2404C8, 0xFF5200B2, 0xFF730076, 0xFF800024, 0xFF730B00, 0xFF522800,
    0xFF244400, 0xFF005700, 0xFF005C00, 0xFF005324, 0xFF003C76, 0xFF000000, 0xFF000000, 0xFF000000,
    0xFFABABAB, 0xFF0D57FF, 0xFF4B30FF, 0xFF8A13FF, 0xFFBC08D6, 0xFFD21269, 0xFFC72E00, 0xFF9D5400,
    0xFF607B00, 0xFF209800, 0xFF00A300, 0xFF009942, 0xFF007DB4, 0xFF000000, 0xFF000000, 0xFF000000,
    0xFFFFFFFF, 0xFF53AEFF, 0xFF9085FF, 0xFFD365FF, 0xFFFF57FF, 0xFFFF5DCF, 0xFFFF7757, 0xFFFA9E00,
    0xFFBDbf00, 0xFF7AE700, 0xFF43F611, 0xFF26EF7E, 0xFF2CD5F6, 0xFF4E4E4E, 0xFF000000, 0xFF000000,
    0xFFFFFFFF, 0xFFB6E1FF, 0xFFCED1FF, 0xFFE9C3FF, 0xFFFFBCFF, 0xFFFFBDF4, 0xFFFFC6C3, 0xFFFFD59A,
    0xFFE9E681, 0xFFCEF481, 0xFFB6FB9A, 0xFFA9FAC3, 0xFFA9F0F4, 0xFFB8B8B8, 0xFF000000, 0xFF000000
};

static const uint8_t k_apu_length_table[32] = {
    10, 254, 20,  2, 40,  4, 80,  6, 160,  8, 60, 10, 14, 12, 26, 14,
    12,  16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30
};

static const uint16_t k_apu_noise_periods[16] = {
    4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068
};

static const uint16_t k_apu_dmc_periods[16] = {
    428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54
};

static const uint8_t k_pulse_duty[4][8] = {
    {0, 1, 0, 0, 0, 0, 0, 0}, /* 12.5% */
    {0, 1, 1, 0, 0, 0, 0, 0}, /* 25.0% */
    {0, 1, 1, 1, 1, 0, 0, 0}, /* 50.0% */
    {1, 0, 0, 1, 1, 1, 1, 1}  /* 75.0% */
};

static const uint8_t k_tri_seq[32] = {
    15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0,
     0,  1,  2,  3,  4,  5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
};

/* Built-in 32-step signed 8-bit presets for JES Native Wavetable Synth (0..7) */
static const int8_t k_japu_presets[8][32] = {
    /* 0: Pure Sine */
    {  0,  24,  48,  70,  89, 105, 117, 124, 127, 124, 117, 105,  89,  70,  48,  24,
       0, -24, -48, -70, -89,-105,-117,-124,-127,-124,-117,-105, -89, -70, -48, -24},
    /* 1: Bright Sawtooth (TurboGrafx lead) */
    {-124,-116,-108,-100, -92, -84, -76, -68, -60, -52, -44, -36, -28, -20, -12,  -4,
        4,  12,  20,  28,  36,  44,  52,  60,  68,  76,  84,  92, 100, 108, 116, 124},
    /* 2: 50% Square */
    { 110, 110, 110, 110, 110, 110, 110, 110, 110, 110, 110, 110, 110, 110, 110, 110,
     -110,-110,-110,-110,-110,-110,-110,-110,-110,-110,-110,-110,-110,-110,-110,-110},
    /* 3: 25% Pulse (VRC6 style) */
    { 120, 120, 120, 120, 120, 120, 120, 120, -60, -60, -60, -60, -60, -60, -60, -60,
      -60, -60, -60, -60, -60, -60, -60, -60, -60, -60, -60, -60, -60, -60, -60, -60},
    /* 4: Smooth Triangle */
    {-120,-105, -90, -75, -60, -45, -30, -15,   0,  15,  30,  45,  60,  75,  90, 105,
      120, 105,  90,  75,  60,  45,  30,  15,   0, -15, -30, -45, -60, -75, -90,-105},
    /* 5: FM Brass (1st + 2nd + 3rd harmonic) */
    {   0,  58, 102, 122, 118,  98,  72,  48,  30,  18,  10,   4,  -2,  -8, -16, -24,
      -30, -24, -12,   6,  28,  46,  52,  42,  14, -26, -70,-108,-126,-116, -76, -20},
    /* 6: Hollow Organ (1st + 3rd + 5th harmonic) */
    {   0,  76, 112,  96,  64,  56,  78, 100,  96,  68,  48,  58,  84,  88,  54,   0,
      -54, -88, -84, -58, -48, -68, -96,-100, -78, -56, -64, -96,-112, -76,   0,   0},
    /* 7: Crispy Bass / Clav */
    { 125, 120,  90,  40, -10, -40, -30,  10,  55,  70,  45,   0, -45, -65, -50, -15,
       20,  35,  20, -15, -55, -80, -75, -45,  -5,  25,  30,  10, -30, -75,-110,-125}
};

/* Exact SN76489 -2dB/step logarithmic attenuation table (0=max, 15=silent) */
static const int16_t k_psg_vol[16] = {
    2200, 1748, 1388, 1103,  876,  696,  553,  439,
     349,  277,  220,  175,  139,  110,   88,    0
};

/* Crisp 5x7 CRT Terminal Bitmap Font for all 95 printable ASCII glyphs (0x20..0x7E) */
static const uint8_t k_term_font5x7[95][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* 0x20 ' ' */
    {0x04,0x04,0x04,0x04,0x04,0x00,0x04}, /* 0x21 '!' */
    {0x0A,0x0A,0x0A,0x00,0x00,0x00,0x00}, /* 0x22 '"' */
    {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, /* 0x23 '#' */
    {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}, /* 0x24 '$' */
    {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, /* 0x25 '%' */
    {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}, /* 0x26 '&' */
    {0x04,0x04,0x08,0x00,0x00,0x00,0x00}, /* 0x27 ''' */
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, /* 0x28 '(' */
    {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, /* 0x29 ')' */
    {0x00,0x0A,0x04,0x1F,0x04,0x0A,0x00}, /* 0x2A '*' */
    {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, /* 0x2B '+' */
    {0x00,0x00,0x00,0x00,0x04,0x04,0x08}, /* 0x2C ',' */
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, /* 0x2D '-' */
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}, /* 0x2E '.' */
    {0x01,0x01,0x02,0x04,0x08,0x10,0x10}, /* 0x2F '/' */
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0x30 '0' */
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 0x31 '1' */
    {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}, /* 0x32 '2' */
    {0x1F,0x02,0x04,0x06,0x01,0x11,0x0E}, /* 0x33 '3' */
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 0x34 '4' */
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 0x35 '5' */
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, /* 0x36 '6' */
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 0x37 '7' */
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 0x38 '8' */
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 0x39 '9' */
    {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}, /* 0x3A ':' */
    {0x00,0x04,0x04,0x00,0x04,0x04,0x08}, /* 0x3B ';' */
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, /* 0x3C '<' */
    {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}, /* 0x3D '=' */
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, /* 0x3E '>' */
    {0x0E,0x11,0x01,0x06,0x04,0x00,0x04}, /* 0x3F '?' */
    {0x0E,0x11,0x17,0x15,0x17,0x10,0x0E}, /* 0x40 '@' */
    {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, /* 0x41 'A' */
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* 0x42 'B' */
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* 0x43 'C' */
    {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}, /* 0x44 'D' */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* 0x45 'E' */
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* 0x46 'F' */
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* 0x47 'G' */
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* 0x48 'H' */
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, /* 0x49 'I' */
    {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}, /* 0x4A 'J' */
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* 0x4B 'K' */
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* 0x4C 'L' */
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* 0x4D 'M' */
    {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, /* 0x4E 'N' */
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* 0x4F 'O' */
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* 0x50 'P' */
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* 0x51 'Q' */
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* 0x52 'R' */
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, /* 0x53 'S' */
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* 0x54 'T' */
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* 0x55 'U' */
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* 0x56 'V' */
    {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, /* 0x57 'W' */
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* 0x58 'X' */
    {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, /* 0x59 'Y' */
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* 0x5A 'Z' */
    {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}, /* 0x5B '[' */
    {0x10,0x10,0x08,0x04,0x02,0x01,0x01}, /* 0x5C '\' */
    {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}, /* 0x5D ']' */
    {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}, /* 0x5E '^' */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, /* 0x5F '_' */
    {0x08,0x04,0x02,0x00,0x00,0x00,0x00}, /* 0x60 '`' */
    {0x00,0x00,0x0E,0x01,0x0F,0x11,0x0F}, /* 0x61 'a' */
    {0x10,0x10,0x16,0x19,0x11,0x11,0x1E}, /* 0x62 'b' */
    {0x00,0x00,0x0E,0x10,0x10,0x11,0x0E}, /* 0x63 'c' */
    {0x01,0x01,0x0D,0x13,0x11,0x11,0x0F}, /* 0x64 'd' */
    {0x00,0x00,0x0E,0x11,0x1F,0x10,0x0E}, /* 0x65 'e' */
    {0x06,0x09,0x08,0x1C,0x08,0x08,0x08}, /* 0x66 'f' */
    {0x00,0x0F,0x11,0x11,0x0F,0x01,0x0E}, /* 0x67 'g' */
    {0x10,0x10,0x16,0x19,0x11,0x11,0x11}, /* 0x68 'h' */
    {0x04,0x00,0x0C,0x04,0x04,0x04,0x0E}, /* 0x69 'i' */
    {0x02,0x00,0x06,0x02,0x02,0x12,0x0C}, /* 0x6A 'j' */
    {0x10,0x10,0x12,0x14,0x18,0x14,0x12}, /* 0x6B 'k' */
    {0x0C,0x04,0x04,0x04,0x04,0x04,0x0E}, /* 0x6C 'l' */
    {0x00,0x00,0x1A,0x15,0x15,0x11,0x11}, /* 0x6D 'm' */
    {0x00,0x00,0x16,0x19,0x11,0x11,0x11}, /* 0x6E 'n' */
    {0x00,0x00,0x0E,0x11,0x11,0x11,0x0E}, /* 0x6F 'o' */
    {0x00,0x00,0x1E,0x11,0x1E,0x10,0x10}, /* 0x70 'p' */
    {0x00,0x00,0x0D,0x13,0x0F,0x01,0x01}, /* 0x71 'q' */
    {0x00,0x00,0x16,0x19,0x10,0x10,0x10}, /* 0x72 'r' */
    {0x00,0x00,0x0E,0x10,0x0E,0x01,0x1E}, /* 0x73 's' */
    {0x08,0x08,0x1C,0x08,0x08,0x09,0x06}, /* 0x74 't' */
    {0x00,0x00,0x11,0x11,0x11,0x13,0x0D}, /* 0x75 'u' */
    {0x00,0x00,0x11,0x11,0x11,0x0A,0x04}, /* 0x76 'v' */
    {0x00,0x00,0x11,0x11,0x15,0x15,0x0A}, /* 0x77 'w' */
    {0x00,0x00,0x11,0x0A,0x04,0x0A,0x11}, /* 0x78 'x' */
    {0x00,0x00,0x11,0x11,0x0F,0x01,0x0E}, /* 0x79 'y' */
    {0x00,0x00,0x1F,0x02,0x04,0x08,0x1F}, /* 0x7A 'z' */
    {0x02,0x04,0x04,0x08,0x04,0x04,0x02}, /* 0x7B '{' */
    {0x04,0x04,0x04,0x04,0x04,0x04,0x04}, /* 0x7C '|' */
    {0x08,0x04,0x04,0x02,0x04,0x04,0x08}, /* 0x7D '}' */
    {0x00,0x08,0x15,0x02,0x00,0x00,0x00}, /* 0x7E '~' */
};

/* --- Keyboard RX FIFO & RetroShield Z80 SBC HDMI CRT Terminal --- */
void jes_sbc_term_clear(jes_system_t *sys) {
    memset(sys->jpu_vram, ' ', JES_SBC_TERM_COLS * JES_SBC_TERM_ROWS);
    sys->sbc_term_col = 0u;
    sys->sbc_term_row = 0u;
    sys->sbc_ansi_state = 0u;
    sys->sbc_ansi_param = 0u;
}

void jes_sbc_term_cycle_theme(jes_system_t *sys) {
    sys->sbc_term_theme = (uint8_t)((sys->sbc_term_theme + 1u) % 3u);
}

uint8_t __not_in_flash_func(jes_keyboard_avail)(const jes_system_t *sys) {
    return (uint8_t)((sys->kbd_rx_head - sys->kbd_rx_tail) & (JES_KBD_FIFO_SIZE - 1u));
}

bool jes_keyboard_push_ascii(jes_system_t *sys, uint8_t ch) {
    uint8_t next = (uint8_t)((sys->kbd_rx_head + 1u) & (JES_KBD_FIFO_SIZE - 1u));
    if (next == sys->kbd_rx_tail) return false;
    bool was_empty = (sys->kbd_rx_head == sys->kbd_rx_tail);
    sys->kbd_rx_buf[sys->kbd_rx_head] = ch;
    sys->kbd_rx_head = next;
    if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC && was_empty && sys->sbc_int_cooldown == 0u) {
        sys->z80_int_pending = true;
    }
    return true;
}

uint8_t __not_in_flash_func(jes_keyboard_pop_ascii)(jes_system_t *sys) {
    if (sys->kbd_rx_head == sys->kbd_rx_tail) return 0x00u;
    uint8_t ch = sys->kbd_rx_buf[sys->kbd_rx_tail];
    sys->kbd_rx_tail = (uint8_t)((sys->kbd_rx_tail + 1u) & (JES_KBD_FIFO_SIZE - 1u));
    if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC) {
        sys->z80_int_pending = false;
        /* Pace subsequent IM 1 interrupts by 4 scanlines (~38400 baud) so BASIC's 63B serBuf never overflows on paste */
        if (sys->kbd_rx_head != sys->kbd_rx_tail) {
            sys->sbc_int_cooldown = 4u;
        }
    }
    return ch;
}

static void sbc_term_scroll(jes_system_t *sys) {
    memmove(sys->jpu_vram,
            sys->jpu_vram + JES_SBC_TERM_COLS,
            JES_SBC_TERM_COLS * (JES_SBC_TERM_ROWS - 1u));
    memset(sys->jpu_vram + JES_SBC_TERM_COLS * (JES_SBC_TERM_ROWS - 1u),
           ' ', JES_SBC_TERM_COLS);
    sys->sbc_term_row = (uint8_t)(JES_SBC_TERM_ROWS - 1u);
}

static void sbc_term_putc(jes_system_t *sys, uint8_t ch) {
    if (sys->uart_tx_cb) {
        sys->uart_tx_cb(ch, sys->uart_tx_user_data);
    }

    /* Minimal VT100/ANSI CSI support (ESC[2J, ESC[H, ESC[K) */
    if (sys->sbc_ansi_state == 1u) {
        if (ch == '[') {
            sys->sbc_ansi_state = 2u;
            sys->sbc_ansi_param = 0u;
        } else {
            sys->sbc_ansi_state = 0u;
        }
        return;
    }
    if (sys->sbc_ansi_state == 2u) {
        if (ch >= '0' && ch <= '9') {
            sys->sbc_ansi_param = (uint8_t)(sys->sbc_ansi_param * 10u + (ch - '0'));
            return;
        }
        if (ch == ';') {
            sys->sbc_ansi_param = 0u;
            return;
        }
        if (ch == 'J' && sys->sbc_ansi_param == 2u) {
            jes_sbc_term_clear(sys);
        } else if (ch == 'H' || ch == 'f') {
            sys->sbc_term_col = 0u;
            sys->sbc_term_row = 0u;
        } else if (ch == 'K') {
            for (uint8_t c = sys->sbc_term_col; c < JES_SBC_TERM_COLS; c++) {
                sys->jpu_vram[sys->sbc_term_row * JES_SBC_TERM_COLS + c] = ' ';
            }
        }
        sys->sbc_ansi_state = 0u;
        return;
    }

    ch &= 0x7Fu;
    if (ch == 0x1Bu) {
        sys->sbc_ansi_state = 1u;
        return;
    }
    if (ch == 0x0Cu) { /* Form Feed / Clear Screen (Grant Searle CS=0x0C) */
        jes_sbc_term_clear(sys);
        return;
    }
    if (ch == 0x07u) { /* Terminal BEL: 80 ms 880 Hz retro beep */
        sys->sbc_bel_samples = (JES_AUDIO_RATE * 80u) / 1000u;
        return;
    }
    if (ch == '\r') {
        sys->sbc_term_col = 0u;
        return;
    }
    if (ch == '\n') {
        sys->sbc_term_row++;
        if (sys->sbc_term_row >= JES_SBC_TERM_ROWS) {
            sbc_term_scroll(sys);
        }
        return;
    }
    if (ch == '\b' || ch == 0x7Fu) {
        if (sys->sbc_term_col > 0u) {
            sys->sbc_term_col--;
        } else if (sys->sbc_term_row > 0u) {
            sys->sbc_term_row--;
            sys->sbc_term_col = (uint8_t)(JES_SBC_TERM_COLS - 1u);
        }
        sys->jpu_vram[sys->sbc_term_row * JES_SBC_TERM_COLS + sys->sbc_term_col] = ' ';
        return;
    }
    if (ch == '\t') {
        uint8_t next_col = (uint8_t)((sys->sbc_term_col + 4u) & ~3u);
        if (next_col >= JES_SBC_TERM_COLS) {
            sys->sbc_term_col = 0u;
            sys->sbc_term_row++;
            if (sys->sbc_term_row >= JES_SBC_TERM_ROWS) sbc_term_scroll(sys);
        } else {
            sys->sbc_term_col = next_col;
        }
        return;
    }
    if (ch >= 0x20u && ch <= 0x7Eu) {
        sys->jpu_vram[sys->sbc_term_row * JES_SBC_TERM_COLS + sys->sbc_term_col] = ch;
        sys->sbc_term_col++;
        if (sys->sbc_term_col >= JES_SBC_TERM_COLS) {
            sys->sbc_term_col = 0u;
            sys->sbc_term_row++;
            if (sys->sbc_term_row >= JES_SBC_TERM_ROWS) {
                sbc_term_scroll(sys);
            }
        }
    }
}

static inline void jes_audio_filter_stereo(jes_system_t *sys, int32_t in_l, int32_t in_r, int16_t *out_l, int16_t *out_r) {
    /* 1st-order DC-blocking high-pass (~22 Hz at 48 kHz; signed /256 decays cleanly to exact 0!) */
    int32_t hp_l = (in_l - sys->aud_hp_x_l) + ((sys->aud_hp_y_l * 255) / 256);
    int32_t hp_r = (in_r - sys->aud_hp_x_r) + ((sys->aud_hp_y_r * 255) / 256);
    sys->aud_hp_x_l = in_l;
    sys->aud_hp_y_l = hp_l;
    sys->aud_hp_x_r = in_r;
    sys->aud_hp_y_r = hp_r;

    /* Gentle warm anti-aliasing low-pass (~12 kHz at 48 kHz; /2 truncates cleanly to exact 0) */
    sys->aud_lp_l = (hp_l + sys->aud_lp_l) / 2;
    sys->aud_lp_r = (hp_r + sys->aud_lp_r) / 2;

    int32_t fl = sys->aud_lp_l;
    int32_t fr = sys->aud_lp_r;
    if (fl > 30000)  fl = 30000;
    if (fl < -30000) fl = -30000;
    if (fr > 30000)  fr = 30000;
    if (fr < -30000) fr = -30000;
    *out_l = (int16_t)fl;
    *out_r = (int16_t)fr;
}

static inline uint32_t sms_rgb222_to_argb(uint8_t c) {
    uint32_t r = (c & 0x03u) * 85u;
    uint32_t g = ((c >> 2) & 0x03u) * 85u;
    uint32_t b = ((c >> 4) & 0x03u) * 85u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static inline void sms_update_irq(jes_system_t *sys) {
    bool frame_irq = ((sys->sms_vdp_status & 0x80u) != 0) && ((sys->sms_vdp_reg[1] & 0x20u) != 0);
    bool line_irq  = sys->sms_line_irq && ((sys->sms_vdp_reg[0] & 0x10u) != 0);
    sys->irq_line_low = frame_irq || line_irq;
}

static void __not_in_flash_func(sms_psg_write)(jes_system_t *sys, uint8_t val) {
    if (val & 0x80u) {
        uint8_t ch = (val >> 5) & 3u;
        bool is_vol = (val & 0x10u) != 0;
        sys->psg_latched_ch = ch;
        sys->psg_latched_vol = is_vol;
        if (is_vol) {
            sys->psg_vol[ch] = val & 0x0Fu;
        } else if (ch == 3) {
            sys->psg_tone[3] = val & 0x07u;
            sys->psg_lfsr = 0x8000u;
        } else {
            sys->psg_tone[ch] = (sys->psg_tone[ch] & 0x03F0u) | (val & 0x0Fu);
        }
    } else {
        uint8_t ch = sys->psg_latched_ch;
        if (sys->psg_latched_vol) {
            sys->psg_vol[ch] = val & 0x0Fu;
        } else if (ch == 3) {
            sys->psg_tone[3] = val & 0x07u;
            sys->psg_lfsr = 0x8000u;
        } else {
            sys->psg_tone[ch] = (sys->psg_tone[ch] & 0x000Fu) | (((uint16_t)val & 0x3Fu) << 4);
        }
    }
}

static inline uint32_t clamp_bank(uint32_t bank, uint32_t total_size, uint32_t unit_bytes) {
    if (total_size <= unit_bytes) return 0u;
    uint32_t count = (unit_bytes == 8192u)  ? (total_size >> 13)
                   : (unit_bytes == 16384u) ? (total_size >> 14)
                   : (total_size / unit_bytes);
    if (count == 0u) return 0u;
    if (bank < count) return bank;
    if ((count & (count - 1u)) == 0u) return bank & (count - 1u);
    return bank % count;
}

static inline void update_irq_pin(jes_system_t *sys) {
    bool jpu_irq = sys->native_unlocked && ((sys->irq_status & sys->irq_enable & 0x60u) != 0);
    bool apu_irq = (!sys->apu_frame_irq_inhibit && sys->apu_frame_irq);
    sys->irq_line_low = jpu_irq || apu_irq || sys->mmc3_irq_pending;
}

static void mmc1_apply(jes_system_t *sys) {
    switch (sys->mmc1_ctrl & 0x03u) {
        case 0: sys->mirror_mode = JES_MIRROR_SINGLE0;    break;
        case 1: sys->mirror_mode = JES_MIRROR_SINGLE1;    break;
        case 2: sys->mirror_mode = JES_MIRROR_VERTICAL;   break;
        case 3: sys->mirror_mode = JES_MIRROR_HORIZONTAL; break;
    }

    uint32_t n8k = sys->prg_rom_size / 8192u;
    if (n8k == 0) n8k = 1;
    uint8_t prg_mode = (sys->mmc1_ctrl >> 2) & 0x03u;
    uint8_t pbank16 = sys->mmc1_prg & 0x0Fu;

    if (prg_mode == 0 || prg_mode == 1) {
        uint32_t b = (uint32_t)(pbank16 & 0x0Eu) * 2u;
        for (int i = 0; i < 4; i++) sys->bank_prg[i] = (uint8_t)((b + i) % n8k);
    } else if (prg_mode == 2) {
        sys->bank_prg[0] = 0;
        sys->bank_prg[1] = (uint8_t)(1u % n8k);
        uint32_t b = (uint32_t)pbank16 * 2u;
        sys->bank_prg[2] = (uint8_t)(b % n8k);
        sys->bank_prg[3] = (uint8_t)((b + 1u) % n8k);
    } else {
        uint32_t b = (uint32_t)pbank16 * 2u;
        sys->bank_prg[0] = (uint8_t)(b % n8k);
        sys->bank_prg[1] = (uint8_t)((b + 1u) % n8k);
        sys->bank_prg[2] = (uint8_t)((n8k >= 2 ? n8k - 2 : 0));
        sys->bank_prg[3] = (uint8_t)(n8k - 1);
    }

    uint32_t n1k = sys->chr_mem_size / 1024u;
    if (n1k == 0) n1k = 8;
    if ((sys->mmc1_ctrl & 0x10u) == 0) {
        uint32_t b = (uint32_t)(sys->mmc1_chr0 & 0x1Eu) * 4u;
        for (int i = 0; i < 8; i++) sys->bank_chr_1k[i] = (uint16_t)((b + i) % n1k);
    } else {
        uint32_t b0 = (uint32_t)sys->mmc1_chr0 * 4u;
        uint32_t b1 = (uint32_t)sys->mmc1_chr1 * 4u;
        for (int i = 0; i < 4; i++) sys->bank_chr_1k[i]     = (uint16_t)((b0 + i) % n1k);
        for (int i = 0; i < 4; i++) sys->bank_chr_1k[4 + i] = (uint16_t)((b1 + i) % n1k);
    }
}

static void mmc3_apply(jes_system_t *sys) {
    uint32_t n8k = sys->prg_rom_size / 8192u;
    if (n8k == 0) n8k = 1;
    uint8_t last = (uint8_t)(n8k - 1);
    uint8_t second_last = (uint8_t)(n8k >= 2 ? n8k - 2 : 0);

    if ((sys->mmc3_bank_sel & 0x40u) == 0) {
        sys->bank_prg[0] = (uint8_t)(sys->mmc3_regs[6] % n8k);
        sys->bank_prg[1] = (uint8_t)(sys->mmc3_regs[7] % n8k);
        sys->bank_prg[2] = second_last;
        sys->bank_prg[3] = last;
    } else {
        sys->bank_prg[0] = second_last;
        sys->bank_prg[1] = (uint8_t)(sys->mmc3_regs[7] % n8k);
        sys->bank_prg[2] = (uint8_t)(sys->mmc3_regs[6] % n8k);
        sys->bank_prg[3] = last;
    }

    uint32_t n1k = sys->chr_mem_size / 1024u;
    if (n1k == 0) n1k = 8;
    uint16_t r0 = (uint16_t)(sys->mmc3_regs[0] & 0xFEu);
    uint16_t r1 = (uint16_t)(sys->mmc3_regs[1] & 0xFEu);

    if ((sys->mmc3_bank_sel & 0x80u) == 0) {
        sys->bank_chr_1k[0] = (uint16_t)(r0 % n1k);
        sys->bank_chr_1k[1] = (uint16_t)((r0 + 1u) % n1k);
        sys->bank_chr_1k[2] = (uint16_t)(r1 % n1k);
        sys->bank_chr_1k[3] = (uint16_t)((r1 + 1u) % n1k);
        sys->bank_chr_1k[4] = (uint16_t)(sys->mmc3_regs[2] % n1k);
        sys->bank_chr_1k[5] = (uint16_t)(sys->mmc3_regs[3] % n1k);
        sys->bank_chr_1k[6] = (uint16_t)(sys->mmc3_regs[4] % n1k);
        sys->bank_chr_1k[7] = (uint16_t)(sys->mmc3_regs[5] % n1k);
    } else {
        sys->bank_chr_1k[0] = (uint16_t)(sys->mmc3_regs[2] % n1k);
        sys->bank_chr_1k[1] = (uint16_t)(sys->mmc3_regs[3] % n1k);
        sys->bank_chr_1k[2] = (uint16_t)(sys->mmc3_regs[4] % n1k);
        sys->bank_chr_1k[3] = (uint16_t)(sys->mmc3_regs[5] % n1k);
        sys->bank_chr_1k[4] = (uint16_t)(r0 % n1k);
        sys->bank_chr_1k[5] = (uint16_t)((r0 + 1u) % n1k);
        sys->bank_chr_1k[6] = (uint16_t)(r1 % n1k);
        sys->bank_chr_1k[7] = (uint16_t)((r1 + 1u) % n1k);
    }
}

void jes_init(jes_system_t *sys, uint8_t *prg_arena, uint8_t *chr_arena) {
    memset(sys, 0, sizeof(*sys));
    sys->prg_rom = prg_arena;
    sys->chr_mem = chr_arena;
    sys->noise.lfsr = 1;
}

void jes_reset(jes_system_t *sys, bool cold_boot) {
    if (cold_boot) {
        memset(sys->low_ram, 0, sizeof(sys->low_ram));
        memset(sys->z80_ram, 0, sizeof(sys->z80_ram));
        memset(sys->jpu_oam, 0xFF, sizeof(sys->jpu_oam));
        memset(sys->mailbox, 0, sizeof(sys->mailbox));
    }
    sys->nmi_pending = false;
    sys->irq_line_low = false;
    sys->z80_int_pending = false;
    sys->z80_nmi_pending = false;
    sys->z80_bus_active = false;
    sys->z80_wt_idx = 0;
    sys->dma_stall_cycles = 0;
    sys->ppu_ctrl = 0;
    sys->ppu_mask = 0;
    sys->ppu_status = 0;
    sys->ppu_v = 0;
    sys->ppu_t = 0;
    sys->ppu_x = 0;
    sys->ppu_w = false;
    /* Silence & reset all NES 2A03 + JES 6-Ch JAPU audio channels & filters (prevents stuck notes!) */
    memset(sys->pulse, 0, sizeof(sys->pulse));
    memset(&sys->tri, 0, sizeof(sys->tri));
    memset(&sys->noise, 0, sizeof(sys->noise));
    memset(&sys->dmc, 0, sizeof(sys->dmc));
    memset(sys->japu_ch, 0, sizeof(sys->japu_ch));
    sys->noise.lfsr = 1;
    sys->apu_frame_irq = false;
    sys->apu_cycle_acc = 0;
    sys->aud_hp_x_l = sys->aud_hp_y_l = 0;
    sys->aud_hp_x_r = sys->aud_hp_y_r = 0;
    sys->aud_lp_l   = sys->aud_lp_r   = 0;
    sys->mmc3_irq_pending = false;
    sys->irq_status = 0;

    /* Reset SMS VDP & SN76489 PSG state */
    memset(sys->sms_vdp_reg, 0, sizeof(sys->sms_vdp_reg));
    sys->sms_vdp_reg[0] = 0x36;
    sys->sms_vdp_reg[1] = 0x80;
    sys->sms_vdp_reg[2] = 0xFF;
    sys->sms_vdp_reg[5] = 0xFF;
    sys->sms_vdp_reg[6] = 0xFF;
    sys->sms_vdp_reg[10] = 0xFF;
    sys->sms_vdp_addr = 0;
    sys->sms_vdp_code = 0;
    sys->sms_vdp_latch = false;
    sys->sms_vdp_read_buf = 0;
    sys->sms_vdp_status = 0;
    sys->sms_vscroll_latch = 0;
    sys->sms_line_cnt = 0xFF;
    sys->sms_line_irq = false;
    sys->sms_ram_ctrl = 0;
    sys->sms_slot[0] = 0;
    sys->sms_slot[1] = 1;
    sys->sms_slot[2] = (sys->cpu_mode == JES_CPU_MODE_SMS && sys->mapper_id == 1u) ? 0u : 2u;
    sys->sms_io_ctrl = 0xFF;
    sys->sms_prev_pause = false;
    for (int i = 0; i < 4; i++) {
        sys->psg_tone[i] = 0;
        sys->psg_cnt[i] = 0;
        sys->psg_vol[i] = 0x0F;
        sys->psg_out[i] = 1;
    }
    sys->psg_lfsr = 0x8000u;
    sys->psg_latched_ch = 0;
    sys->psg_latched_vol = false;
    if (cold_boot && sys->cpu_mode == JES_CPU_MODE_SMS) {
        memset(sys->jpu_vram, 0, 16384);
        memset(sys->sms_cram, 0, sizeof(sys->sms_cram));
    }
    if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC) {
        sys->kbd_rx_head = 0u;
        sys->kbd_rx_tail = 0u;
        sys->sbc_8251_cmd = 0u;
        sys->sbc_6850_ctrl = 0x15u;
        sys->sbc_fdc_sec = 0u;
        sys->sbc_fdc_dma = 0u;
        sys->sbc_fdc_stat = 0u;
        sys->sbc_int_cooldown = 0u;
        sys->sbc_bel_samples = 0u;
        if (cold_boot) {
            memset(sys->wram, 0, sizeof(sys->wram));
        }
        if (sys->sbc_rom_end == 0u && sys->prg_rom_size > 0u) {
            /* Disk images (>64 KB, e.g. CP/M) reload 512 B cold boot sector at $0000; Drive A: in prg_rom is preserved */
            uint32_t copy_n = (sys->prg_rom_size > 65536u) ? 512u : sys->prg_rom_size;
            memcpy(sys->wram, sys->prg_rom, copy_n);
        }
        jes_sbc_term_clear(sys);
    }
    if (sys->cpu_mode == JES_CPU_MODE_TI85) {
        sys->ti85_lcd_base = 0x3Cu;
        sys->ti85_kbd_mask = 0x7Fu;
        sys->ti85_contrast = 0x12u;
        sys->ti85_on_irq_mask = 0u;
        sys->ti85_lcd_mask = 0u;
        sys->ti85_timer_mask = 0u;
        sys->ti85_lcd_on = false;
        sys->ti85_on_irq_stat = false;
        sys->ti85_timer_irq_stat = false;
        sys->ti85_port4 = 0u;
        sys->ti85_rom_page = 1u;
        sys->ti85_power_mode = 0u;
        sys->ti85_link_pcr = 0xC0u;
        memset(sys->ti85_keys, 0, sizeof(sys->ti85_keys));
        sys->ti85_on_pressed = false;
        sys->ti85_on_prev = false;
        if (cold_boot) {
            memset(sys->wram, 0, 32768u);
        }
    }

    if (!sys->is_jes_rom) {
        sys->native_unlocked = false;
        sys->sys_ctrl = 0;
        sys->jpu_ctrl = 0;
    }
}

void jes_populate_rom_dir_wram(jes_system_t *sys, uint8_t page64) {
    /* Map 64 entries x 64 bytes = 4096 bytes at $6000-$6FFF (WRAM Bank 0) */
    memset(sys->wram, 0, 8192);
    uint32_t base_idx = (uint32_t)page64 * 64u;
    for (uint32_t i = 0; i < 64u; i++) {
        uint32_t idx = base_idx + i;
        if (idx >= sys->bios_rom_count) break;
        memcpy(&sys->wram[i * 64u], &sys->rom_dir[idx], sizeof(jes_dir_entry_t));
    }
}

void jes_load_bios(jes_system_t *sys, const uint8_t *bios_32k, size_t size) {
    if (size > 32768) size = 32768;
    memset(sys->prg_rom, 0, 32768);
    memcpy(sys->prg_rom + (32768 - size), bios_32k, size);
    sys->prg_rom_size = 32768;
    sys->chr_mem_size = 8192;
    sys->chr_is_ram = true;

    sys->cpu_mode = JES_CPU_MODE_6502_SOLO;
    sys->is_jes_rom = true;
    sys->z80_ctrl = 0;
    sys->z80_bank = 0;
    sys->mapper_id = 0;
    sys->native_unlocked = true;
    sys->sys_ctrl = JES_SYS_TURBO_3M58 | JES_SYS_JPU_EN | JES_SYS_JAPU_EN;
    sys->jpu_ctrl = JES_JPU_BG0_EN | JES_JPU_BG1_EN | JES_JPU_SPR_EN;
    sys->bank_wram = 0;
    sys->bank_prg[0] = 0;
    sys->bank_prg[1] = 1;
    sys->bank_prg[2] = 2;
    sys->bank_prg[3] = 3;

    jes_populate_rom_dir_wram(sys, 0);
    jes_reset(sys, true);
}

bool jes_load_rom_image(jes_system_t *sys, const uint8_t *data, size_t size) {
    if (size < 16) return false;

    /* Case 1: Native JES ("JES\x1A" = 65C02 or Dual 65C02+Z80) & JEZ ("JEZ\x1A" = Z80 Primary) */
    bool is_jez = (memcmp(data, "JEZ\x1A", 4) == 0);
    if (is_jez || memcmp(data, "JES\x1A", 4) == 0) {
        uint8_t prg_8k = data[5];
        uint8_t chr_8k = data[6];
        uint8_t flags  = data[8];
        uint8_t z80_boot_bank = data[9];
        if (prg_8k == 0) return false;

        uint32_t prg_bytes = (uint32_t)prg_8k * 8192u;
        uint32_t chr_bytes = (uint32_t)chr_8k * 8192u;
        if (16u + prg_bytes + chr_bytes > size || prg_bytes > JES_MAX_PRG_SIZE) return false;

        memcpy(sys->prg_rom, data + 16, prg_bytes);
        sys->prg_rom_size = prg_bytes;

        memset(sys->jpu_vram, 0, sizeof(sys->jpu_vram));
        if (chr_bytes > 0) {
            uint32_t copy_vram = chr_bytes > sizeof(sys->jpu_vram) ? sizeof(sys->jpu_vram) : chr_bytes;
            memcpy(sys->jpu_vram, data + 16 + prg_bytes, copy_vram);
        }

        sys->is_jes_rom = true;
        sys->mapper_id = 0;
        sys->native_unlocked = true;
        sys->sys_ctrl = 0;
        if (flags & 0x02u) sys->sys_ctrl |= JES_SYS_TURBO_3M58;
        if (flags & 0x04u) sys->sys_ctrl |= (JES_SYS_JPU_EN | JES_SYS_JAPU_EN);
        sys->jpu_ctrl = (flags & 0x04u) ? (JES_JPU_BG0_EN | JES_JPU_SPR_EN) : 0;

        sys->bank_wram = 0;
        if (is_jez) {
            sys->cpu_mode = JES_CPU_MODE_Z80_SOLO;
            sys->z80_bank = 0;
            sys->z80_ctrl = JES_Z80_RUN | JES_Z80_VBL_INT | JES_Z80_ACTIVE;
            sys->bank_prg[0] = (uint8_t)(2u % prg_8k);
            sys->bank_prg[1] = (uint8_t)(3u % prg_8k);
            sys->bank_prg[2] = (uint8_t)(4u % prg_8k);
            sys->bank_prg[3] = (uint8_t)(prg_8k - 1u);
        } else if (flags & 0x08u) {
            sys->cpu_mode = JES_CPU_MODE_DUAL_COOP;
            sys->z80_bank = (uint8_t)(z80_boot_bank % prg_8k);
            sys->z80_ctrl = JES_Z80_RUN | JES_Z80_VBL_INT | JES_Z80_ACTIVE;
            sys->bank_prg[0] = 0;
            sys->bank_prg[1] = (uint8_t)(1u % prg_8k);
            sys->bank_prg[2] = (uint8_t)(2u % prg_8k);
            sys->bank_prg[3] = (uint8_t)(prg_8k - 1u);
        } else {
            sys->cpu_mode = JES_CPU_MODE_6502_SOLO;
            sys->z80_bank = 0;
            sys->z80_ctrl = 0;
            sys->bank_prg[0] = 0;
            sys->bank_prg[1] = (uint8_t)(1u % prg_8k);
            sys->bank_prg[2] = (uint8_t)(2u % prg_8k);
            sys->bank_prg[3] = (uint8_t)(prg_8k - 1u);
        }

        jes_reset(sys, true);
        sys->z80_reset_req = true;
        return true;
    }

    /* Case 2: Standard iNES / NES 2.0 ROM ("NES\x1A") */
    if (memcmp(data, "NES\x1A", 4) == 0) {
        uint8_t prg_16k = data[4];
        uint8_t chr_8k  = data[5];
        uint8_t flags6  = data[6];
        uint8_t flags7  = data[7];
        if (prg_16k == 0) return false;

        size_t offset = 16 + ((flags6 & 0x04u) ? 512 : 0);
        uint32_t prg_bytes = (uint32_t)prg_16k * 16384u;
        uint32_t chr_bytes = (uint32_t)chr_8k * 8192u;
        if (offset + prg_bytes + chr_bytes > size || prg_bytes > JES_MAX_PRG_SIZE) return false;

        memcpy(sys->prg_rom, data + offset, prg_bytes);
        sys->prg_rom_size = prg_bytes;

        if (chr_bytes > 0 && chr_bytes <= JES_MAX_CHR_SIZE) {
            memcpy(sys->chr_mem, data + offset + prg_bytes, chr_bytes);
            sys->chr_mem_size = chr_bytes;
            sys->chr_is_ram = false;
        } else {
            memset(sys->chr_mem, 0, 8192);
            sys->chr_mem_size = 8192;
            sys->chr_is_ram = true;
        }

        sys->cpu_mode = JES_CPU_MODE_6502_SOLO;
        sys->is_jes_rom = false;
        sys->z80_ctrl = 0;
        sys->z80_bank = 0;
        sys->native_unlocked = false;
        sys->sys_ctrl = 0;
        sys->jpu_ctrl = 0;
        sys->mapper_id = (uint8_t)((flags7 & 0xF0u) | (flags6 >> 4));
        if (flags6 & 0x08u) {
            sys->mirror_mode = JES_MIRROR_FOUR;
        } else {
            sys->mirror_mode = (flags6 & 0x01u) ? JES_MIRROR_VERTICAL : JES_MIRROR_HORIZONTAL;
        }

        uint32_t n8k = prg_bytes / 8192u;
        sys->bank_wram = 0;
        sys->bank_prg[0] = 0;
        sys->bank_prg[1] = (uint8_t)(1u % n8k);
        sys->bank_prg[2] = (uint8_t)((n8k >= 2 ? n8k - 2 : 0));
        sys->bank_prg[3] = (uint8_t)(n8k - 1u);
        for (int i = 0; i < 8; i++) sys->bank_chr_1k[i] = (uint16_t)i;

        if (sys->mapper_id == 1) {
            sys->mmc1_shift = 0x10;
            sys->mmc1_count = 0;
            sys->mmc1_ctrl = 0x0C;
            sys->mmc1_chr0 = 0;
            sys->mmc1_chr1 = 0;
            sys->mmc1_prg = 0;
            mmc1_apply(sys);
        } else if (sys->mapper_id == 4) {
            memset(sys->mmc3_regs, 0, sizeof(sys->mmc3_regs));
            sys->mmc3_regs[0] = 0;
            sys->mmc3_regs[1] = 2;
            sys->mmc3_regs[2] = 4;
            sys->mmc3_regs[3] = 5;
            sys->mmc3_regs[4] = 6;
            sys->mmc3_regs[5] = 7;
            sys->mmc3_regs[6] = 0;
            sys->mmc3_regs[7] = 1;
            sys->mmc3_bank_sel = 0;
            sys->mmc3_irq_en = false;
            sys->mmc3_irq_pending = false;
            mmc3_apply(sys);
        }

        jes_reset(sys, true);
        return true;
    }

    /* Case 3: Auto-detect Sega Master System ("TMR SEGA" signature at $1FF0/$3FF0/$7FF0) */
    size_t sms_off = ((size % 16384u) == 512u) ? 512u : 0u;
    size_t sms_len = (size > sms_off) ? (size - sms_off) : 0u;
    if (sms_len >= 8192u && sms_len <= JES_MAX_PRG_SIZE) {
        const size_t sig_offs[3] = {0x7FF0u, 0x3FF0u, 0x1FF0u};
        for (int i = 0; i < 3; i++) {
            if (sms_len >= sig_offs[i] + 8u &&
                memcmp(data + sms_off + sig_offs[i], "TMR SEGA", 8) == 0) {
                return jes_load_sms_rom(sys, data, size);
            }
        }
    }

    return false;
}

bool jes_load_sms_rom(jes_system_t *sys, const uint8_t *data, size_t size) {
    size_t off = ((size % 16384u) == 512u) ? 512u : 0u;
    if (size <= off) return false;
    size_t rom_bytes = size - off;
    if (rom_bytes < 8192u || rom_bytes > JES_MAX_PRG_SIZE) return false;

    /* Pad smaller ROMs up to 16KB minimum bank size */
    uint32_t padded = (uint32_t)rom_bytes;
    if (padded < 16384u) padded = 16384u;
    memset(sys->prg_rom, 0xFF, padded);
    memcpy(sys->prg_rom, data + off, rom_bytes);
    sys->prg_rom_size = padded;

    /* Auto-detect Codemasters SMS header when no "TMR SEGA" signature is present:
     * Codemasters stores 16-bit checksum at $7FE6 and its 2's-complement at $7FE8 (sum == 0x10000). */
    bool has_tmr = false;
    const size_t tmr_offs[3] = { 0x7FF0u, 0x3FF0u, 0x1FF0u };
    for (int i = 0; i < 3; i++) {
        if (rom_bytes >= tmr_offs[i] + 8u &&
            memcmp(sys->prg_rom + tmr_offs[i], "TMR SEGA", 8) == 0) {
            has_tmr = true;
            break;
        }
    }
    uint8_t sms_mapper = 0u;
    if (!has_tmr && rom_bytes >= 0x8000u) {
        uint16_t csum = (uint16_t)sys->prg_rom[0x7FE6u] | ((uint16_t)sys->prg_rom[0x7FE7u] << 8);
        uint16_t inv  = (uint16_t)sys->prg_rom[0x7FE8u] | ((uint16_t)sys->prg_rom[0x7FE9u] << 8);
        if (csum != 0x0000u && csum != 0xFFFFu && (uint16_t)(csum + inv) == 0x0000u) {
            sms_mapper = 1u; /* Codemasters mapper */
        }
    }

    sys->cpu_mode = JES_CPU_MODE_SMS;
    sys->is_jes_rom = false;
    sys->native_unlocked = false;
    sys->sys_ctrl = 0;
    sys->jpu_ctrl = 0;
    sys->z80_ctrl = JES_Z80_RUN | JES_Z80_ACTIVE;
    sys->z80_bank = 0;
    sys->mapper_id = sms_mapper;

    jes_reset(sys, true);
    sys->z80_reset_req = true;
    return true;
}

void jes_sms_set_mapper(jes_system_t *sys, uint8_t mapper_id) {
    if (!sys || sys->cpu_mode != JES_CPU_MODE_SMS) return;
    sys->mapper_id = mapper_id;
    sys->sms_ram_ctrl = 0u;
    sys->sms_slot[0] = 0u;
    sys->sms_slot[1] = 1u;
    sys->sms_slot[2] = (mapper_id == 1u) ? 0u : 2u;
}

bool jes_load_z80_sbc_rom(jes_system_t *sys, const uint8_t *data, size_t size) {
    if (!data || size < 16u || size > JES_MAX_PRG_SIZE) return false;

    if (size < 65536u) {
        memset(sys->prg_rom, 0xFF, 65536u);
    }
    memcpy(sys->prg_rom, data, size);
    sys->prg_rom_size = (uint32_t)size;

    /* Small <= 1 KB binaries and > 64 KB CP/M disk images run in flat 64 KB writable RAM;
     * 1 KB..64 KB ROMs (8 KB Monitor, 16 KB Tiny BASIC, 32 KB language ROMs) are write-protected
     * up to the next 8 KB boundary, leaving all remaining space up to $FFFF as flat RAM! */
    if (size <= 1024u || size > 65536u) {
        sys->sbc_rom_end = 0u;
    } else {
        uint32_t end = ((uint32_t)size + 8191u) & ~8191u;
        if (end > 65536u) end = 65536u;
        sys->sbc_rom_end = end;
    }

    sys->cpu_mode = JES_CPU_MODE_Z80_SBC;
    sys->is_jes_rom = false;
    sys->native_unlocked = false;
    sys->sys_ctrl = 0u;
    sys->jpu_ctrl = 0u;
    sys->z80_ctrl = JES_Z80_RUN | JES_Z80_ACTIVE;
    sys->z80_bank = 0u;
    sys->mapper_id = 0u;

    jes_reset(sys, true);
    sys->z80_reset_req = true;
    return true;
}

bool jes_load_ti85_rom(jes_system_t *sys, const uint8_t *data, size_t size) {
    if (!data || size != 131072u) return false;

    memcpy(sys->prg_rom, data, 131072u);
    sys->prg_rom_size = 131072u;

    sys->cpu_mode = JES_CPU_MODE_TI85;
    sys->is_jes_rom = false;
    sys->native_unlocked = false;
    sys->sys_ctrl = 0u;
    sys->jpu_ctrl = 0u;
    sys->z80_ctrl = JES_Z80_RUN | JES_Z80_ACTIVE;
    sys->z80_bank = 0u;
    sys->mapper_id = 0u;

    jes_reset(sys, true);
    sys->z80_reset_req = true;
    return true;
}

void jes_ti85_set_key(jes_system_t *sys, uint8_t bit_col, uint8_t group_row, bool pressed) {
    if (bit_col >= 8u || group_row >= 7u) return;
    if (pressed) sys->ti85_keys[bit_col] |= (uint8_t)(1u << group_row);
    else         sys->ti85_keys[bit_col] &= (uint8_t)~(1u << group_row);
}

void jes_ti85_set_on(jes_system_t *sys, bool pressed) {
    sys->ti85_on_pressed = pressed;
}

void jes_ti85_clear_keys(jes_system_t *sys) {
    memset(sys->ti85_keys, 0, sizeof(sys->ti85_keys));
    sys->ti85_on_pressed = false;
}

/* --- Internal NES PPU VRAM helpers ($0000-$3FFF) --- */
static inline uint16_t map_ciram_addr(const jes_system_t *sys, uint16_t v) {
    uint16_t nt = (v >> 10) & 3u;
    uint16_t off = v & 0x03FFu;
    switch (sys->mirror_mode) {
        case JES_MIRROR_HORIZONTAL: return ((nt >> 1) * 1024u) + off;
        case JES_MIRROR_VERTICAL:   return ((nt & 1u) * 1024u) + off;
        case JES_MIRROR_SINGLE0:    return off;
        case JES_MIRROR_SINGLE1:    return 1024u + off;
        case JES_MIRROR_FOUR:       return (nt * 1024u) + off;
    }
    return off;
}

static uint8_t __not_in_flash_func(nes_ppu_read)(const jes_system_t *sys, uint16_t addr) {
    addr &= 0x3FFFu;
    if (addr < 0x2000u) {
        uint16_t bank = sys->bank_chr_1k[addr >> 10];
        uint32_t phys = ((uint32_t)bank << 10) | (addr & 0x03FFu);
        uint32_t csz  = sys->chr_mem_size;
        if (phys < csz) return sys->chr_mem[phys];
        return ((csz & (csz - 1u)) == 0u) ? sys->chr_mem[phys & (csz - 1u)] : sys->chr_mem[phys % csz];
    } else if (addr < 0x3F00u) {
        return sys->nes_ciram[map_ciram_addr(sys, addr)];
    } else {
        uint8_t p = addr & 0x1Fu;
        if ((p & 0x13u) == 0x10u) p &= ~0x10u;
        return sys->nes_pal[p] & 0x3Fu;
    }
}

static void __not_in_flash_func(nes_ppu_write)(jes_system_t *sys, uint16_t addr, uint8_t val) {
    addr &= 0x3FFFu;
    if (addr < 0x2000u) {
        if (sys->chr_is_ram) {
            uint16_t bank = sys->bank_chr_1k[addr >> 10];
            uint32_t phys = ((uint32_t)bank << 10) | (addr & 0x03FFu);
            uint32_t csz  = sys->chr_mem_size;
            uint32_t idx  = (phys < csz) ? phys
                          : (((csz & (csz - 1u)) == 0u) ? (phys & (csz - 1u)) : (phys % csz));
            sys->chr_mem[idx] = val;
        }
    } else if (addr < 0x3F00u) {
        sys->nes_ciram[map_ciram_addr(sys, addr)] = val;
    } else {
        uint8_t p = addr & 0x1Fu;
        if ((p & 0x13u) == 0x10u) p &= ~0x10u;
        sys->nes_pal[p] = val & 0x3Fu;
    }
}

static inline uint16_t jpu_vaddr_step(const jes_system_t *sys) {
    switch ((sys->jpu_ctrl >> 4) & 0x03u) {
        case 0: return 1;
        case 1: return 2;
        case 2: return 64;
        case 3: return 128;
    }
    return 1;
}

/* --- 6502 Bus Read / Write (SRAM-resident on RP2350B for zero XIP Flash wait states) --- */
uint8_t __not_in_flash_func(jes_bus_read)(jes_system_t *sys, uint16_t addr, bool is_opcode_fetch) {
    uint8_t val = 0xFF;

    if (addr < 0x2000u) {
        val = sys->native_unlocked ? sys->low_ram[addr] : sys->low_ram[addr & 0x07FFu];
    } else if (addr < 0x4000u) {
        if (sys->native_unlocked && addr >= 0x2008u && addr <= 0x200Fu) {
            switch (addr) {
                case 0x2008: return (uint8_t)(sys->jpu_vaddr & 0xFFu);
                case 0x2009: return (uint8_t)(sys->jpu_vaddr >> 8);
                case 0x200A: {
                    uint8_t v = sys->jpu_vram[sys->jpu_vaddr];
                    sys->jpu_vaddr = (uint16_t)(sys->jpu_vaddr + jpu_vaddr_step(sys));
                    return v;
                }
                case 0x200B: return sys->jpu_paddr;
                case 0x200C: {
                    uint16_t c = sys->jpu_pal[sys->jpu_paddr];
                    if (!sys->jpu_pbyte_hi) {
                        sys->jpu_pbyte_hi = true;
                        return (uint8_t)(c & 0xFFu);
                    } else {
                        sys->jpu_pbyte_hi = false;
                        sys->jpu_paddr++;
                        return (uint8_t)(c >> 8);
                    }
                }
                default: return 0;
            }
        }

        switch (addr & 0x0007u) {
            case 2: { /* $2002 PPUSTATUS */
                uint8_t st = sys->ppu_status;
                sys->ppu_status &= ~0x80u;
                sys->ppu_w = false;
                return st;
            }
            case 4: /* $2004 OAMDATA */
                return sys->jpu_oam[sys->oam_addr];
            case 7: { /* $2007 PPUDATA */
                uint8_t out;
                if ((sys->ppu_v & 0x3FFFu) >= 0x3F00u) {
                    out = nes_ppu_read(sys, sys->ppu_v);
                    sys->ppu_read_buf = nes_ppu_read(sys, (uint16_t)(sys->ppu_v - 0x1000u));
                } else {
                    out = sys->ppu_read_buf;
                    sys->ppu_read_buf = nes_ppu_read(sys, sys->ppu_v);
                }
                sys->ppu_v = (uint16_t)((sys->ppu_v + ((sys->ppu_ctrl & 0x04u) ? 32u : 1u)) & 0x7FFFu);
                return out;
            }
            default:
                return 0;
        }
    } else if (addr < 0x4020u) {
        if (addr == 0x4015u) {
            uint8_t st = 0;
            if (sys->pulse[0].length_cnt > 0) st |= 0x01u;
            if (sys->pulse[1].length_cnt > 0) st |= 0x02u;
            if (sys->tri.length_cnt > 0)      st |= 0x04u;
            if (sys->noise.length_cnt > 0)    st |= 0x08u;
            if (sys->dmc.bytes_left > 0)      st |= 0x10u;
            if (sys->apu_frame_irq)           st |= 0x40u;
            sys->apu_frame_irq = false;
            update_irq_pin(sys);
            return st;
        } else if (addr == 0x4016u || addr == 0x4017u) {
            int p = (addr == 0x4016u) ? 0 : 1;
            if (sys->pad_strobe) sys->pad_shift[p] = sys->pad_buttons[p];
            uint8_t bit = (uint8_t)(sys->pad_shift[p] & 1u);
            if (!sys->pad_strobe) sys->pad_shift[p] = (uint16_t)((sys->pad_shift[p] >> 1) | 0x8000u);
            return 0x40u | bit;
        }
        return 0;
    } else if (addr >= 0x4100u && addr <= 0x41FFu && sys->native_unlocked) {
        switch (addr) {
            case 0x4100: return 0x12u; /* JES_VER = v1.2 Dual-CPU (65C02 + Z80) */
            case 0x4101: return sys->sys_ctrl;
            case 0x4102: return sys->irq_status;
            case 0x4103: return sys->irq_enable;
            case 0x4104: return sys->bank_wram;
            case 0x4105: return sys->bank_prg[0];
            case 0x4106: return sys->bank_prg[1];
            case 0x4107: return sys->bank_prg[2];
            case 0x4108: return (uint8_t)(sys->pad_buttons[0] & 0xFFu);
            case 0x4109: return (uint8_t)(sys->pad_buttons[0] >> 8);
            case 0x410A: return (uint8_t)(sys->pad_buttons[1] & 0xFFu);
            case 0x410B: return (uint8_t)(sys->pad_buttons[1] >> 8);
            case 0x410C: return (uint8_t)(sys->pad_buttons[2] & 0xFFu);
            case 0x410D: return (uint8_t)(sys->pad_buttons[2] >> 8);
            case 0x410E: return (uint8_t)(sys->pad_buttons[3] & 0xFFu);
            case 0x410F: return (uint8_t)(sys->pad_buttons[3] >> 8);
            case 0x4110: return sys->jpu_ctrl;
            case 0x4111: return (uint8_t)(sys->jpu_scanline & 0xFFu);
            case 0x4112: return sys->jpu_irq_line;
            case 0x4128: return (uint8_t)((jes_keyboard_avail(sys) ? 0x01u : 0x00u) | (sys->kbd_connected ? 0x80u : 0x00u));
            case 0x4129: return jes_keyboard_pop_ascii(sys);
            case 0x412A: return sys->kbd_mods;
            case 0x4131: return sys->bios_arg;
            case 0x4132: return sys->bios_rom_count;
            case 0x4134: {
                uint8_t active = ((sys->z80_ctrl & JES_Z80_RUN) || sys->cpu_mode == JES_CPU_MODE_Z80_SOLO)
                               ? JES_Z80_ACTIVE : 0u;
                return (uint8_t)((sys->z80_ctrl & 0x07u) | active);
            }
            case 0x4135: return sys->z80_bank;
            case 0x4137: return sys->z80_bus_active ? 0x80u : 0x00u;
            case 0x4138: case 0x4139: case 0x413A: case 0x413B:
            case 0x413C: case 0x413D: case 0x413E: case 0x413F:
                return sys->mailbox[addr - 0x4138u];
            default:
                if (addr >= 0x4180u && addr <= 0x41FEu) {
                    uint8_t off = (uint8_t)(addr - 0x4180u);
                    return (uint8_t)sys->japu_wavetables[off >> 5][off & 31u];
                }
                return 0;
        }
    } else if (addr >= 0x6000u && addr < 0x8000u) {
        uint32_t b = (uint32_t)(sys->bank_wram & 0x07u) * 8192u;
        val = sys->wram[b + (addr - 0x6000u)];
    } else if (addr >= 0x8000u) {
        uint8_t slot = (uint8_t)((addr - 0x8000u) >> 13);
        uint32_t b = clamp_bank(sys->bank_prg[slot], sys->prg_rom_size, 8192u);
        val = sys->prg_rom[(b * 8192u) + (addr & 0x1FFFu)];
    }

    /* SYNC-assisted Ricoh 2A03 BCD disable in strict NES mode ($F8 SED -> $EA NOP) */
    if (is_opcode_fetch && !sys->native_unlocked && val == 0xF8u) {
        return 0xEAu;
    }
    return val;
}

static uint8_t dma_read_src_byte(jes_system_t *sys, uint16_t addr) {
    return sys->z80_bus_active ? jes_z80_mem_read(sys, addr) : jes_bus_read(sys, addr, false);
}

static void execute_jpu_dma(jes_system_t *sys, uint8_t cmd) {
    uint32_t count = (sys->dma_len == 0) ? 65536u : sys->dma_len;
    uint8_t target = cmd & 0x03u;
    bool fill_mode = (cmd & 0x04u) != 0;
    uint8_t fixed_byte = dma_read_src_byte(sys, sys->dma_src);

    for (uint32_t i = 0; i < count; i++) {
        uint8_t b = fill_mode ? fixed_byte : dma_read_src_byte(sys, (uint16_t)(sys->dma_src + i));
        uint32_t dst = (uint32_t)sys->dma_dst + i;
        if (target == 0) {
            sys->jpu_vram[dst & 0xFFFFu] = b;
        } else if (target == 1) {
            sys->jpu_oam[dst & 0x01FFu] = b;
        } else if (target == 2) {
            uint32_t bidx = dst & 0x01FFu;
            uint16_t cur = sys->jpu_pal[bidx >> 1];
            if ((bidx & 1u) == 0) {
                sys->jpu_pal[bidx >> 1] = (cur & 0xFF00u) | b;
            } else {
                sys->jpu_pal[bidx >> 1] = (cur & 0x00FFu) | ((uint16_t)(b & 0x0Fu) << 8);
            }
        }
    }
}

void __not_in_flash_func(jes_bus_write)(jes_system_t *sys, uint16_t addr, uint8_t val) {
    /* Magic Knock on $41FF ('J'=$4A then 'S'=$53) unlocks JES Native Mode */
    if (addr == 0x41FFu) {
        if (val == 0x4Au) {
            sys->unlock_stage = 1;
        } else if (val == 0x53u && sys->unlock_stage == 1) {
            sys->native_unlocked = true;
            sys->unlock_stage = 0;
        } else {
            if (val == 0x00u) sys->native_unlocked = false;
            sys->unlock_stage = 0;
        }
        return;
    }

    if (addr < 0x2000u) {
        if (sys->native_unlocked) sys->low_ram[addr] = val;
        else                      sys->low_ram[addr & 0x07FFu] = val;
        return;
    }

    if (addr < 0x4000u) {
        if (sys->native_unlocked && addr >= 0x2008u && addr <= 0x200Fu) {
            switch (addr) {
                case 0x2008: sys->jpu_vaddr = (sys->jpu_vaddr & 0xFF00u) | val; break;
                case 0x2009: sys->jpu_vaddr = (sys->jpu_vaddr & 0x00FFu) | ((uint16_t)val << 8); break;
                case 0x200A:
                    sys->jpu_vram[sys->jpu_vaddr] = val;
                    sys->jpu_vaddr = (uint16_t)(sys->jpu_vaddr + jpu_vaddr_step(sys));
                    break;
                case 0x200B:
                    sys->jpu_paddr = val;
                    sys->jpu_pbyte_hi = false;
                    break;
                case 0x200C:
                    if (!sys->jpu_pbyte_hi) {
                        sys->jpu_pload_lo = val;
                        sys->jpu_pbyte_hi = true;
                    } else {
                        sys->jpu_pal[sys->jpu_paddr] = ((uint16_t)(val & 0x07u) << 8) | sys->jpu_pload_lo;
                        sys->jpu_paddr++;
                        sys->jpu_pbyte_hi = false;
                    }
                    break;
                default: break;
            }
            return;
        }

        switch (addr & 0x0007u) {
            case 0: { /* $2000 PPUCTRL */
                bool prev_nmi = (sys->ppu_ctrl & 0x80u) != 0;
                sys->ppu_ctrl = val;
                sys->ppu_t = (sys->ppu_t & ~0x0C00u) | (((uint16_t)val & 0x03u) << 10);
                if (!prev_nmi && (val & 0x80u) && (sys->ppu_status & 0x80u)) {
                    sys->nmi_pending = true;
                }
                break;
            }
            case 1: sys->ppu_mask = val; break;
            case 3: sys->oam_addr = val; break;
            case 4: sys->jpu_oam[sys->oam_addr++] = val; break;
            case 5: /* $2005 PPUSCROLL */
                if (!sys->ppu_w) {
                    sys->ppu_t = (sys->ppu_t & ~0x001Fu) | (val >> 3);
                    sys->ppu_x = val & 0x07u;
                    sys->ppu_w = true;
                } else {
                    sys->ppu_t = (sys->ppu_t & ~0x73E0u)
                               | (((uint16_t)val & 0x07u) << 12)
                               | (((uint16_t)val & 0xF8u) << 2);
                    sys->ppu_w = false;
                }
                break;
            case 6: /* $2006 PPUADDR */
                if (!sys->ppu_w) {
                    sys->ppu_t = (sys->ppu_t & 0x00FFu) | (((uint16_t)val & 0x3Fu) << 8);
                    sys->ppu_w = true;
                } else {
                    sys->ppu_t = (sys->ppu_t & 0xFF00u) | val;
                    sys->ppu_v = sys->ppu_t;
                    sys->ppu_w = false;
                }
                break;
            case 7: /* $2007 PPUDATA */
                nes_ppu_write(sys, sys->ppu_v, val);
                sys->ppu_v = (uint16_t)((sys->ppu_v + ((sys->ppu_ctrl & 0x04u) ? 32u : 1u)) & 0x7FFFu);
                break;
            default: break;
        }
        return;
    }

    if (addr < 0x4020u) {
        switch (addr) {
            case 0x4000: case 0x4001: case 0x4002: case 0x4003:
            case 0x4004: case 0x4005: case 0x4006: case 0x4007: {
                int ch = (addr >= 0x4004u) ? 1 : 0;
                int r  = addr & 3;
                jes_apu_pulse_t *p = &sys->pulse[ch];
                p->regs[r] = val;
                if (r == 1) p->sweep_reload = true;
                if (r == 2) p->timer_period = (p->timer_period & 0x0700u) | val;
                if (r == 3) {
                    p->timer_period = (p->timer_period & 0x00FFu) | (((uint16_t)val & 0x07u) << 8);
                    if (p->enabled) p->length_cnt = k_apu_length_table[val >> 3];
                    p->duty_pos = 0;
                    p->env_start = true;
                }
                break;
            }
            case 0x4008:
                sys->tri.regs[0] = val;
                break;
            case 0x400A:
                sys->tri.regs[2] = val;
                sys->tri.timer_period = (sys->tri.timer_period & 0x0700u) | val;
                break;
            case 0x400B:
                sys->tri.regs[3] = val;
                sys->tri.timer_period = (sys->tri.timer_period & 0x00FFu) | (((uint16_t)val & 0x07u) << 8);
                if (sys->tri.enabled) sys->tri.length_cnt = k_apu_length_table[val >> 3];
                sys->tri.linear_reload = true;
                break;
            case 0x400C: sys->noise.regs[0] = val; break;
            case 0x400E:
                sys->noise.regs[2] = val;
                sys->noise.timer_period = k_apu_noise_periods[val & 0x0Fu];
                break;
            case 0x400F:
                sys->noise.regs[3] = val;
                if (sys->noise.enabled) sys->noise.length_cnt = k_apu_length_table[val >> 3];
                sys->noise.env_start = true;
                break;
            case 0x4010:
                sys->dmc.regs[0] = val;
                sys->dmc.timer_period = k_apu_dmc_periods[val & 0x0Fu];
                break;
            case 0x4011:
                sys->dmc.output_level = val & 0x7Fu;
                break;
            case 0x4012:
                sys->dmc.sample_addr = (uint16_t)(0xC000u + ((uint16_t)val << 6));
                break;
            case 0x4013:
                sys->dmc.sample_len = (uint16_t)(((uint16_t)val << 4) + 1u);
                break;
            case 0x4014: { /* OAM DMA */
                uint16_t base = (uint16_t)val << 8;
                for (int i = 0; i < 256; i++) {
                    sys->jpu_oam[(sys->oam_addr + i) & 0xFFu] = jes_bus_read(sys, (uint16_t)(base + i), false);
                }
                sys->dma_stall_cycles += 513;
                break;
            }
            case 0x4015:
                sys->pulse[0].enabled = (val & 0x01u) != 0;
                if (!sys->pulse[0].enabled) sys->pulse[0].length_cnt = 0;
                sys->pulse[1].enabled = (val & 0x02u) != 0;
                if (!sys->pulse[1].enabled) sys->pulse[1].length_cnt = 0;
                sys->tri.enabled = (val & 0x04u) != 0;
                if (!sys->tri.enabled) sys->tri.length_cnt = 0;
                sys->noise.enabled = (val & 0x08u) != 0;
                if (!sys->noise.enabled) sys->noise.length_cnt = 0;
                sys->dmc.enabled = (val & 0x10u) != 0;
                if (!sys->dmc.enabled) {
                    sys->dmc.bytes_left = 0;
                } else if (sys->dmc.bytes_left == 0) {
                    sys->dmc.cur_addr = sys->dmc.sample_addr;
                    sys->dmc.bytes_left = sys->dmc.sample_len;
                }
                break;
            case 0x4016: {
                bool new_strobe = (val & 1u) != 0;
                if (sys->pad_strobe && !new_strobe) {
                    for (int p = 0; p < 4; p++) sys->pad_shift[p] = sys->pad_buttons[p];
                }
                sys->pad_strobe = new_strobe;
                break;
            }
            case 0x4017:
                sys->apu_frame_mode = (val >> 7) & 1u;
                sys->apu_frame_irq_inhibit = (val & 0x40u) != 0;
                if (sys->apu_frame_irq_inhibit) sys->apu_frame_irq = false;
                update_irq_pin(sys);
                break;
            default: break;
        }
        return;
    }

    /* JES Native Enhancement Block ($4100-$41FE) */
    if (addr >= 0x4100u && addr <= 0x41FEu && sys->native_unlocked) {
        if (addr >= 0x4140u && addr <= 0x416Fu) {
            uint8_t off = (uint8_t)(addr - 0x4140u);
            uint8_t ch  = off >> 3;
            uint8_t r   = off & 7u;
            sys->japu_ch[ch].regs[r] = val;
            if (r == 3) {
                bool en = (val & 0x80u) != 0;
                if (en && !sys->japu_ch[ch].playing) sys->japu_ch[ch].phase_acc = 0;
                sys->japu_ch[ch].playing = en;
            }
            return;
        }
        if (addr >= 0x4180u && addr <= 0x41FEu) {
            uint8_t off = (uint8_t)(addr - 0x4180u);
            sys->japu_wavetables[off >> 5][off & 31u] = (int8_t)val;
            return;
        }
        switch (addr) {
            case 0x4101: sys->sys_ctrl = val; break;
            case 0x4102:
                sys->irq_status &= ~val;
                update_irq_pin(sys);
                break;
            case 0x4103:
                sys->irq_enable = val;
                update_irq_pin(sys);
                break;
            case 0x4104: sys->bank_wram = val & 0x07u; break;
            case 0x4105: sys->bank_prg[0] = val; break;
            case 0x4106: sys->bank_prg[1] = val; break;
            case 0x4107: sys->bank_prg[2] = val; break;
            case 0x4110: sys->jpu_ctrl = val; break;
            case 0x4112: sys->jpu_irq_line = val; break;
            case 0x4114: sys->bg0_scroll_x = (sys->bg0_scroll_x & 0x0100u) | val; break;
            case 0x4115: sys->bg0_scroll_x = (sys->bg0_scroll_x & 0x00FFu) | (((uint16_t)val & 1u) << 8); break;
            case 0x4116: sys->bg0_scroll_y = (sys->bg0_scroll_y & 0x0100u) | val; break;
            case 0x4117: sys->bg0_scroll_y = (sys->bg0_scroll_y & 0x00FFu) | (((uint16_t)val & 1u) << 8); break;
            case 0x4118: sys->bg1_scroll_x = (sys->bg1_scroll_x & 0x0100u) | val; break;
            case 0x4119: sys->bg1_scroll_x = (sys->bg1_scroll_x & 0x00FFu) | (((uint16_t)val & 1u) << 8); break;
            case 0x411A: sys->bg1_scroll_y = (sys->bg1_scroll_y & 0x0100u) | val; break;
            case 0x411B: sys->bg1_scroll_y = (sys->bg1_scroll_y & 0x00FFu) | (((uint16_t)val & 1u) << 8); break;
            case 0x4120: sys->dma_src = (sys->dma_src & 0xFF00u) | val; break;
            case 0x4121: sys->dma_src = (sys->dma_src & 0x00FFu) | ((uint16_t)val << 8); break;
            case 0x4122: sys->dma_dst = (sys->dma_dst & 0xFF00u) | val; break;
            case 0x4123: sys->dma_dst = (sys->dma_dst & 0x00FFu) | ((uint16_t)val << 8); break;
            case 0x4124: sys->dma_len = (sys->dma_len & 0xFF00u) | val; break;
            case 0x4125: sys->dma_len = (sys->dma_len & 0x00FFu) | ((uint16_t)val << 8); break;
            case 0x4126: execute_jpu_dma(sys, val); break;
            case 0x4130:
                if (val == 0x01u) {
                    jes_populate_rom_dir_wram(sys, sys->bios_arg);
                } else if (val == 0x02u && sys->launch_cb) {
                    sys->launch_cb(sys, sys->bios_arg, sys->launch_user_data);
                }
                break;
            case 0x4131: sys->bios_arg = val; break;
            case 0x4134: {
                bool was_run = (sys->z80_ctrl & JES_Z80_RUN) != 0;
                bool now_run = (val & JES_Z80_RUN) != 0;
                sys->z80_ctrl = (uint8_t)((val & 0x07u) | (now_run ? JES_Z80_ACTIVE : 0u));
                if (!was_run && now_run) {
                    sys->z80_reset_req = true;
                    if (sys->cpu_mode == JES_CPU_MODE_6502_SOLO) {
                        sys->cpu_mode = JES_CPU_MODE_DUAL_COOP;
                    }
                }
                break;
            }
            case 0x4135: sys->z80_bank = val; break;
            case 0x4136:
                if (val & 0x01u) sys->z80_int_pending = true;
                if (val & 0x02u) sys->z80_nmi_pending = true;
                if (val & 0x04u) sys->z80_reset_req = true;
                break;
            case 0x4138: case 0x4139: case 0x413A: case 0x413B:
            case 0x413C: case 0x413D: case 0x413E: case 0x413F:
                sys->mailbox[addr - 0x4138u] = val;
                break;
            default: break;
        }
        return;
    }

    if (addr >= 0x6000u && addr < 0x8000u) {
        uint32_t b = (uint32_t)(sys->bank_wram & 0x07u) * 8192u;
        sys->wram[b + (addr - 0x6000u)] = val;
        return;
    }

    /* iNES Cartridge Mapper Writes ($8000-$FFFF) */
    if (addr >= 0x8000u && !sys->is_jes_rom) {
        uint32_t n8k = sys->prg_rom_size / 8192u;
        if (n8k == 0) n8k = 1;
        uint32_t n1k = sys->chr_mem_size / 1024u;
        if (n1k == 0) n1k = 8;

        switch (sys->mapper_id) {
            case 1: /* MMC1 */
                if (val & 0x80u) {
                    sys->mmc1_shift = 0x10;
                    sys->mmc1_count = 0;
                    sys->mmc1_ctrl |= 0x0Cu;
                    mmc1_apply(sys);
                } else {
                    sys->mmc1_shift = (uint8_t)((sys->mmc1_shift >> 1) | ((val & 1u) << 4));
                    sys->mmc1_count++;
                    if (sys->mmc1_count == 5) {
                        uint8_t reg = (uint8_t)((addr >> 13) & 3u);
                        if (reg == 0)      sys->mmc1_ctrl = sys->mmc1_shift;
                        else if (reg == 1) sys->mmc1_chr0 = sys->mmc1_shift;
                        else if (reg == 2) sys->mmc1_chr1 = sys->mmc1_shift;
                        else               sys->mmc1_prg  = sys->mmc1_shift;
                        sys->mmc1_shift = 0x10;
                        sys->mmc1_count = 0;
                        mmc1_apply(sys);
                    }
                }
                break;
            case 2: { /* UxROM (16KB switchable at $8000) */
                uint32_t b = ((uint32_t)val * 2u) % n8k;
                sys->bank_prg[0] = (uint8_t)b;
                sys->bank_prg[1] = (uint8_t)((b + 1u) % n8k);
                break;
            }
            case 3: { /* CNROM (8KB CHR switch) */
                uint32_t b = ((uint32_t)val * 8u) % n1k;
                for (int i = 0; i < 8; i++) sys->bank_chr_1k[i] = (uint16_t)((b + i) % n1k);
                break;
            }
            case 4: { /* MMC3 */
                bool even = (addr & 1u) == 0;
                if (addr < 0xA000u) {
                    if (even) sys->mmc3_bank_sel = val;
                    else      sys->mmc3_regs[sys->mmc3_bank_sel & 7u] = val;
                    mmc3_apply(sys);
                } else if (addr < 0xC000u) {
                    if (even && sys->mirror_mode != JES_MIRROR_FOUR) {
                        sys->mirror_mode = (val & 1u) ? JES_MIRROR_HORIZONTAL : JES_MIRROR_VERTICAL;
                    }
                } else if (addr < 0xE000u) {
                    if (even) sys->mmc3_irq_latch = val;
                    else      sys->mmc3_irq_reload = true;
                } else {
                    if (even) {
                        sys->mmc3_irq_en = false;
                        sys->mmc3_irq_pending = false;
                        update_irq_pin(sys);
                    } else {
                        sys->mmc3_irq_en = true;
                    }
                }
                break;
            }
            case 7: { /* AxROM (32KB PRG + 1-screen mirror) */
                uint32_t b = ((uint32_t)(val & 0x07u) * 4u) % n8k;
                for (int i = 0; i < 4; i++) sys->bank_prg[i] = (uint8_t)((b + i) % n8k);
                sys->mirror_mode = (val & 0x10u) ? JES_MIRROR_SINGLE1 : JES_MIRROR_SINGLE0;
                break;
            }
            default: break;
        }
    }
}

/* --- Scanline Video Engine (2C02 NES + 9-Bit RGB333 Native JPU) --- */
void jes_begin_frame(jes_system_t *sys) {
    sys->jpu_scanline = 0;
    if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC) {
        sys->sbc_frame_cnt++;
        if (sys->kbd_rx_head != sys->kbd_rx_tail && sys->sbc_int_cooldown == 0u) {
            sys->z80_int_pending = true;
        }
        return;
    }
    if (sys->cpu_mode == JES_CPU_MODE_TI85) {
        return;
    }
    if (sys->cpu_mode == JES_CPU_MODE_SMS) {
        bool pause_now = (sys->pad_buttons[0] & JES_BTN_START) != 0;
        if (pause_now && !sys->sms_prev_pause) {
            sys->z80_nmi_pending = true; /* Real SMS Pause button -> Z80 /NMI ($0066)! */
        }
        sys->sms_prev_pause = pause_now;
        return;
    }
    sys->ppu_status &= ~(0x80u | 0x40u | 0x20u); /* Clear VBlank, Sprite0Hit, Overflow */
    if (!sys->native_unlocked || !(sys->sys_ctrl & JES_SYS_JPU_EN)) {
        if (sys->ppu_mask & 0x18u) {
            /* Copy vertical scroll bits from t to v at pre-render dot 280..304 */
            sys->ppu_v = (sys->ppu_v & ~0x7BE0u) | (sys->ppu_t & 0x7BE0u);
        }
    }
}

static void render_nes_scanline(jes_system_t *sys, uint16_t y, uint32_t *out) {
    uint32_t backdrop = k_nes_palette_argb[sys->nes_pal[0] & 0x3Fu];
    uint8_t bg_opaque[256];
    memset(bg_opaque, 0, sizeof(bg_opaque));

    for (int x = 0; x < 256; x++) out[x] = backdrop;

    /* 1. NES 2C02 Background Layer (using live Loopy ppu_v + fine ppu_x) */
    if (sys->ppu_mask & 0x08u) {
        uint16_t v = sys->ppu_v;
        uint8_t fine_y = (uint8_t)((v >> 12) & 0x07u);
        uint16_t pat_base = (sys->ppu_ctrl & 0x10u) ? 0x1000u : 0x0000u;

        int px = -(int)sys->ppu_x;
        while (px < 256) {
            uint16_t nt_addr = 0x2000u | (v & 0x0FFFu);
            uint8_t tile_id = nes_ppu_read(sys, nt_addr);
            uint16_t attr_addr = 0x23C0u | (v & 0x0C00u) | ((v >> 4) & 0x38u) | ((v >> 2) & 0x07u);
            uint8_t attr_byte = nes_ppu_read(sys, attr_addr);
            uint8_t shift = (uint8_t)(((v >> 4) & 4u) | (v & 2u));
            uint8_t pal_hi = (uint8_t)(((attr_byte >> shift) & 0x03u) << 2);

            uint16_t chr_addr = (uint16_t)(pat_base + ((uint16_t)tile_id << 4) + fine_y);
            uint8_t p0 = nes_ppu_read(sys, chr_addr);
            uint8_t p1 = nes_ppu_read(sys, (uint16_t)(chr_addr + 8u));

            for (int bit = 0; bit < 8; bit++, px++) {
                if (px >= 0 && px < 256) {
                    if (px >= 8 || (sys->ppu_mask & 0x02u)) {
                        uint8_t c = (uint8_t)(((p0 >> (7 - bit)) & 1u) | (((p1 >> (7 - bit)) & 1u) << 1));
                        if (c != 0) {
                            bg_opaque[px] = 1;
                            out[px] = k_nes_palette_argb[sys->nes_pal[pal_hi | c] & 0x3Fu];
                        }
                    }
                }
            }

            /* Increment coarse X in v across nametable boundary */
            if ((v & 0x001Fu) == 31u) {
                v &= ~0x001Fu;
                v ^= 0x0400u;
            } else {
                v++;
            }
        }
    }

    /* 2. NES 2C02 Sprites (64 OAM entries, 8 per scanline + Sprite 0 Hit) */
    if (sys->ppu_mask & 0x10u) {
        int spr_h = (sys->ppu_ctrl & 0x20u) ? 16 : 8;
        int count = 0;
        for (int i = 0; i < 64; i++) {
            uint8_t sy   = sys->jpu_oam[i * 4 + 0];
            uint8_t tile = sys->jpu_oam[i * 4 + 1];
            uint8_t attr = sys->jpu_oam[i * 4 + 2];
            uint8_t sx   = sys->jpu_oam[i * 4 + 3];

            int row = (int)y - ((int)sy + 1);
            if (row < 0 || row >= spr_h) continue;
            if (count >= 8) {
                sys->ppu_status |= 0x20u;
                break;
            }
            count++;

            if (attr & 0x80u) row = (spr_h - 1) - row;
            uint16_t pat_addr;
            if (spr_h == 8) {
                uint16_t base = (sys->ppu_ctrl & 0x08u) ? 0x1000u : 0x0000u;
                pat_addr = (uint16_t)(base + ((uint16_t)tile << 4) + row);
            } else {
                uint16_t base = (tile & 1u) ? 0x1000u : 0x0000u;
                uint8_t t = (uint8_t)((tile & 0xFEu) + (row >= 8 ? 1 : 0));
                pat_addr = (uint16_t)(base + ((uint16_t)t << 4) + (row & 7));
            }

            uint8_t p0 = nes_ppu_read(sys, pat_addr);
            uint8_t p1 = nes_ppu_read(sys, (uint16_t)(pat_addr + 8u));
            uint8_t pal_hi = (uint8_t)(0x10u | ((attr & 0x03u) << 2));
            bool behind_bg = (attr & 0x20u) != 0;
            bool hflip = (attr & 0x40u) != 0;

            /* Sprites with lower OAM index win priority; iterate or guard overwrites */
            for (int bit = 0; bit < 8; bit++) {
                int px = (int)sx + bit;
                if (px >= 256) break;
                if (px < 8 && !(sys->ppu_mask & 0x04u)) continue;

                int b = hflip ? bit : (7 - bit);
                uint8_t c = (uint8_t)(((p0 >> b) & 1u) | (((p1 >> b) & 1u) << 1));
                if (c == 0) continue;

                if (i == 0 && bg_opaque[px] && px < 255) {
                    sys->ppu_status |= 0x40u; /* Sprite 0 Hit! */
                }
                /* Only draw if higher-priority sprite hasn't claimed this pixel yet */
                if ((bg_opaque[px] & 2u) == 0) {
                    bg_opaque[px] |= 2u;
                    if (!behind_bg || !(bg_opaque[px] & 1u)) {
                        out[px] = k_nes_palette_argb[sys->nes_pal[pal_hi | c] & 0x3Fu];
                    }
                }
            }
        }
    }
}

static void render_jpu_layer(
    const jes_system_t *sys,
    uint16_t map_base,
    uint16_t scroll_x,
    uint16_t scroll_y,
    uint16_t y,
    uint32_t *out,
    uint8_t *prio_buf,
    uint8_t layer_prio_bit
) {
    uint16_t wy = (scroll_y + y) & 0x01FFu;
    uint16_t tile_y = wy >> 3;
    uint8_t  fine_y = (uint8_t)(wy & 7u);

    for (int x = 0; x < 256; x++) {
        uint16_t wx = (scroll_x + (uint16_t)x) & 0x01FFu;
        uint16_t tile_x = wx >> 3;
        uint8_t  fine_x = (uint8_t)(wx & 7u);

        uint32_t entry_addr = (uint32_t)map_base + (((uint32_t)tile_y * 64u + tile_x) * 2u);
        uint16_t entry = (uint16_t)sys->jpu_vram[entry_addr]
                       | ((uint16_t)sys->jpu_vram[entry_addr + 1u] << 8);

        uint16_t tile_idx = entry & 0x03FFu;
        uint8_t  pal_idx  = (uint8_t)((entry >> 10) & 0x07u);
        bool     hi_prio  = (entry & 0x2000u) != 0;
        bool     hflip    = (entry & 0x4000u) != 0;
        bool     vflip    = (entry & 0x8000u) != 0;

        uint8_t py = vflip ? (uint8_t)(7u - fine_y) : fine_y;
        uint8_t px = hflip ? (uint8_t)(7u - fine_x) : fine_x;

        /* 4bpp packed chunky tile: 32 bytes/tile, 4 bytes/row, 2 pixels/byte */
        uint32_t t_addr = ((uint32_t)tile_idx * 32u) + ((uint32_t)py * 4u) + (px >> 1);
        uint8_t packed = sys->jpu_vram[t_addr & 0xFFFFu];
        uint8_t color4 = (px & 1u) ? (packed & 0x0Fu) : (packed >> 4);

        if (color4 != 0) {
            out[x] = jes_rgb333_to_argb(sys->jpu_pal[(pal_idx * 16u) + color4]);
            prio_buf[x] = (uint8_t)(layer_prio_bit | (hi_prio ? 0x80u : 0x00u));
        }
    }
}

static void render_jpu_9bit_scanline(jes_system_t *sys, uint16_t y, uint32_t *out) {
    uint32_t backdrop = jes_rgb333_to_argb(sys->jpu_pal[0]);
    uint8_t prio_buf[256];
    memset(prio_buf, 0, sizeof(prio_buf));
    for (int x = 0; x < 256; x++) out[x] = backdrop;

    /* Optional 256x240 8bpp Linear Chunky Bitmap Mode (uses full 256-entry 9-bit palette!) */
    if (sys->jpu_ctrl & JES_JPU_BITMAP_MODE) {
        uint32_t row_base = (uint32_t)y * 256u;
        for (int x = 0; x < 256; x++) {
            uint8_t idx = sys->jpu_vram[(row_base + (uint32_t)x) & 0xFFFFu];
            out[x] = jes_rgb333_to_argb(sys->jpu_pal[idx]);
        }
    } else {
        /* 1. BG1 Parallax Background ($A000) */
        if (sys->jpu_ctrl & JES_JPU_BG1_EN) {
            render_jpu_layer(sys, 0xA000u, sys->bg1_scroll_x, sys->bg1_scroll_y, y, out, prio_buf, 1u);
        }
        /* 2. BG0 Main Foreground ($8000) */
        if (sys->jpu_ctrl & JES_JPU_BG0_EN) {
            render_jpu_layer(sys, 0x8000u, sys->bg0_scroll_x, sys->bg0_scroll_y, y, out, prio_buf, 2u);
        }
    }

    /* 3. Extended 128-Sprite Engine (Up to 32 sprites/scanline, 4bpp Palettes 8..15) */
    if (sys->jpu_ctrl & JES_JPU_SPR_EN) {
        uint8_t spr_claimed[256];
        memset(spr_claimed, 0, sizeof(spr_claimed));
        uint16_t bank_hi = (sys->jpu_ctrl & JES_JPU_SPR_BANK_HI) ? 512u : 0u;
        int count = 0;

        for (int i = 0; i < 128; i++) {
            uint8_t sy   = sys->jpu_oam[i * 4 + 0];
            uint8_t t_lo = sys->jpu_oam[i * 4 + 1];
            uint8_t attr = sys->jpu_oam[i * 4 + 2];
            uint8_t sx   = sys->jpu_oam[i * 4 + 3];

            if (sy >= 240u) continue;
            int spr_size = (attr & 0x10u) ? 16 : 8;
            int row = (int)y - (int)sy;
            if (row < 0 || row >= spr_size) continue;
            if (count >= 32) break;
            count++;

            bool vflip = (attr & 0x80u) != 0;
            bool hflip = (attr & 0x40u) != 0;
            bool behind = (attr & 0x20u) != 0;
            uint8_t pal = (uint8_t)(8u + (attr & 0x07u));
            uint16_t base_tile = (uint16_t)(bank_hi | (((uint16_t)(attr & 0x08u)) << 5) | t_lo);

            int ry = vflip ? (spr_size - 1 - row) : row;
            for (int col = 0; col < spr_size; col++) {
                int screen_x = (int)sx + col;
                if (screen_x >= 256) break;
                if (spr_claimed[screen_x]) continue;

                int rx = hflip ? (spr_size - 1 - col) : col;
                uint16_t sub_tile = base_tile;
                if (spr_size == 16) {
                    sub_tile = (uint16_t)(base_tile + (rx >= 8 ? 1u : 0u) + (ry >= 8 ? 16u : 0u));
                }
                uint32_t t_addr = ((uint32_t)(sub_tile & 0x07FFu) * 32u)
                                + ((uint32_t)(ry & 7) * 4u)
                                + ((uint32_t)(rx & 7) >> 1);
                uint8_t packed = sys->jpu_vram[t_addr & 0xFFFFu];
                uint8_t color4 = (rx & 1) ? (packed & 0x0Fu) : (packed >> 4);
                if (color4 == 0) continue;

                spr_claimed[screen_x] = 1;
                bool bg_above = (prio_buf[screen_x] & 0x80u) != 0 || (behind && prio_buf[screen_x] != 0);
                if (!bg_above) {
                    out[screen_x] = jes_rgb333_to_argb(sys->jpu_pal[(pal * 16u) + color4]);
                }
            }
        }
    }
}

static void render_sms_scanline(jes_system_t *sys, uint16_t y, uint32_t *out) {
    uint32_t backdrop = sms_rgb222_to_argb(sys->sms_cram[16u + (sys->sms_vdp_reg[7] & 0x0Fu)]);

    /* Center 192-line SMS active area cleanly inside 240-line HDMI frame (24px top/bottom border) */
    if (y < 24u || y >= 216u || !(sys->sms_vdp_reg[1] & 0x40u)) {
        for (int x = 0; x < 256; x++) out[x] = backdrop;
        return;
    }

    uint16_t sms_y = (uint16_t)(y - 24u);
    uint8_t r0 = sys->sms_vdp_reg[0];
    uint8_t r1 = sys->sms_vdp_reg[1];
    uint16_t nt_base = (uint16_t)((sys->sms_vdp_reg[2] & 0x0Eu) << 10);
    uint8_t scroll_x = sys->sms_vdp_reg[8];
    uint8_t scroll_y = sys->sms_vscroll_latch;
    bool lock_top2  = (r0 & 0x40u) != 0 && sms_y < 16u;
    bool lock_rcol  = (r0 & 0x80u) != 0;

    uint8_t bg_prio[256]; /* bit0: non-zero BG pixel, bit7: BG high priority over sprites */

    /* 1. SMS VDP Mode 4 Background Tilemap (32x28 tiles, 4bpp planar) */
    for (int x = 0; x < 256; x++) {
        uint8_t sx = lock_top2 ? (uint8_t)x : (uint8_t)(x - scroll_x);
        uint16_t sy = (lock_rcol && x >= 192) ? sms_y : (uint16_t)((sms_y + scroll_y) % 224u);

        uint16_t tile_x = sx >> 3;
        uint16_t tile_y = sy >> 3;
        uint16_t entry_addr = (uint16_t)((nt_base + ((tile_y * 32u + tile_x) * 2u)) & 0x3FFFu);
        uint16_t entry = (uint16_t)sys->jpu_vram[entry_addr]
                       | ((uint16_t)sys->jpu_vram[(entry_addr + 1u) & 0x3FFFu] << 8);

        uint16_t tile_idx = entry & 0x01FFu;
        bool hflip = (entry & 0x0200u) != 0;
        bool vflip = (entry & 0x0400u) != 0;
        uint8_t pal_off = (entry & 0x0800u) ? 16u : 0u;
        bool hi_prio = (entry & 0x1000u) != 0;

        uint8_t px = hflip ? (uint8_t)(7u - (sx & 7u)) : (uint8_t)(sx & 7u);
        uint8_t py = vflip ? (uint8_t)(7u - (sy & 7u)) : (uint8_t)(sy & 7u);

        uint16_t row_addr = (uint16_t)(((tile_idx * 32u) + (py * 4u)) & 0x3FFFu);
        uint8_t bit = (uint8_t)(7u - px);
        uint8_t c = (uint8_t)(((sys->jpu_vram[row_addr + 0u] >> bit) & 1u)
                            | (((sys->jpu_vram[row_addr + 1u] >> bit) & 1u) << 1)
                            | (((sys->jpu_vram[row_addr + 2u] >> bit) & 1u) << 2)
                            | (((sys->jpu_vram[row_addr + 3u] >> bit) & 1u) << 3));

        out[x] = sms_rgb222_to_argb(sys->sms_cram[pal_off + c]);
        bg_prio[x] = (c != 0) ? (uint8_t)(1u | (hi_prio ? 0x80u : 0u)) : 0u;
    }

    /* 2. SMS VDP Mode 4 Sprites (64 in SAT, up to 8 per scanline, 0xD0 terminator) */
    uint16_t sat_base = (uint16_t)((sys->sms_vdp_reg[5] & 0x7Eu) << 7);
    uint16_t spr_pat_hi = (sys->sms_vdp_reg[6] & 0x04u) ? 256u : 0u;
    int spr_h = (r1 & 0x02u) ? 16 : 8;
    bool spr_zoom = (r1 & 0x01u) != 0;
    int eff_h = spr_zoom ? (spr_h * 2) : spr_h;
    int eff_w = spr_zoom ? 16 : 8;
    int x_shift = (r0 & 0x08u) ? -8 : 0;

    uint8_t spr_drawn[256];
    memset(spr_drawn, 0, sizeof(spr_drawn));
    int count = 0;

    for (int i = 0; i < 64; i++) {
        uint8_t raw_y = sys->jpu_vram[(sat_base + (uint16_t)i) & 0x3FFFu];
        if (raw_y == 0xD0u) break;

        int sy = (int)raw_y;
        if (sy > 0xD0) sy -= 256;
        sy += 1;
        int row = (int)sms_y - sy;
        if (row < 0 || row >= eff_h) continue;
        if (count >= 8) {
            sys->sms_vdp_status |= 0x40u; /* Sprite Overflow */
            break;
        }
        count++;

        uint16_t xn_addr = (uint16_t)((sat_base + 128u + (uint16_t)i * 2u) & 0x3FFFu);
        int sx = (int)sys->jpu_vram[xn_addr] + x_shift;
        uint16_t pat = sys->jpu_vram[(xn_addr + 1u) & 0x3FFFu];
        if (spr_h == 16) pat &= 0xFEu;
        pat |= spr_pat_hi;

        int py = spr_zoom ? (row >> 1) : row;
        uint16_t tile = (uint16_t)(pat + (py >= 8 ? 1u : 0u));
        uint16_t row_addr = (uint16_t)(((tile * 32u) + ((py & 7) * 4u)) & 0x3FFFu);

        for (int col = 0; col < eff_w; col++) {
            int screen_x = sx + col;
            if (screen_x < 0 || screen_x >= 256) continue;
            int px = spr_zoom ? (col >> 1) : col;
            uint8_t bit = (uint8_t)(7 - px);
            uint8_t c = (uint8_t)(((sys->jpu_vram[row_addr + 0u] >> bit) & 1u)
                                | (((sys->jpu_vram[row_addr + 1u] >> bit) & 1u) << 1)
                                | (((sys->jpu_vram[row_addr + 2u] >> bit) & 1u) << 2)
                                | (((sys->jpu_vram[row_addr + 3u] >> bit) & 1u) << 3));
            if (c == 0) continue;

            if (spr_drawn[screen_x]) {
                sys->sms_vdp_status |= 0x20u; /* Sprite Collision */
                continue;
            }
            spr_drawn[screen_x] = 1;
            if ((bg_prio[screen_x] & 0x80u) == 0) {
                out[screen_x] = sms_rgb222_to_argb(sys->sms_cram[16u + c]);
            }
        }
    }

    /* Leftmost 8-pixel scroll-hide mask (R0 bit 5) */
    if (r0 & 0x20u) {
        for (int x = 0; x < 8; x++) out[x] = backdrop;
    }
}

static void render_sbc_terminal_scanline(const jes_system_t *sys, uint16_t y, uint32_t *out) {
    uint32_t bg, fg, hdr_bg, hdr_fg, div_col;
    if (sys->sbc_term_theme == JES_TERM_THEME_GREEN) {
        bg = 0xFF031206u; fg = 0xFF48FF70u;
        hdr_bg = 0xFF082410u; hdr_fg = 0xFF98FFB0u; div_col = 0xFF1A6E2Cu;
    } else if (sys->sbc_term_theme == JES_TERM_THEME_NAVY) {
        bg = 0xFF081022u; fg = 0xFFE8F0FFu;
        hdr_bg = 0xFF122244u; hdr_fg = 0xFF58D8FFu; div_col = 0xFF2A5890u;
    } else { /* JES_TERM_THEME_AMBER (1985 P3 Amber default) */
        bg = 0xFF120A02u; fg = 0xFFFFB830u;
        hdr_bg = 0xFF261504u; hdr_fg = 0xFFFFD870u; div_col = 0xFF7A460Au;
    }

    if (y < 8u) {
        if (y == 7u) {
            for (int x = 0; x < 256; x++) out[x] = div_col;
            return;
        }
        for (int x = 0; x < 256; x++) out[x] = hdr_bg;

        /* Compact 42-char live hardware status bar: "JES Z80 SBC 4MHZ 56K RAM [AMB] KBD:READY  " */
        uint32_t ram_kb = (65536u - sys->sbc_rom_end) / 1024u;
        char hdr[43];
        const char *th = (sys->sbc_term_theme == JES_TERM_THEME_GREEN) ? "GRN"
                       : (sys->sbc_term_theme == JES_TERM_THEME_NAVY)  ? "NVY" : "AMB";
        const char *kb = sys->kbd_connected ? "BT/USB KBD" : "TERM READY";
        /* Manual tiny formatter to avoid stdio dependency in chipset core */
        memcpy(hdr, "JES Z80 SBC 4MHZ   K RAM [   ]            ", 42);
        hdr[17] = (char)('0' + (ram_kb / 10u) % 10u);
        hdr[18] = (char)('0' + (ram_kb % 10u));
        hdr[26] = th[0]; hdr[27] = th[1]; hdr[28] = th[2];
        for (int i = 0; i < 10 && kb[i]; i++) hdr[31 + i] = kb[i];
        hdr[42] = '\0';

        for (uint32_t col = 0; col < JES_SBC_TERM_COLS; col++) {
            uint8_t ch = (uint8_t)hdr[col];
            if (ch < 0x20u || ch > 0x7Eu) ch = ' ';
            uint8_t bits = k_term_font5x7[ch - 0x20u][y];
            int bx = 2 + (int)(col * 6u);
            for (int px = 0; px < 5; px++) {
                if (bits & (0x10u >> px)) out[bx + px] = hdr_fg;
            }
        }
        return;
    }

    if (y == 8u) {
        for (int x = 0; x < 256; x++) out[x] = bg;
        return;
    }

    uint32_t ty = (uint32_t)(y - 9u);
    uint32_t row = ty >> 3;
    uint32_t gy  = ty & 7u;

    out[0] = bg; out[1] = bg;
    out[254] = bg; out[255] = bg;

    bool cursor_on = ((sys->sbc_frame_cnt & 16u) == 0u);
    const uint8_t *line = &sys->jpu_vram[row * JES_SBC_TERM_COLS];

    for (uint32_t col = 0; col < JES_SBC_TERM_COLS; col++) {
        bool inv = cursor_on && (row == sys->sbc_term_row) && (col == sys->sbc_term_col);
        uint32_t c_fg = inv ? bg : fg;
        uint32_t c_bg = inv ? fg : bg;

        uint8_t ch = line[col];
        if (ch < 0x20u || ch > 0x7Eu) ch = ' ';
        uint8_t bits = (gy < 7u) ? k_term_font5x7[ch - 0x20u][gy] : 0u;

        int bx = 2 + (int)(col * 6u);
        for (int px = 0; px < 5; px++) {
            out[bx + px] = (bits & (0x10u >> px)) ? c_fg : c_bg;
        }
        out[bx + 5] = inv ? c_bg : bg;
    }
}

/* Helper: draw centered or left-aligned 5x7 ASCII text onto a single scanline */
static void ti85_draw_text_row(uint32_t *out, int x0, uint32_t glyph_y, const char *str, uint32_t fg) {
    if (glyph_y >= 7u) return;
    for (int i = 0; str[i]; i++) {
        uint8_t ch = (uint8_t)str[i];
        if (ch < 0x20u || ch > 0x7Eu) ch = ' ';
        uint8_t bits = k_term_font5x7[ch - 0x20u][glyph_y];
        int bx = x0 + i * 6;
        for (int px = 0; px < 5; px++) {
            int dx = bx + px;
            if (dx >= 0 && dx < 256 && (bits & (0x10u >> px))) {
                out[dx] = fg;
            }
        }
    }
}

/* Texas Instruments TI-85 128x64 Reflective Olive-Green LCD (2x integer = 256x128) */
static void render_ti85_lcd_scanline(const jes_system_t *sys, uint16_t y, uint32_t *out) {
    const uint32_t bezel_bg  = 0xFF1A1E22u;
    const uint32_t panel_bg  = 0xFF14181Cu;
    const uint32_t div_col   = 0xFF2E3740u;
    const uint32_t hdr_fg    = 0xFFD8E6C8u;
    const uint32_t ti_yellow = 0xFFE8C547u;
    const uint32_t ti_blue   = 0xFF6BB7E8u;
    const uint32_t leg_fg    = 0xFFB8C2CCu;

    /* 1. Top 8 px hardware telemetry status bar */
    if (y < 8u) {
        if (y == 7u) {
            for (int x = 0; x < 256; x++) out[x] = div_col;
            return;
        }
        for (int x = 0; x < 256; x++) out[x] = panel_bg;
        char hdr[43];
        if (sys->ti85_lcd_on) {
            memcpy(hdr, "TI-85 Z80 6MHZ  PG:0  CTR:00  LCD:ON      ", 42);
        } else {
            memcpy(hdr, "TI-85 Z80 6MHZ  PG:0  CTR:00  PRESS Q:ON  ", 42);
        }
        hdr[19] = (char)('0' + (sys->ti85_rom_page & 7u));
        hdr[26] = (char)('0' + ((sys->ti85_contrast / 10u) % 10u));
        hdr[27] = (char)('0' + (sys->ti85_contrast % 10u));
        hdr[42] = '\0';
        ti85_draw_text_row(out, 2, y, hdr, hdr_fg);
        return;
    }

    /* 2. Upper TI-85 calculator faceplate bezel (y = 8..23) */
    if (y < 24u) {
        uint32_t row_col = (y == 22u) ? 0xFF0E1114u : (y == 23u) ? 0xFF424E45u : bezel_bg;
        for (int x = 0; x < 256; x++) out[x] = row_col;
        if (y >= 11u && y < 18u) {
            ti85_draw_text_row(out, 14, (uint32_t)(y - 11u), "TEXAS INSTRUMENTS", 0xFFD4DCE2u);
            ti85_draw_text_row(out, 206, (uint32_t)(y - 11u), "TI-85", ti_yellow);
        }
        return;
    }

    /* 3. Exact 2x integer-scaled 128x64 monochrome LCD (y = 24..151 -> 256x128) */
    if (y < 152u) {
        int c = (int)(sys->ti85_contrast & 0x1Fu);
        /* Reflective olive-sage LCD substrate; gently darkens only at very high contrast */
        int bg_r = 182 - (c > 21 ? (c - 21) * 5 : 0);
        int bg_g = 202 - (c > 21 ? (c - 21) * 5 : 0);
        int bg_b = 170 - (c > 21 ? (c - 21) * 4 : 0);
        if (bg_r < 90) bg_r = 90;
        if (bg_g < 105) bg_g = 105;
        if (bg_b < 90) bg_b = 90;
        uint32_t lcd_bg = 0xFF000000u | ((uint32_t)bg_r << 16) | ((uint32_t)bg_g << 8) | (uint32_t)bg_b;

        if (!sys->ti85_lcd_on) {
            uint32_t off_col = 0xFF9FB499u;
            for (int x = 0; x < 256; x++) out[x] = off_col;
            return;
        }

        /* Active pixel ink smoothly deepens with contrast 0..12 so cold-boot CTR:10 is sharp */
        int ink = (c >= 12) ? 256 : (c * 21);
        int fg_r = bg_r + (((20 - bg_r) * ink) >> 8);
        int fg_g = bg_g + (((34 - bg_g) * ink) >> 8);
        int fg_b = bg_b + (((42 - bg_b) * ink) >> 8);
        uint32_t lcd_fg = 0xFF000000u | ((uint32_t)fg_r << 16) | ((uint32_t)fg_g << 8) | (uint32_t)fg_b;

        uint32_t lcd_y   = (uint32_t)(y - 24u) >> 1;
        uint32_t ram_off = 0x4000u + (((uint32_t)(sys->ti85_lcd_base & 0x3Fu)) << 8) + (lcd_y * 16u);
        for (uint32_t bx = 0; bx < 16u; bx++) {
            uint8_t bits = sys->wram[(ram_off + bx) & 0x7FFFu];
            uint32_t *dst = &out[bx * 16u];
            for (int bit = 0; bit < 8; bit++) {
                uint32_t px_col = (bits & (0x80u >> bit)) ? lcd_fg : lcd_bg;
                dst[bit * 2 + 0] = px_col;
                dst[bit * 2 + 1] = px_col;
            }
        }
        return;
    }

    /* 4. Lower bezel recess (y = 152..159) */
    if (y < 160u) {
        uint32_t row_col = (y == 152u) ? 0xFF424E45u : (y == 153u) ? 0xFF0E1114u : bezel_bg;
        for (int x = 0; x < 256; x++) out[x] = row_col;
        return;
    }

    /* 5. Lower keypad legend deck (y = 160..239) */
    for (int x = 0; x < 256; x++) out[x] = panel_bg;
    if (y == 160u) {
        for (int x = 0; x < 256; x++) out[x] = div_col;
        return;
    }

    if (y >= 166u && y < 173u) {
        ti85_draw_text_row(out, 4, (uint32_t)(y - 166u), "F1-F5:MENU  F6:GRAPH  F7:STAT  F8:PRGM", ti_yellow);
    } else if (y >= 179u && y < 186u) {
        ti85_draw_text_row(out, 4, (uint32_t)(y - 179u), "ESC:EXIT  ALT:2ND  CAPS:ALPHA  `:MORE", ti_blue);
    } else if (y >= 192u && y < 199u) {
        ti85_draw_text_row(out, 4, (uint32_t)(y - 192u), "X:x-VAR  S:SIN C:COS T:TAN  L:LN G:LOG", leg_fg);
    } else if (y >= 205u && y < 212u) {
        ti85_draw_text_row(out, 4, (uint32_t)(y - 205u), "0-9 . + - * / ( ) , ^  TAB:STO>  ENTER", leg_fg);
    } else if (y >= 218u && y < 225u) {
        ti85_draw_text_row(out, 4, (uint32_t)(y - 218u), "Q:ON/OFF  BKSP:DEL  DEL:CLEAR  F12:BIOS", hdr_fg);
    } else if (y >= 230u && y < 237u) {
        ti85_draw_text_row(out, 4, (uint32_t)(y - 230u), "JES-01 Z80 SILICON  128K ROM / 32K RAM", 0xFF6B7784u);
    }
}

void jes_render_scanline(jes_system_t *sys, uint16_t y, uint32_t *argb_out_256) {
    sys->jpu_scanline = y;
    if (y >= JES_SCREEN_H) return;

    if (sys->cpu_mode == JES_CPU_MODE_TI85) {
        render_ti85_lcd_scanline(sys, y, argb_out_256);
    } else if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC) {
        render_sbc_terminal_scanline(sys, y, argb_out_256);
    } else if (sys->cpu_mode == JES_CPU_MODE_SMS) {
        if (y == 24u) sys->sms_vscroll_latch = sys->sms_vdp_reg[9];
        render_sms_scanline(sys, y, argb_out_256);
    } else if (sys->native_unlocked && (sys->sys_ctrl & JES_SYS_JPU_EN)) {
        render_jpu_9bit_scanline(sys, y, argb_out_256);
    } else {
        render_nes_scanline(sys, y, argb_out_256);
    }
}

void jes_end_scanline(jes_system_t *sys, uint16_t y) {
    if (sys->cpu_mode == JES_CPU_MODE_TI85) {
        /* 4 ticks per 60 Hz frame = 240 Hz TI-85 timer & [ON] edge IRQ */
        if (y == 0u || y == 65u || y == 130u || y == 195u) {
            if (sys->ti85_on_pressed) {
                if (sys->ti85_on_irq_mask && !sys->ti85_on_prev) {
                    sys->ti85_on_irq_stat = true;
                    if (!sys->ti85_timer_mask) sys->ti85_timer_mask = 2u;
                    sys->z80_int_pending = true;
                }
                sys->ti85_on_prev = true;
            } else {
                sys->ti85_on_prev = false;
                if (sys->ti85_timer_mask) {
                    sys->ti85_timer_irq_stat = true;
                    sys->z80_int_pending = true;
                }
            }
        }
        return;
    }
    if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC) {
        if (sys->sbc_int_cooldown > 0u) {
            sys->sbc_int_cooldown--;
            if (sys->sbc_int_cooldown == 0u && sys->kbd_rx_head != sys->kbd_rx_tail) {
                sys->z80_int_pending = true;
            }
        }
        return;
    }
    /* 0. Sega Master System VDP Line Counter & Frame IRQ Timing */
    if (sys->cpu_mode == JES_CPU_MODE_SMS) {
        int sms_line = (y >= 24u) ? ((int)y - 24) : ((int)y + 238);
        if (sms_line <= 192) {
            if (sys->sms_line_cnt == 0) {
                sys->sms_line_cnt = sys->sms_vdp_reg[10];
                sys->sms_line_irq = true;
            } else {
                sys->sms_line_cnt--;
            }
        } else {
            sys->sms_line_cnt = sys->sms_vdp_reg[10];
        }
        if (sms_line == 192) {
            sys->sms_vdp_status |= 0x80u; /* Frame VBlank IRQ! */
        }
        sms_update_irq(sys);
        return;
    }
    /* 1. NES Loopy v Y-increment & H-copy at dot 256 / 257 */
    if (!sys->native_unlocked || !(sys->sys_ctrl & JES_SYS_JPU_EN)) {
        if (y < 240 && (sys->ppu_mask & 0x18u)) {
            if ((sys->ppu_v & 0x7000u) != 0x7000u) {
                sys->ppu_v += 0x1000u;
            } else {
                sys->ppu_v &= ~0x7000u;
                uint16_t cy = (sys->ppu_v & 0x03E0u) >> 5;
                if (cy == 29u) {
                    cy = 0;
                    sys->ppu_v ^= 0x0800u;
                } else if (cy == 31u) {
                    cy = 0;
                } else {
                    cy++;
                }
                sys->ppu_v = (uint16_t)((sys->ppu_v & ~0x03E0u) | (cy << 5));
            }
            /* Copy horizontal scroll bits from t to v */
            sys->ppu_v = (uint16_t)((sys->ppu_v & ~0x041Fu) | (sys->ppu_t & 0x041Fu));

            /* MMC3 A12 Scanline IRQ Counter (clocks on visible scanlines when rendering is enabled) */
            if (!sys->is_jes_rom && sys->mapper_id == 4) {
                if (sys->mmc3_irq_cnt == 0 || sys->mmc3_irq_reload) {
                    sys->mmc3_irq_cnt = sys->mmc3_irq_latch;
                    sys->mmc3_irq_reload = false;
                } else {
                    sys->mmc3_irq_cnt--;
                }
                if (sys->mmc3_irq_cnt == 0 && sys->mmc3_irq_en) {
                    sys->mmc3_irq_pending = true;
                    update_irq_pin(sys);
                }
            }
        }
    }

    /* 2. JES Native Hardware Scanline IRQ ($4112) */
    if (sys->native_unlocked && y < 240 && y == sys->jpu_irq_line) {
        sys->irq_status |= 0x40u;
        update_irq_pin(sys);
    }

    /* 3. VBlank Entry at Scanline 241 -> Set $2002.7, pipeline 6502 /NMI and Z80 ~INT */
    if (y == 241) {
        sys->ppu_status |= 0x80u;
        sys->irq_status |= 0x80u;
        if (sys->cpu_mode != JES_CPU_MODE_Z80_SOLO) {
            if ((sys->ppu_ctrl & 0x80u) || (sys->native_unlocked && (sys->irq_enable & 0x80u))) {
                sys->nmi_delay = 4;
            }
        }
        if (sys->cpu_mode == JES_CPU_MODE_Z80_SOLO) {
            if ((sys->irq_enable & 0x80u) || (sys->z80_ctrl & JES_Z80_VBL_INT)) {
                sys->z80_int_pending = true;
            }
        } else if ((sys->z80_ctrl & JES_Z80_RUN) && (sys->z80_ctrl & JES_Z80_VBL_INT)) {
            sys->z80_int_pending = true;
        }
    }
}

/* --- Z80 Shared-Bus Memory & ~IORQ Port Interface (SRAM-resident on RP2350B) --- */
uint8_t __not_in_flash_func(jes_z80_mem_read)(jes_system_t *sys, uint16_t addr) {
    if (sys->cpu_mode == JES_CPU_MODE_TI85) {
        if (addr < 0x4000u) {
            return sys->prg_rom[addr];
        } else if (addr < 0x8000u) {
            uint32_t pg = (uint32_t)(sys->ti85_rom_page & 0x07u);
            return sys->prg_rom[(pg << 14) | (addr & 0x3FFFu)];
        } else {
            return sys->wram[addr - 0x8000u];
        }
    }
    if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC) {
        if (addr < sys->sbc_rom_end) {
            return (addr < sys->prg_rom_size) ? sys->prg_rom[addr] : 0xFFu;
        }
        return sys->wram[addr];
    }
    if (sys->cpu_mode == JES_CPU_MODE_SMS) {
        if (sys->mapper_id == 1u) {
            /* Codemasters SMS Mapper: 3x full 16KB switchable banks ($0000/$4000/$8000) + optional $A000 8KB RAM */
            if (addr < 0x4000u) {
                uint32_t b = clamp_bank(sys->sms_slot[0], sys->prg_rom_size, 16384u);
                return sys->prg_rom[(b * 16384u) + addr];
            } else if (addr < 0x8000u) {
                uint32_t b = clamp_bank(sys->sms_slot[1], sys->prg_rom_size, 16384u);
                return sys->prg_rom[(b * 16384u) + (addr - 0x4000u)];
            } else if (addr < 0xC000u) {
                if (addr >= 0xA000u && (sys->sms_ram_ctrl & 0x80u)) {
                    return sys->wram[addr - 0xA000u];
                }
                uint32_t b = clamp_bank(sys->sms_slot[2], sys->prg_rom_size, 16384u);
                return sys->prg_rom[(b * 16384u) + (addr - 0x8000u)];
            } else {
                return sys->z80_ram[addr & 0x1FFFu];
            }
        }
        if (addr < 0x0400u) {
            /* First 1KB always fixed to ROM $0000-$03FF on Sega Mapper (Z80 reset/IRQ/NMI vectors!) */
            return (addr < sys->prg_rom_size) ? sys->prg_rom[addr] : sys->prg_rom[addr % sys->prg_rom_size];
        } else if (addr < 0x4000u) {
            uint32_t b = clamp_bank(sys->sms_slot[0], sys->prg_rom_size, 16384u);
            return sys->prg_rom[(b * 16384u) + addr];
        } else if (addr < 0x8000u) {
            uint32_t b = clamp_bank(sys->sms_slot[1], sys->prg_rom_size, 16384u);
            return sys->prg_rom[(b * 16384u) + (addr - 0x4000u)];
        } else if (addr < 0xC000u) {
            if (sys->sms_ram_ctrl & 0x08u) {
                uint32_t rbank = (sys->sms_ram_ctrl & 0x04u) ? 16384u : 0u;
                return sys->wram[rbank + (addr - 0x8000u)];
            }
            uint32_t b = clamp_bank(sys->sms_slot[2], sys->prg_rom_size, 16384u);
            return sys->prg_rom[(b * 16384u) + (addr - 0x8000u)];
        } else {
            return sys->z80_ram[addr & 0x1FFFu]; /* 8KB Work RAM mirrored at $C000 & $E000 */
        }
    }

    if (addr < 0x2000u) {
        if (sys->z80_ctrl & JES_Z80_RAMBOOT) {
            return sys->wram[addr];
        }
        uint32_t b = clamp_bank(sys->z80_bank, sys->prg_rom_size, 8192u);
        return sys->prg_rom[(b * 8192u) + addr];
    } else if (addr < 0x4000u) {
        uint32_t b = clamp_bank((uint32_t)sys->z80_bank + 1u, sys->prg_rom_size, 8192u);
        return sys->prg_rom[(b * 8192u) + (addr - 0x2000u)];
    } else if (addr < 0xC000u) {
        uint8_t slot = (uint8_t)((addr - 0x4000u) >> 13); /* 0..3 -> bank_prg[0..3] */
        uint32_t b = clamp_bank(sys->bank_prg[slot], sys->prg_rom_size, 8192u);
        return sys->prg_rom[(b * 8192u) + (addr & 0x1FFFu)];
    } else if (addr < 0xE000u) {
        return sys->z80_ram[addr - 0xC000u];
    } else {
        uint32_t b = (uint32_t)(sys->bank_wram & 0x07u) * 8192u;
        return sys->wram[b + (addr - 0xE000u)];
    }
}

void __not_in_flash_func(jes_z80_mem_write)(jes_system_t *sys, uint16_t addr, uint8_t val) {
    if (sys->cpu_mode == JES_CPU_MODE_TI85) {
        if (addr >= 0x8000u) {
            sys->wram[addr - 0x8000u] = val;
        }
        return;
    }
    if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC) {
        if (addr >= sys->sbc_rom_end) {
            sys->wram[addr] = val;
        }
        return;
    }
    if (sys->cpu_mode == JES_CPU_MODE_SMS) {
        if (sys->mapper_id == 1u) {
            /* Codemasters SMS Mapper ($0000 = Slot 0, $4000 = Slot 1 + bit7 RAM en, $8000 = Slot 2) */
            if (addr < 0x4000u) {
                sys->sms_slot[0] = (uint8_t)(val & 0x3Fu);
            } else if (addr < 0x8000u) {
                sys->sms_slot[1] = (uint8_t)(val & 0x3Fu);
                sys->sms_ram_ctrl = (uint8_t)(val & 0x80u);
            } else if (addr < 0xC000u) {
                if (addr >= 0xA000u && (sys->sms_ram_ctrl & 0x80u)) {
                    sys->wram[addr - 0xA000u] = val;
                } else {
                    sys->sms_slot[2] = (uint8_t)(val & 0x3Fu);
                }
            } else {
                sys->z80_ram[addr & 0x1FFFu] = val;
            }
            return;
        }
        if (addr >= 0x8000u && addr < 0xC000u && (sys->sms_ram_ctrl & 0x08u)) {
            uint32_t rbank = (sys->sms_ram_ctrl & 0x04u) ? 16384u : 0u;
            sys->wram[rbank + (addr - 0x8000u)] = val;
        } else if (addr >= 0xC000u) {
            sys->z80_ram[addr & 0x1FFFu] = val;
            /* Sega Mapper Paging Registers ($FFFC-$FFFF) */
            if (addr == 0xFFFCu)      sys->sms_ram_ctrl = val;
            else if (addr == 0xFFFDu) sys->sms_slot[0] = val;
            else if (addr == 0xFFFEu) sys->sms_slot[1] = val;
            else if (addr == 0xFFFFu) sys->sms_slot[2] = val;
        }
        return;
    }

    if (addr < 0x2000u && (sys->z80_ctrl & JES_Z80_RAMBOOT)) {
        sys->wram[addr] = val;
    } else if (addr >= 0xC000u && addr < 0xE000u) {
        sys->z80_ram[addr - 0xC000u] = val;
    } else if (addr >= 0xE000u) {
        uint32_t b = (uint32_t)(sys->bank_wram & 0x07u) * 8192u;
        sys->wram[b + (addr - 0xE000u)] = val;
    }
}

uint8_t __not_in_flash_func(jes_z80_io_read)(jes_system_t *sys, uint16_t port) {
    uint8_t p = (uint8_t)(port & 0xFFu);
    if (sys->cpu_mode == JES_CPU_MODE_TI85) {
        switch (p & 0x07u) {
            case 0x01u: { /* 7x8 active-low matrix keypad read */
                uint8_t data = 0xFFu;
                if (sys->ti85_kbd_mask != 0x7Fu) {
                    for (uint8_t row = 0; row < 7u; row++) {
                        if (((~sys->ti85_kbd_mask) & (1u << row)) != 0u) {
                            for (uint8_t col = 0; col < 8u; col++) {
                                if (sys->ti85_keys[col] & (1u << row)) {
                                    data &= (uint8_t)~(1u << col);
                                }
                            }
                        }
                    }
                }
                return data;
            }
            case 0x03u: { /* Interrupt status, LCD status, live [ON] key state */
                uint8_t data = 0u;
                if (sys->ti85_lcd_on)         data |= sys->ti85_lcd_mask;
                if (sys->ti85_on_irq_stat)    data |= 0x01u;
                if (sys->ti85_timer_irq_stat) data |= 0x04u;
                if (!sys->ti85_on_pressed)    data |= 0x08u;
                sys->ti85_on_irq_stat = false;
                sys->ti85_timer_irq_stat = false;
                sys->z80_int_pending = false;
                return data;
            }
            case 0x05u: return sys->ti85_rom_page;
            case 0x06u: return sys->ti85_power_mode;
            case 0x07u: /* Link port (idle tip & ring pulled high) */
                return (uint8_t)((~((sys->ti85_link_pcr >> 2) & (sys->ti85_link_pcr >> 4)) & 0x03u)
                               | (sys->ti85_link_pcr & 0xFCu));
            default:
                return 0xFFu;
        }
    }
    if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC) {
        bool avail = (sys->kbd_rx_head != sys->kbd_rx_tail);
        switch (p) {
            case 0x00u: /* Intel 8251 DATA / Direct RetroShield UART RX */
                return jes_keyboard_pop_ascii(sys);
            case 0x01u: /* Intel 8251 STATUS: DSR(0x80)|TxE(0x04)|TxRDY(0x01) + RxRDY(0x02) */
                return (uint8_t)(0x85u | (avail ? 0x02u : 0x00u));
            case 0x10u: return (uint8_t)(sys->sbc_fdc_sec & 0xFFu);
            case 0x11u: return (uint8_t)(sys->sbc_fdc_sec >> 8);
            case 0x12u: return (uint8_t)(sys->sbc_fdc_dma & 0xFFu);
            case 0x13u: return (uint8_t)(sys->sbc_fdc_dma >> 8);
            case 0x14u: return sys->sbc_fdc_stat;
            case 0x80u: { /* Motorola MC6850 ACIA STATUS: TDRE(0x02) + RDRF(0x01) + IRQ(0x80) */
                uint8_t st = 0x02u;
                if (avail) {
                    st |= 0x01u;
                    if (sys->sbc_6850_ctrl & 0x80u) st |= 0x80u;
                }
                return st;
            }
            case 0x81u: /* Motorola MC6850 ACIA DATA RX */
                return jes_keyboard_pop_ascii(sys);
            default:
                return 0xFFu;
        }
    }
    if (sys->cpu_mode == JES_CPU_MODE_SMS) {
        switch (p & 0xC1u) {
            case 0x40: { /* $7E: VDP V-Counter (exact NTSC 262-line jump at 0xDA -> 0xD5) */
                int sms_line = (sys->jpu_scanline >= 24u) ? ((int)sys->jpu_scanline - 24) : ((int)sys->jpu_scanline + 238);
                return (sms_line <= 218) ? (uint8_t)sms_line : (uint8_t)(sms_line - 6);
            }
            case 0x41: /* $7F: VDP H-Counter */
                return 0x00u;
            case 0x80: { /* $BE: VDP Data Read (delayed buffer) */
                sys->sms_vdp_latch = false;
                uint8_t out = sys->sms_vdp_read_buf;
                sys->sms_vdp_read_buf = sys->jpu_vram[sys->sms_vdp_addr & 0x3FFFu];
                sys->sms_vdp_addr = (uint16_t)((sys->sms_vdp_addr + 1u) & 0x3FFFu);
                return out;
            }
            case 0x81: { /* $BF: VDP Status Read (clears flags & releases ~INT) */
                uint8_t st = sys->sms_vdp_status;
                sys->sms_vdp_status = 0;
                sys->sms_line_irq = false;
                sys->sms_vdp_latch = false;
                sms_update_irq(sys);
                return st;
            }
            case 0xC0: { /* $DC: Controller Port A/B (Active-Low: 0=pressed, 1=released) */
                uint16_t p0 = sys->pad_buttons[0];
                uint16_t p1 = sys->pad_buttons[1];
                uint8_t v = 0xFFu;
                if (p0 & JES_BTN_UP)    v &= ~(1u << 0);
                if (p0 & JES_BTN_DOWN)  v &= ~(1u << 1);
                if (p0 & JES_BTN_LEFT)  v &= ~(1u << 2);
                if (p0 & JES_BTN_RIGHT) v &= ~(1u << 3);
                if (p0 & JES_BTN_A)     v &= ~(1u << 4); /* SMS Button 1 */
                if (p0 & JES_BTN_B)     v &= ~(1u << 5); /* SMS Button 2 */
                if (p1 & JES_BTN_UP)    v &= ~(1u << 6);
                if (p1 & JES_BTN_DOWN)  v &= ~(1u << 7);
                return v;
            }
            case 0xC1: { /* $DD: Controller Port B + Reset + Region TH Pins */
                uint16_t p1 = sys->pad_buttons[1];
                uint8_t v = 0xFFu;
                if (p1 & JES_BTN_LEFT)  v &= ~(1u << 0);
                if (p1 & JES_BTN_RIGHT) v &= ~(1u << 1);
                if (p1 & JES_BTN_A)     v &= ~(1u << 2);
                if (p1 & JES_BTN_B)     v &= ~(1u << 3);
                /* Reflect TH output levels from $3F so Export BIOS/game region checks pass */
                if (!(sys->sms_io_ctrl & 0x02u) && !(sys->sms_io_ctrl & 0x20u)) v &= ~(1u << 6);
                if (!(sys->sms_io_ctrl & 0x08u) && !(sys->sms_io_ctrl & 0x80u)) v &= ~(1u << 7);
                return v;
            }
            default:
                return 0xFFu;
        }
    }

    if (p < 0x80u) {
        return jes_bus_read(sys, (uint16_t)(0x4100u + p), false);
    } else if (p <= 0x87u) {
        return jes_bus_read(sys, (uint16_t)(0x2008u + (p - 0x80u)), false);
    } else if (p == 0x88u) {
        return sys->z80_wt_idx;
    } else if (p == 0x89u) {
        uint8_t off = (uint8_t)(sys->z80_wt_idx % 127u);
        sys->z80_wt_idx = (uint8_t)((off + 1u) % 127u);
        return (uint8_t)sys->japu_wavetables[off >> 5][off & 31u];
    } else if (p >= 0x90u && p <= 0x97u) {
        return jes_bus_read(sys, (uint16_t)(0x2000u + (p - 0x90u)), false);
    } else if (p >= 0xA0u && p <= 0xB7u) {
        return jes_bus_read(sys, (uint16_t)(0x4000u + (p - 0xA0u)), false);
    }
    return 0xFFu;
}

void __not_in_flash_func(jes_z80_io_write)(jes_system_t *sys, uint16_t port, uint8_t val) {
    uint8_t p = (uint8_t)(port & 0xFFu);
    if (sys->cpu_mode == JES_CPU_MODE_TI85) {
        switch (p & 0x07u) {
            case 0x00u: sys->ti85_lcd_base = val; break;
            case 0x01u: sys->ti85_kbd_mask = val & 0x7Fu; break;
            case 0x02u: sys->ti85_contrast = val & 0x1Fu; break;
            case 0x03u:
                if (!(val & 0x08u)) {
                    sys->ti85_timer_mask = 0u;
                } else if (val & 0x02u) {
                    sys->ti85_timer_mask = 2u;
                }
                sys->ti85_on_irq_mask = val & 0x01u;
                sys->ti85_lcd_mask    = val & 0x02u;
                sys->ti85_lcd_on      = (val & 0x08u) != 0;
                break;
            case 0x04u: sys->ti85_port4 = val; break;
            case 0x05u: sys->ti85_rom_page = val; break;
            case 0x06u: sys->ti85_power_mode = val; break;
            case 0x07u: sys->ti85_link_pcr = val & 0xFCu; break;
            default: break;
        }
        return;
    }
    if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC) {
        switch (p) {
            case 0x00u: /* Intel 8251 DATA / Direct RetroShield UART TX */
            case 0x81u: /* Motorola MC6850 ACIA DATA TX */
                sbc_term_putc(sys, val);
                break;
            case 0x01u: /* Intel 8251 MODE/CMD */
                sys->sbc_8251_cmd = val;
                break;
            case 0x10u: sys->sbc_fdc_sec = (uint16_t)((sys->sbc_fdc_sec & 0xFF00u) | val); break;
            case 0x11u: sys->sbc_fdc_sec = (uint16_t)((sys->sbc_fdc_sec & 0x00FFu) | ((uint16_t)val << 8)); break;
            case 0x12u: sys->sbc_fdc_dma = (uint16_t)((sys->sbc_fdc_dma & 0xFF00u) | val); break;
            case 0x13u: sys->sbc_fdc_dma = (uint16_t)((sys->sbc_fdc_dma & 0x00FFu) | ((uint16_t)val << 8)); break;
            case 0x14u: { /* Virtual CP/M 128-byte Sector Transfer (1=Read Disk->RAM, 2=Write RAM->Disk) */
                uint32_t off = (uint32_t)sys->sbc_fdc_sec * 128u;
                if (off + 128u <= sys->prg_rom_size) {
                    if (val == 1u) {
                        for (uint32_t i = 0; i < 128u; i++) {
                            sys->wram[(uint16_t)(sys->sbc_fdc_dma + i)] = sys->prg_rom[off + i];
                        }
                        sys->sbc_fdc_stat = 0u;
                    } else if (val == 2u) {
                        for (uint32_t i = 0; i < 128u; i++) {
                            sys->prg_rom[off + i] = sys->wram[(uint16_t)(sys->sbc_fdc_dma + i)];
                        }
                        sys->sbc_fdc_stat = 0u;
                    } else {
                        sys->sbc_fdc_stat = 1u;
                    }
                } else {
                    sys->sbc_fdc_stat = 1u;
                }
                break;
            }
            case 0x80u: /* Motorola MC6850 ACIA CTRL */
                if ((val & 0x03u) == 0x03u) {
                    sys->sbc_6850_ctrl = 0x00u; /* Master reset */
                } else {
                    sys->sbc_6850_ctrl = val;
                }
                break;
            default:
                break;
        }
        return;
    }
    if (sys->cpu_mode == JES_CPU_MODE_SMS) {
        switch (p & 0xC1u) {
            case 0x01: /* $3F: I/O Port Control (Region/TH lines) */
                sys->sms_io_ctrl = val;
                break;
            case 0x40:
            case 0x41: /* $7E/$7F: TI SN76489 PSG */
                sms_psg_write(sys, val);
                break;
            case 0x80: /* $BE: VDP Data Write (VRAM or CRAM) */
                sys->sms_vdp_latch = false;
                if (sys->sms_vdp_code == 3u) {
                    sys->sms_cram[sys->sms_vdp_addr & 0x1Fu] = val & 0x3Fu;
                } else {
                    sys->jpu_vram[sys->sms_vdp_addr & 0x3FFFu] = val;
                }
                sys->sms_vdp_read_buf = val;
                sys->sms_vdp_addr = (uint16_t)((sys->sms_vdp_addr + 1u) & 0x3FFFu);
                break;
            case 0x81: /* $BF: VDP Control Write (2-byte command/register latch) */
                if (!sys->sms_vdp_latch) {
                    sys->sms_vdp_latch_lo = val;
                    sys->sms_vdp_addr = (uint16_t)((sys->sms_vdp_addr & 0x3F00u) | val);
                    sys->sms_vdp_latch = true;
                } else {
                    sys->sms_vdp_latch = false;
                    sys->sms_vdp_addr = (uint16_t)((((uint16_t)val & 0x3Fu) << 8) | sys->sms_vdp_latch_lo);
                    sys->sms_vdp_code = (val >> 6) & 0x03u;
                    if (sys->sms_vdp_code == 0u) {
                        sys->sms_vdp_read_buf = sys->jpu_vram[sys->sms_vdp_addr & 0x3FFFu];
                        sys->sms_vdp_addr = (uint16_t)((sys->sms_vdp_addr + 1u) & 0x3FFFu);
                    } else if (sys->sms_vdp_code == 2u) {
                        sys->sms_vdp_reg[val & 0x0Fu] = sys->sms_vdp_latch_lo;
                        sms_update_irq(sys);
                    }
                }
                break;
            default:
                break;
        }
        return;
    }

    if (p < 0x80u) {
        jes_bus_write(sys, (uint16_t)(0x4100u + p), val);
    } else if (p <= 0x87u) {
        jes_bus_write(sys, (uint16_t)(0x2008u + (p - 0x80u)), val);
    } else if (p == 0x88u) {
        sys->z80_wt_idx = (uint8_t)(val % 127u);
    } else if (p == 0x89u) {
        uint8_t off = (uint8_t)(sys->z80_wt_idx % 127u);
        sys->japu_wavetables[off >> 5][off & 31u] = (int8_t)val;
        sys->z80_wt_idx = (uint8_t)((off + 1u) % 127u);
    } else if (p >= 0x90u && p <= 0x97u) {
        jes_bus_write(sys, (uint16_t)(0x2000u + (p - 0x90u)), val);
    } else if (p >= 0xA0u && p <= 0xB7u) {
        jes_bus_write(sys, (uint16_t)(0x4000u + (p - 0xA0u)), val);
    } else if (p == 0xFFu) {
        jes_bus_write(sys, 0x41FFu, val);
    }
}

/* --- Audio Engine: 2A03 APU + 6-Channel Stereo Wavetable/PCM --- */
static void apu_clock_quarter_frame(jes_system_t *sys) {
    /* Pulse 1 & 2 Envelopes */
    for (int i = 0; i < 2; i++) {
        jes_apu_pulse_t *p = &sys->pulse[i];
        if (p->env_start) {
            p->env_start = false;
            p->env_vol = 15;
            p->env_div = p->regs[0] & 0x0Fu;
        } else if (p->env_div > 0) {
            p->env_div--;
        } else {
            p->env_div = p->regs[0] & 0x0Fu;
            if (p->env_vol > 0) p->env_vol--;
            else if (p->regs[0] & 0x20u) p->env_vol = 15;
        }
    }
    /* Noise Envelope */
    if (sys->noise.env_start) {
        sys->noise.env_start = false;
        sys->noise.env_vol = 15;
        sys->noise.env_div = sys->noise.regs[0] & 0x0Fu;
    } else if (sys->noise.env_div > 0) {
        sys->noise.env_div--;
    } else {
        sys->noise.env_div = sys->noise.regs[0] & 0x0Fu;
        if (sys->noise.env_vol > 0) sys->noise.env_vol--;
        else if (sys->noise.regs[0] & 0x20u) sys->noise.env_vol = 15;
    }
    /* Triangle Linear Counter */
    if (sys->tri.linear_reload) {
        sys->tri.linear_cnt = sys->tri.regs[0] & 0x7Fu;
    } else if (sys->tri.linear_cnt > 0) {
        sys->tri.linear_cnt--;
    }
    if ((sys->tri.regs[0] & 0x80u) == 0) {
        sys->tri.linear_reload = false;
    }
}

static void apu_clock_half_frame(jes_system_t *sys) {
    for (int i = 0; i < 2; i++) {
        jes_apu_pulse_t *p = &sys->pulse[i];
        if ((p->regs[0] & 0x20u) == 0 && p->length_cnt > 0) p->length_cnt--;

        /* Frequency Sweep Unit */
        uint8_t shift = p->regs[1] & 0x07u;
        bool sweep_en = (p->regs[1] & 0x80u) != 0 && shift > 0;
        if (p->sweep_div == 0 && sweep_en && p->timer_period >= 8) {
            uint16_t delta = p->timer_period >> shift;
            int32_t target = (p->regs[1] & 0x08u)
                ? ((int32_t)p->timer_period - (int32_t)delta - (i == 0 ? 1 : 0))
                : ((int32_t)p->timer_period + (int32_t)delta);
            if (target >= 0 && target <= 0x7FF) p->timer_period = (uint16_t)target;
        }
        if (p->sweep_div == 0 || p->sweep_reload) {
            p->sweep_div = (p->regs[1] >> 4) & 0x07u;
            p->sweep_reload = false;
        } else {
            p->sweep_div--;
        }
    }
    if ((sys->tri.regs[0] & 0x80u) == 0 && sys->tri.length_cnt > 0) sys->tri.length_cnt--;
    if ((sys->noise.regs[0] & 0x20u) == 0 && sys->noise.length_cnt > 0) sys->noise.length_cnt--;
}

void __not_in_flash_func(jes_audio_tick_cpu_cycles)(jes_system_t *sys, uint32_t cpu_cycles, bool turbo_3m58) {
    /* Normalize 3.58 MHz ticks by 2 so 2A03 frame sequencer stays at exact 240 Hz! */
    uint32_t apu_ticks = turbo_3m58 ? (cpu_cycles >> 1) : cpu_cycles;
    if (apu_ticks == 0 && cpu_cycles > 0) apu_ticks = 1;

    uint32_t prev = sys->apu_cycle_acc;
    sys->apu_cycle_acc += apu_ticks;
    /* Quarter-frame every 7457 CPU cycles (~240 Hz) */
    while (sys->apu_cycle_acc >= 7457u) {
        sys->apu_cycle_acc -= 7457u;
        apu_clock_quarter_frame(sys);
        if ((prev & 1u) == 1u) apu_clock_half_frame(sys);
        prev++;
    }
}

void jes_audio_render_samples(jes_system_t *sys, int16_t *stereo_lr_out, size_t frames, bool turbo_3m58) {
    (void)turbo_3m58;
    if (sys->cpu_mode == JES_CPU_MODE_TI85) {
        memset(stereo_lr_out, 0, frames * 2u * sizeof(int16_t));
        return;
    }
    if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC) {
        /* Silent terminal idle, or crisp 880 Hz square beep on ASCII BEL (0x07) */
        for (size_t s = 0; s < frames; s++) {
            int32_t v = 0;
            if (sys->sbc_bel_samples > 0u) {
                /* 48000 / 880 ~= 54 samples/cycle -> toggle every 27 samples */
                v = ((sys->sbc_bel_samples / 27u) & 1u) ? 2400 : -2400;
                sys->sbc_bel_samples--;
            }
            jes_audio_filter_stereo(sys, v, v, &stereo_lr_out[s * 2 + 0], &stereo_lr_out[s * 2 + 1]);
        }
        return;
    }
    if (sys->cpu_mode == JES_CPU_MODE_SMS) {
        /* TI SN76489 PSG @ 3.579545 MHz / 16 = 223,721.56 Hz -> 4.660866 ticks / 48 kHz sample */
        const uint32_t psg_step_fp = 1193u; /* 8.8 fixed-point */
        static uint32_t psg_frac = 0;

        for (size_t s = 0; s < frames; s++) {
            psg_frac += psg_step_fp;
            uint32_t ticks = psg_frac >> 8;
            psg_frac &= 0xFFu;

            for (uint32_t t = 0; t < ticks; t++) {
                for (int i = 0; i < 3; i++) {
                    if (sys->psg_cnt[i] > 0) sys->psg_cnt[i]--;
                    if (sys->psg_cnt[i] == 0) {
                        sys->psg_cnt[i] = sys->psg_tone[i];
                        if (sys->psg_tone[i] > 1u) sys->psg_out[i] = (int8_t)-sys->psg_out[i];
                        else                       sys->psg_out[i] = 1;
                    }
                }
                if (sys->psg_cnt[3] > 0) sys->psg_cnt[3]--;
                if (sys->psg_cnt[3] == 0) {
                    uint8_t nr = (uint8_t)(sys->psg_tone[3] & 3u);
                    sys->psg_cnt[3] = (nr == 0) ? 0x10u : (nr == 1) ? 0x20u : (nr == 2) ? 0x40u : sys->psg_tone[2];
                    sys->psg_out[3] = (int8_t)-sys->psg_out[3];
                    if (sys->psg_out[3] > 0) {
                        uint16_t fb = (sys->psg_tone[3] & 4u)
                            ? ((sys->psg_lfsr & 1u) ^ ((sys->psg_lfsr >> 3) & 1u))
                            : (sys->psg_lfsr & 1u);
                        sys->psg_lfsr = (uint16_t)((sys->psg_lfsr >> 1) | (fb << 15));
                    }
                }
            }

            int32_t mix = 0;
            for (int i = 0; i < 3; i++) {
                mix += (int32_t)sys->psg_out[i] * (int32_t)k_psg_vol[sys->psg_vol[i] & 0x0Fu];
            }
            int32_t n_pol = (sys->psg_lfsr & 1u) ? 1 : -1;
            mix += n_pol * (int32_t)k_psg_vol[sys->psg_vol[3] & 0x0Fu];
            jes_audio_filter_stereo(sys, mix, mix, &stereo_lr_out[s * 2 + 0], &stereo_lr_out[s * 2 + 1]);
        }
        return;
    }

    /* 1.789773 MHz / 48000 Hz = 37.2869 CPU cycles per output sample (2A03 pulse/noise clock at CPU/2 = 18.643) */
    const uint32_t apu_step_fp = (uint32_t)(18.64346 * 256.0); /* 8-bit fractional */
    static uint32_t frac_acc = 0;

    for (size_t s = 0; s < frames; s++) {
        frac_acc += apu_step_fp;
        uint32_t half_ticks = frac_acc >> 8;
        frac_acc &= 0xFFu;

        /* Step 2A03 Timers */
        for (uint32_t t = 0; t < half_ticks; t++) {
            for (int i = 0; i < 2; i++) {
                jes_apu_pulse_t *p = &sys->pulse[i];
                if (p->timer_val == 0) {
                    p->timer_val = p->timer_period;
                    p->duty_pos = (p->duty_pos + 1u) & 7u;
                } else {
                    p->timer_val--;
                }
            }
            /* Triangle clocks at 2x APU rate (full 1.79 MHz CPU rate) */
            for (int tt = 0; tt < 2; tt++) {
                if (sys->tri.timer_val == 0) {
                    sys->tri.timer_val = sys->tri.timer_period;
                    if (sys->tri.length_cnt > 0 && sys->tri.linear_cnt > 0 && sys->tri.timer_period >= 2) {
                        sys->tri.seq_pos = (sys->tri.seq_pos + 1u) & 31u;
                    }
                } else {
                    sys->tri.timer_val--;
                }
            }
            /* Noise LFSR */
            uint16_t np = sys->noise.timer_period ? (sys->noise.timer_period >> 1) : 2;
            if (sys->noise.timer_val == 0) {
                sys->noise.timer_val = np;
                uint8_t tap = (sys->noise.regs[2] & 0x80u) ? 6 : 1;
                uint16_t fb = (sys->noise.lfsr & 1u) ^ ((sys->noise.lfsr >> tap) & 1u);
                sys->noise.lfsr = (uint16_t)((sys->noise.lfsr >> 1) | (fb << 14));
            } else {
                sys->noise.timer_val--;
            }
        }

        /* Mix 2A03 Channels (zero-centered so idle output is exact 0 with zero DC offset!) */
        int32_t p_out[2] = {0, 0};
        for (int i = 0; i < 2; i++) {
            jes_apu_pulse_t *p = &sys->pulse[i];
            if (p->length_cnt > 0 && p->timer_period >= 8 && p->timer_period <= 0x7FFu) {
                uint8_t duty = p->regs[0] >> 6;
                int32_t v = (p->regs[0] & 0x10u) ? (p->regs[0] & 0x0Fu) : p->env_vol;
                p_out[i] = k_pulse_duty[duty][p->duty_pos] ? v : -v;
            }
        }
        int32_t tri_out = 0;
        if (sys->tri.length_cnt > 0 && sys->tri.linear_cnt > 0 && sys->tri.timer_period >= 2) {
            tri_out = (int32_t)k_tri_seq[sys->tri.seq_pos] - 8;
        }
        int32_t noise_out = 0;
        if (sys->noise.length_cnt > 0) {
            int32_t nv = (sys->noise.regs[0] & 0x10u) ? (sys->noise.regs[0] & 0x0Fu) : sys->noise.env_vol;
            noise_out = ((sys->noise.lfsr & 1u) == 0) ? nv : -nv;
        }
        int32_t dmc_out = sys->dmc.enabled ? ((int32_t)sys->dmc.output_level - 64) : 0;
        int32_t nes_mono = (p_out[0] + p_out[1]) * 180 + tri_out * 240 + noise_out * 110 + dmc_out * 50;

        /* Mix JES Native 6-Channel Stereo Wavetable / PCM Synth */
        int32_t left = nes_mono;
        int32_t right = nes_mono;

        if (sys->native_unlocked && (sys->sys_ctrl & JES_SYS_JAPU_EN)) {
            for (int c = 0; c < 6; c++) {
                jes_japu_chan_t *jc = &sys->japu_ch[c];
                if (!jc->playing) continue;

                uint16_t inc = (uint16_t)jc->regs[0] | ((uint16_t)jc->regs[1] << 8);
                uint8_t vol_l = jc->regs[2] >> 4;
                uint8_t vol_r = jc->regs[2] & 0x0Fu;
                uint8_t ctrl  = jc->regs[3];
                bool loop_en  = (ctrl & 0x40u) != 0;
                bool pcm_mode = (ctrl & 0x20u) != 0;
                uint8_t wsel  = ctrl & 0x0Fu;

                int32_t samp = 0;
                if (!pcm_mode) {
                    /* Linearly interpolated 32-step wavetable oscillator (zero stair-step aliasing!) */
                    uint8_t step = (uint8_t)((jc->phase_acc >> 11) & 31u);
                    uint8_t next = (uint8_t)((step + 1u) & 31u);
                    int32_t frac = (int32_t)(jc->phase_acc & 0x7FFu);
                    int32_t s0 = 0, s1 = 0;
                    if (wsel < 8) {
                        s0 = k_japu_presets[wsel][step];
                        s1 = k_japu_presets[wsel][next];
                    } else if (wsel < 12) {
                        s0 = sys->japu_wavetables[wsel - 8][step];
                        s1 = sys->japu_wavetables[wsel - 8][next];
                    }
                    samp = s0 + (((s1 - s0) * frac) >> 11);
                    jc->phase_acc = (jc->phase_acc + inc) & 0xFFFFu;
                } else {
                    /* Direct 8-bit signed PCM streaming from PRG bank */
                    uint32_t len_bytes = ((uint32_t)jc->regs[7] + 1u) * 64u;
                    uint32_t idx = jc->phase_acc >> 12;
                    if (idx >= len_bytes) {
                        if (loop_en) {
                            jc->phase_acc = 0;
                            idx = 0;
                        } else {
                            jc->playing = false;
                            jc->regs[3] &= ~0x80u;
                            continue;
                        }
                    }
                    uint32_t b = clamp_bank(jc->regs[6], sys->prg_rom_size, 8192u);
                    uint32_t off = (((uint16_t)jc->regs[4] | ((uint16_t)jc->regs[5] << 8)) & 0x1FFFu) + idx;
                    samp = (int8_t)sys->prg_rom[(b * 8192u + off) % sys->prg_rom_size];
                    jc->phase_acc += inc;
                }

                left  += samp * (int32_t)vol_l * 2;
                right += samp * (int32_t)vol_r * 2;
            }
        }

        jes_audio_filter_stereo(sys, left, right, &stereo_lr_out[s * 2 + 0], &stereo_lr_out[s * 2 + 1]);
    }
}
