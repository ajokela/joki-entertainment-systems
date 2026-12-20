/*
 * PRISM BREAKER 512 — Native Z84C00 (4.00 MHz) 9-Bit Arcade Brick-Breaker
 * Joki Entertainment System (Model JES-01)
 *
 * Features:
 *   - 512-color $0RGB beveled jewel & metallic bricks across 7 distinct color ramps
 *   - Smooth 8.8 fixed-point ball physics with aiming angle control off the curved paddle
 *   - Up to 4 simultaneous glowing energy balls (M Multi-Ball capsule!)
 *   - Twin paddle laser cannons (L), Expand paddle (E), Slow-Mo + Bonus (S)
 *   - Drifting neon alien saucers & 8 handcrafted 9-bit stages
 *   - Upbeat synthwave arpeggio BGM + pitch-rising combo brick chimes + noise SFX
 */

#include "jes_z80.h"
#include "art_palettes.h"

#define MAP_BG0 0x8000u
#define MAP_BG1 0xA000u

/* Playfield interior: X = 16..239 (14 brick cols x 16px = 224px), Y = 24..239 */
#define WALL_L    16
#define WALL_R    240
#define WALL_T    24
#define PADDLE_Y  216

#define BRICK_COLS 14
#define BRICK_ROWS 11
#define BRICK_X0   2   /* tile X of col 0 (16 px) */
#define BRICK_Y0   5   /* tile Y of row 0 (40 px) */

/* States */
#define ST_TITLE     0
#define ST_SERVE     1
#define ST_PLAY      2
#define ST_STAGE_CLR 3
#define ST_GAMEOVER  4

/* Brick cell encoding: 0=empty, 1..5=1-hit jewel (Pal 1..5), 6=2-hit silver, 7=1-hit cracked silver */
#define BK_EMPTY  0
#define BK_RUBY   1
#define BK_GOLD   2
#define BK_EMER   3
#define BK_CYAN   4
#define BK_VIOL   5
#define BK_ARMOR2 6
#define BK_ARMOR1 7

/* Sprite tiles (JPU_SPR_BANK_HI = 1) */
#define SPR_PAD_L    0x00u
#define SPR_PAD_M    0x01u
#define SPR_PAD_R    0x02u
#define SPR_PAD_LL   0x03u
#define SPR_PAD_LR   0x04u
#define SPR_BALL     0x05u
#define SPR_LASER    0x06u
#define SPR_SPARK    0x07u
#define SPR_CAP_M    0x20u
#define SPR_CAP_L    0x22u
#define SPR_CAP_E    0x24u
#define SPR_CAP_S    0x26u
#define SPR_SAUCER   0x28u

#define MAX_BALLS    4
#define MAX_LASERS   8
#define MAX_CAPS     4
#define MAX_SPARKS   6

typedef struct {
    uint8_t active;
    int16_t x, y;   /* 8.8 fixed point */
    int16_t vx, vy; /* 8.8 fixed point */
} ball_t;

typedef struct {
    uint8_t active;
    uint8_t x, y;
} laser_t;

typedef struct {
    uint8_t active;
    uint8_t kind;   /* 0=M, 1=L, 2=E, 3=S */
    uint8_t x, y;
} cap_t;

typedef struct {
    uint8_t active;
    uint8_t x, y;
    uint8_t timer;
} spark_t;

static uint8_t  g_bricks[BRICK_ROWS * BRICK_COLS];
static uint8_t  g_bricks_left;

static uint8_t  g_state;
static uint8_t  g_frame;
static uint8_t  g_prev_pad;
static uint8_t  g_state_timer;
static uint16_t g_score;
static uint16_t g_hiscore;
static uint8_t  g_stage;
static uint8_t  g_lives;
static uint8_t  g_combo;

/* Paddle */
static uint8_t  g_px;          /* left pixel X */
static uint8_t  g_pw;          /* width: 32 (normal) or 48 (expanded) */
static uint8_t  g_laser_en;
static uint8_t  g_laser_cd;

/* Alien Saucer */
static uint8_t  g_saucer_on;
static uint8_t  g_saucer_x, g_saucer_y;
static int8_t   g_saucer_vx;

static ball_t   g_balls[MAX_BALLS];
static laser_t  g_lasers[MAX_LASERS];
static cap_t    g_caps[MAX_CAPS];
static spark_t  g_sparks[MAX_SPARKS];

/* Audio */
static uint8_t  g_bgm_step;
static uint8_t  g_bgm_div;
static uint8_t  g_sfx_t;

/* Synthwave pentatonic arpeggio + bass */
static const uint8_t SYNTH_ARP[16] = {
    25, 29, 32, 36,  32, 29, 25, 29,  27, 30, 34, 36,  34, 30, 27, 30
};
static const uint8_t SYNTH_BASS[16] = {
    13, 0, 13, 0,  18, 0, 18, 0,  15, 0, 15, 0,  20, 0, 18, 0
};
static const uint8_t COMBO_NOTES[8] = { 25, 27, 29, 32, 34, 36, 36, 36 };

/* --- Audio --- */

static void sfx_bounce_paddle(void) {
    jes_japu_play(4, JES_NOTES[20], 0x99u, 0);
    g_sfx_t = 5;
}

static void sfx_bounce_wall(void) {
    jes_japu_play(4, JES_NOTES[16], 0x66u, 2);
    g_sfx_t = 3;
}

static void sfx_brick_hit(uint8_t armored) {
    uint8_t n = armored ? 22u : COMBO_NOTES[g_combo & 7u];
    jes_japu_play(4, JES_NOTES[n], 0xABu, armored ? 3 : 0);
    g_sfx_t = 7;
    if (g_combo < 7) g_combo++;
}

static void sfx_laser(void) {
    jes_japu_play(5, 1120u, 0x78u, 1);
    g_sfx_t = 4;
}

static void sfx_capsule(void) {
    jes_japu_play(5, JES_NOTES[34], 0xCCu, 0);
    g_sfx_t = 12;
}

static void sfx_lose(void) {
    jes_noise_sfx(13u, 12u, 20u);
    jes_japu_play(4, 150u, 0xCCu, 3);
    g_sfx_t = 16;
}

static void update_audio(void) {
    if (g_sfx_t > 0) {
        g_sfx_t--;
        if (g_sfx_t == 0) {
            jes_japu_stop(4);
            jes_japu_stop(5);
        }
    }
    if (g_state == ST_PLAY || g_state == ST_SERVE) {
        if (++g_bgm_div >= 7) {
            g_bgm_div = 0;
            uint8_t s = g_bgm_step & 15u;
            uint8_t n0 = SYNTH_ARP[s];
            uint8_t n1 = SYNTH_BASS[s];
            if (n0) jes_japu_play(0, JES_NOTES[n0], 0x56u, 0); else jes_japu_stop(0);
            if (n1) jes_japu_play(1, JES_NOTES[n1], 0x76u, 2); else jes_japu_stop(1);
            g_bgm_step++;
        }
    } else {
        jes_japu_stop(0);
        jes_japu_stop(1);
    }
}

/* --- Arena & Brick Rendering --- */

static void draw_brick_cell(uint8_t col, uint8_t row, uint8_t b) {
    uint8_t tx = (uint8_t)(BRICK_X0 + (col << 1));
    uint8_t ty = (uint8_t)(BRICK_Y0 + row);
    if (b == BK_EMPTY) {
        jes_bg_set_tile(MAP_BG1, tx,     ty, 64u, BG_PAL(0));
        jes_bg_set_tile(MAP_BG1, tx + 1, ty, 64u, BG_PAL(0));
    } else if (b == BK_ARMOR2 || b == BK_ARMOR1) {
        uint8_t t = (b == BK_ARMOR2) ? 68u : 70u;
        jes_bg_set_tile(MAP_BG1, tx,     ty, t,     BG_PAL(6));
        jes_bg_set_tile(MAP_BG1, tx + 1, ty, t + 1, BG_PAL(6));
    } else {
        uint8_t p = BG_PAL(b);
        jes_bg_set_tile(MAP_BG1, tx,     ty, 68u, p);
        jes_bg_set_tile(MAP_BG1, tx + 1, ty, 69u, p);
    }
}

static void build_arena_chrome(void) {
    jes_bg_clear(MAP_BG1, 64u, BG_PAL(0));
    jes_bg_clear(MAP_BG0, 0u,  BG_PAL(0));

    /* Top HUD dark header rows 0..1 */
    for (uint8_t x = 0; x < 32; x++) {
        jes_bg_set_tile(MAP_BG0, x, 0, 72u, (uint8_t)(BG_PAL(0) | BG_HI_PRIO));
        jes_bg_set_tile(MAP_BG0, x, 1, 72u, (uint8_t)(BG_PAL(0) | BG_HI_PRIO));
    }

    /* Brushed Chrome Arena Border (cols 1 and 30, row 2) */
    jes_bg_set_tile(MAP_BG1, 1,  2, 67u, BG_PAL(0));
    jes_bg_set_tile(MAP_BG1, 30, 2, 67u, BG_PAL(0));
    for (uint8_t x = 2; x <= 29; x++) {
        jes_bg_set_tile(MAP_BG1, x, 2, 66u, BG_PAL(0));
    }
    for (uint8_t y = 3; y < 30; y++) {
        jes_bg_set_tile(MAP_BG1, 1,  y, 65u, BG_PAL(0));
        jes_bg_set_tile(MAP_BG1, 30, y, 65u, BG_PAL(0));
    }

    uint8_t gold = (uint8_t)(BG_PAL(7) | BG_HI_PRIO);
    jes_bg_print(MAP_BG0, 1,  0, "1UP",      gold);
    jes_bg_print(MAP_BG0, 11, 0, "HI-SCORE", gold);
    jes_bg_print(MAP_BG0, 22, 0, "STG",      gold);
    jes_bg_print(MAP_BG0, 27, 0, "BALL",     gold);
}

static void update_hud(void) {
    uint8_t a = (uint8_t)(BG_PAL(0) | BG_HI_PRIO);
    if (g_score > g_hiscore) g_hiscore = g_score;
    jes_bg_print_u16(MAP_BG0, 1,  1, g_score,   5, a);
    jes_bg_print_u16(MAP_BG0, 12, 1, g_hiscore, 5, a);
    jes_bg_print_u16(MAP_BG0, 23, 1, g_stage,   2, a);
    jes_bg_print_u16(MAP_BG0, 28, 1, g_lives,   1, a);
}

static void clear_center_overlay(void) {
    for (uint8_t y = 6; y < 26; y++) {
        for (uint8_t x = 2; x < 30; x++) {
            jes_bg_set_tile(MAP_BG0, x, y, 0u, BG_PAL(0));
        }
    }
}

static void load_stage(uint8_t stg) {
    g_stage = stg;
    g_bricks_left = 0;
    uint8_t pat = (uint8_t)((stg - 1u) & 7u);

    for (uint8_t r = 0; r < BRICK_ROWS; r++) {
        for (uint8_t c = 0; c < BRICK_COLS; c++) {
            uint8_t b = BK_EMPTY;
            if (pat == 0) {
                /* Stage 1: Classic Rainbow Wall + Silver Base */
                if (r < 6) b = (r == 5) ? BK_ARMOR2 : (uint8_t)(1u + (r % 5u));
            } else if (pat == 1) {
                /* Stage 2: Twin Prism Towers */
                if (r < 8 && (c < 5 || c >= 9)) b = (r == 7) ? BK_ARMOR2 : (uint8_t)(1u + ((r + c) % 5u));
                else if (r >= 2 && r <= 4 && c >= 6 && c <= 7) b = BK_GOLD;
            } else if (pat == 2) {
                /* Stage 3: Diamond Prism */
                int8_t dc = (int8_t)(c < 7 ? (6 - c) : (c - 7));
                int8_t dr = (int8_t)(r < 5 ? (5 - r) : (r - 5));
                if (dc + dr <= 5) b = (dc + dr == 5) ? BK_ARMOR2 : (uint8_t)(1u + ((dc + dr) % 5u));
            } else if (pat == 3) {
                /* Stage 4: Checkerboard Cascade */
                if (r < 8 && (((r + c) & 1u) == 0u)) b = (r == 7) ? BK_ARMOR2 : (uint8_t)(1u + (c % 5u));
            } else if (pat == 4) {
                /* Stage 5: Fortress Arch */
                if (r < 8) {
                    if (r < 2 || c < 2 || c >= 12) b = (r == 7) ? BK_ARMOR2 : BK_RUBY;
                    else if (r < 6 && c >= 4 && c <= 9) b = (uint8_t)(2u + (r % 4u));
                }
            } else if (pat == 5) {
                /* Stage 6: Space Invader Silhouette */
                static const uint16_t INV[7] = {
                    0x0420, 0x0240, 0x07E0, 0x0DB0, 0x1FF8, 0x17E8, 0x1428
                };
                if (r < 7 && ((INV[r] >> (13 - c)) & 1u)) {
                    b = (r == 3) ? BK_ARMOR2 : (uint8_t)(1u + (r % 5u));
                }
            } else if (pat == 6) {
                /* Stage 7: Diagonal Spectrum Waves */
                if (r < 8 && ((r + c) % 3u != 0u)) b = (uint8_t)(1u + ((r + c) % 5u));
                if (r == 8 && (c & 1u)) b = BK_ARMOR2;
            } else {
                /* Stage 8: Armored Citadel */
                if (r < 9) {
                    if (r == 0 || r == 8) b = BK_ARMOR2;
                    else if (c == 0 || c == 13) b = BK_ARMOR2;
                    else b = (uint8_t)(1u + ((r + c) % 5u));
                }
            }
            g_bricks[(uint16_t)r * BRICK_COLS + c] = b;
            draw_brick_cell(c, r, b);
            if (b != BK_EMPTY) g_bricks_left++;
        }
    }

    for (uint8_t i = 0; i < MAX_BALLS;  i++) g_balls[i].active = 0;
    for (uint8_t i = 0; i < MAX_LASERS; i++) g_lasers[i].active = 0;
    for (uint8_t i = 0; i < MAX_CAPS;   i++) g_caps[i].active = 0;
    for (uint8_t i = 0; i < MAX_SPARKS; i++) g_sparks[i].active = 0;

    g_px = 112;
    g_pw = 32;
    g_laser_en = 0;
    g_combo = 0;
    g_saucer_on = 1;
    g_saucer_x = 40;
    g_saucer_y = 26;
    g_saucer_vx = 1;

    /* Ready ball perched on paddle */
    g_balls[0].active = 1;
    g_balls[0].x = (int16_t)((g_px + 13) << 8);
    g_balls[0].y = (int16_t)((PADDLE_Y - 7) << 8);
    g_balls[0].vx = 0x0160;
    g_balls[0].vy = -0x0220;

    clear_center_overlay();
    g_state = ST_SERVE;
    g_state_timer = 50;
    jes_bg_print(MAP_BG0, 10, 17, "STAGE", (uint8_t)(BG_PAL(7) | BG_HI_PRIO));
    jes_bg_print_u16(MAP_BG0, 16, 17, g_stage, 2, (uint8_t)(BG_PAL(7) | BG_HI_PRIO));
    jes_bg_print(MAP_BG0, 9,  19, "PRESS A TO LAUNCH", (uint8_t)(BG_PAL(0) | BG_HI_PRIO));
    update_hud();
}

static void start_new_game(void) {
    g_score = 0;
    g_lives = 3;
    load_stage(1);
}

static void draw_title(void) {
    load_stage(1);
    g_state = ST_TITLE;
    clear_center_overlay();
    uint8_t gold = (uint8_t)(BG_PAL(7) | BG_HI_PRIO);
    uint8_t wht  = (uint8_t)(BG_PAL(0) | BG_HI_PRIO);
    jes_bg_print(MAP_BG0, 7,  14, "PRISM BREAKER 512", gold);
    jes_bg_print(MAP_BG0, 6,  16, "Z80 4MHZ 9-BIT ARCADE", wht);
    jes_bg_print(MAP_BG0, 4,  19, "M:MULTI L:LASER E:WIDE", wht);
    jes_bg_print(MAP_BG0, 8,  22, "PRESS START OR A", gold);
}

static void spawn_spark(uint8_t x, uint8_t y) {
    for (uint8_t i = 0; i < MAX_SPARKS; i++) {
        if (!g_sparks[i].active) {
            g_sparks[i].active = 1;
            g_sparks[i].x = x;
            g_sparks[i].y = y;
            g_sparks[i].timer = 10;
            return;
        }
    }
}

static void maybe_drop_capsule(uint8_t x, uint8_t y) {
    if ((jes_rand() & 7u) > 1u) return; /* ~25% drop chance */
    for (uint8_t i = 0; i < MAX_CAPS; i++) {
        if (!g_caps[i].active) {
            g_caps[i].active = 1;
            g_caps[i].kind = jes_rand() & 3u;
            g_caps[i].x = x;
            g_caps[i].y = y;
            return;
        }
    }
}

static void hit_brick(uint8_t col, uint8_t row) {
    uint16_t idx = (uint16_t)row * BRICK_COLS + col;
    uint8_t b = g_bricks[idx];
    if (b == BK_EMPTY) return;

    uint8_t bx = (uint8_t)(16u + (col << 4));
    uint8_t by = (uint8_t)(40u + (row << 3));
    spawn_spark(bx + 4, by);

    if (b == BK_ARMOR2) {
        g_bricks[idx] = BK_ARMOR1;
        draw_brick_cell(col, row, BK_ARMOR1);
        g_score += 25;
        sfx_brick_hit(1);
    } else {
        g_bricks[idx] = BK_EMPTY;
        draw_brick_cell(col, row, BK_EMPTY);
        if (g_bricks_left > 0) g_bricks_left--;
        g_score += (uint16_t)(50u + ((uint16_t)g_combo * 10u));
        sfx_brick_hit(0);
        maybe_drop_capsule(bx, by);
    }
    update_hud();
}

static void apply_capsule(uint8_t kind) {
    sfx_capsule();
    g_score += 250;
    if (kind == 0) {
        /* Multi-ball: spawn up to 2 extra balls from active ball! */
        uint8_t src = 0;
        for (uint8_t i = 0; i < MAX_BALLS; i++) { if (g_balls[i].active) { src = i; break; } }
        int16_t sx = g_balls[src].x, sy = g_balls[src].y;
        uint8_t added = 0;
        for (uint8_t i = 0; i < MAX_BALLS && added < 2; i++) {
            if (!g_balls[i].active) {
                g_balls[i].active = 1;
                g_balls[i].x = sx;
                g_balls[i].y = sy;
                g_balls[i].vx = (added == 0) ? -0x01C0 : 0x01C0;
                g_balls[i].vy = -0x0210;
                added++;
            }
        }
    } else if (kind == 1) {
        g_laser_en = 1;
    } else if (kind == 2) {
        g_pw = 48;
        if (g_px + g_pw > WALL_R) g_px = (uint8_t)(WALL_R - g_pw);
    } else {
        /* Slow all balls gently + bonus points */
        g_score += 250;
        for (uint8_t i = 0; i < MAX_BALLS; i++) {
            if (g_balls[i].active) {
                if (g_balls[i].vy < -0x01B0) g_balls[i].vy = -0x01B0;
                if (g_balls[i].vy >  0x01B0) g_balls[i].vy =  0x01B0;
            }
        }
    }
    update_hud();
}

static void step_paddle(uint8_t pad, uint8_t pressed) {
    uint8_t spd = (pad & BTN_B) ? 5u : 3u;
    if (pad & BTN_LEFT) {
        if (g_px > WALL_L + spd) g_px -= spd;
        else g_px = WALL_L;
    }
    if (pad & BTN_RIGHT) {
        if (g_px + g_pw + spd <= WALL_R) g_px += spd;
        else g_px = (uint8_t)(WALL_R - g_pw);
    }

    if (g_laser_cd > 0) g_laser_cd--;
    if (g_state == ST_PLAY && g_laser_en && ((pressed & BTN_A) || (pad & BTN_A)) && g_laser_cd == 0) {
        g_laser_cd = 14;
        uint8_t spawned = 0;
        for (uint8_t i = 0; i < MAX_LASERS && spawned < 2; i++) {
            if (!g_lasers[i].active) {
                g_lasers[i].active = 1;
                g_lasers[i].x = (spawned == 0) ? (uint8_t)(g_px + 2) : (uint8_t)(g_px + g_pw - 8);
                g_lasers[i].y = PADDLE_Y - 6;
                spawned++;
            }
        }
        sfx_laser();
    }
}

static void step_play(uint8_t pad, uint8_t pressed) {
    step_paddle(pad, pressed);

    /* Drifting Alien Saucer */
    if (g_saucer_on) {
        int16_t sx = (int16_t)g_saucer_x + g_saucer_vx;
        if (sx <= WALL_L + 4)  { sx = WALL_L + 4;  g_saucer_vx =  1; }
        if (sx >= WALL_R - 20) { sx = WALL_R - 20; g_saucer_vx = -1; }
        g_saucer_x = (uint8_t)sx;
    }

    /* Update Twin Lasers */
    for (uint8_t i = 0; i < MAX_LASERS; i++) {
        if (!g_lasers[i].active) continue;
        if (g_lasers[i].y < WALL_T + 5) {
            g_lasers[i].active = 0;
            continue;
        }
        g_lasers[i].y -= 5;
        uint8_t lx = g_lasers[i].x + 3;
        uint8_t ly = g_lasers[i].y;

        if (g_saucer_on && lx >= g_saucer_x && lx <= g_saucer_x + 15 &&
            ly >= g_saucer_y && ly <= g_saucer_y + 12) {
            g_lasers[i].active = 0;
            g_saucer_on = 0;
            spawn_spark(g_saucer_x + 4, g_saucer_y + 2);
            g_score += 300;
            sfx_capsule();
            update_hud();
            continue;
        }

        if (ly >= 40 && ly < 40 + BRICK_ROWS * 8 && lx >= WALL_L && lx < WALL_R) {
            uint8_t col = (uint8_t)((lx - WALL_L) >> 4);
            uint8_t row = (uint8_t)((ly - 40) >> 3);
            if (g_bricks[(uint16_t)row * BRICK_COLS + col] != BK_EMPTY) {
                g_lasers[i].active = 0;
                hit_brick(col, row);
            }
        }
    }

    /* Update Falling Capsules */
    for (uint8_t i = 0; i < MAX_CAPS; i++) {
        if (!g_caps[i].active) continue;
        if (g_frame & 1u) g_caps[i].y++;
        if (g_caps[i].y > 232) {
            g_caps[i].active = 0;
        } else if (g_caps[i].y + 12 >= PADDLE_Y && g_caps[i].y <= PADDLE_Y + 8 &&
                   g_caps[i].x + 14 >= g_px && g_caps[i].x <= g_px + g_pw) {
            uint8_t k = g_caps[i].kind;
            g_caps[i].active = 0;
            apply_capsule(k);
        }
    }

    /* Update Energy Balls */
    uint8_t alive_balls = 0;
    for (uint8_t i = 0; i < MAX_BALLS; i++) {
        if (!g_balls[i].active) continue;

        int16_t nx = g_balls[i].x + g_balls[i].vx;
        int16_t ny = g_balls[i].y + g_balls[i].vy;
        uint8_t px = (uint8_t)(nx >> 8);
        uint8_t py = (uint8_t)(ny >> 8);

        /* Wall bounces */
        if (px <= WALL_L) {
            nx = (int16_t)(WALL_L << 8);
            if (g_balls[i].vx < 0) g_balls[i].vx = -g_balls[i].vx;
            sfx_bounce_wall();
        } else if (px >= WALL_R - 6) {
            nx = (int16_t)((WALL_R - 6) << 8);
            if (g_balls[i].vx > 0) g_balls[i].vx = -g_balls[i].vx;
            sfx_bounce_wall();
        }
        if (py <= WALL_T) {
            ny = (int16_t)(WALL_T << 8);
            if (g_balls[i].vy < 0) g_balls[i].vy = -g_balls[i].vy;
            sfx_bounce_wall();
        }

        /* Bottom drain */
        if (py >= 234) {
            g_balls[i].active = 0;
            continue;
        }

        /* Curved Paddle Bounce with Aimed Angle Control */
        if (g_balls[i].vy > 0 && py + 6 >= PADDLE_Y && py <= PADDLE_Y + 8 &&
            px + 6 >= g_px && px <= g_px + g_pw) {
            ny = (int16_t)((PADDLE_Y - 6) << 8);
            int16_t rel = (int16_t)(px + 3) - (int16_t)(g_px + (g_pw >> 1));
            g_balls[i].vx = (int16_t)(rel * 22);
            if (g_balls[i].vx >  0x02A0) g_balls[i].vx =  0x02A0;
            if (g_balls[i].vx < -0x02A0) g_balls[i].vx = -0x02A0;
            if (g_balls[i].vx > -0x0050 && g_balls[i].vx < 0x0050) {
                g_balls[i].vx = (rel >= 0) ? 0x00B0 : -0x00B0;
            }
            g_balls[i].vy = -0x0230;
            g_combo = 0;
            sfx_bounce_paddle();
        }

        /* Saucer bounce */
        if (g_saucer_on && px + 6 >= g_saucer_x && px <= g_saucer_x + 15 &&
            py + 6 >= g_saucer_y && py <= g_saucer_y + 12) {
            g_saucer_on = 0;
            g_balls[i].vy = -g_balls[i].vy;
            spawn_spark(g_saucer_x + 4, g_saucer_y + 2);
            g_score += 300;
            sfx_capsule();
            update_hud();
        }

        /* Brick Collision */
        uint8_t cx_px = (uint8_t)(px + 3);
        uint8_t cy_px = (uint8_t)(py + 3);
        if (cy_px >= 40 && cy_px < 40 + BRICK_ROWS * 8 && cx_px >= WALL_L && cx_px < WALL_R) {
            uint8_t col = (uint8_t)((cx_px - WALL_L) >> 4);
            uint8_t row = (uint8_t)((cy_px - 40) >> 3);
            if (g_bricks[(uint16_t)row * BRICK_COLS + col] != BK_EMPTY) {
                /* Reflect vertically unless clearly hitting left/right brick side */
                uint8_t prev_row = (uint8_t)((((uint8_t)(g_balls[i].y >> 8) + 3) - 40) >> 3);
                if (prev_row == row) g_balls[i].vx = -g_balls[i].vx;
                else                 g_balls[i].vy = -g_balls[i].vy;
                hit_brick(col, row);
            }
        }

        g_balls[i].x = nx;
        g_balls[i].y = ny;
        alive_balls++;
    }

    /* Update sparkles */
    for (uint8_t i = 0; i < MAX_SPARKS; i++) {
        if (g_sparks[i].active && --g_sparks[i].timer == 0) g_sparks[i].active = 0;
    }

    /* Stage clear! */
    if (g_bricks_left == 0) {
        g_score += 500;
        update_hud();
        g_state = ST_STAGE_CLR;
        g_state_timer = 100;
        jes_bg_print(MAP_BG0, 10, 16, "STAGE CLEAR!", (uint8_t)(BG_PAL(7) | BG_HI_PRIO));
        sfx_capsule();
        return;
    }

    /* All balls drained */
    if (alive_balls == 0) {
        sfx_lose();
        g_laser_en = 0;
        g_pw = 32;
        if (g_lives > 1) {
            g_lives--;
            update_hud();
            g_balls[0].active = 1;
            g_balls[0].x = (int16_t)((g_px + 13) << 8);
            g_balls[0].y = (int16_t)((PADDLE_Y - 7) << 8);
            g_balls[0].vx = 0x0160;
            g_balls[0].vy = -0x0220;
            g_state = ST_SERVE;
            g_state_timer = 40;
            jes_bg_print(MAP_BG0, 11, 18, "READY!", (uint8_t)(BG_PAL(7) | BG_HI_PRIO));
        } else {
            g_lives = 0;
            update_hud();
            g_state = ST_GAMEOVER;
            g_state_timer = 80;
            jes_bg_print(MAP_BG0, 11, 16, "GAME OVER", (uint8_t)(BG_PAL(7) | BG_HI_PRIO));
            jes_bg_print(MAP_BG0, 8,  18, "PRESS START", (uint8_t)(BG_PAL(0) | BG_HI_PRIO));
        }
    }
}

static void render_sprites(void) {
    uint8_t s = 0;

    /* 1. Curved Vaus Paddle (4 or 6 x 8x8 sprites) */
    uint8_t segs = (uint8_t)(g_pw >> 3);
    for (uint8_t k = 0; k < segs; k++) {
        uint8_t t;
        if (k == 0) t = g_laser_en ? SPR_PAD_LL : SPR_PAD_L;
        else if (k == segs - 1) t = g_laser_en ? SPR_PAD_LR : SPR_PAD_R;
        else t = SPR_PAD_M;
        jes_spr_set(s++, (uint8_t)(g_px + (k << 3)), PADDLE_Y, t, SPR_PAL(0));
    }

    /* 2. Energy Balls */
    for (uint8_t i = 0; i < MAX_BALLS; i++) {
        if (!g_balls[i].active) continue;
        jes_spr_set(s++, (uint8_t)(g_balls[i].x >> 8), (uint8_t)(g_balls[i].y >> 8),
                    SPR_BALL, SPR_PAL(1));
    }

    /* 3. Lasers */
    for (uint8_t i = 0; i < MAX_LASERS; i++) {
        if (!g_lasers[i].active) continue;
        jes_spr_set(s++, g_lasers[i].x, g_lasers[i].y, SPR_LASER, SPR_PAL(1));
    }

    /* 4. Capsules */
    for (uint8_t i = 0; i < MAX_CAPS; i++) {
        if (!g_caps[i].active) continue;
        uint8_t t = (uint8_t)(SPR_CAP_M + (g_caps[i].kind << 1));
        uint8_t p = (uint8_t)(2u + g_caps[i].kind);
        jes_spr_set(s++, g_caps[i].x, g_caps[i].y, t, (uint8_t)(SPR_16X16 | SPR_PAL(p)));
    }

    /* 5. Alien Saucer */
    if (g_saucer_on) {
        jes_spr_set(s++, g_saucer_x, g_saucer_y, SPR_SAUCER, (uint8_t)(SPR_16X16 | SPR_PAL(6)));
    }

    /* 6. Sparkles */
    for (uint8_t i = 0; i < MAX_SPARKS; i++) {
        if (!g_sparks[i].active) continue;
        jes_spr_set(s++, g_sparks[i].x, g_sparks[i].y, SPR_SPARK, SPR_PAL(7));
    }

    while (s < 128) jes_spr_hide(s++);
    jes_oam_commit();
}

void main(void) {
    jes_audio_silence_all();
    jes_dma_palette(PRISM_PALETTES);
    build_arena_chrome();

    P_JPU_CTRL = (uint8_t)(JPU_BG0_EN | JPU_BG1_EN | JPU_SPR_EN | JPU_SPR_BANK_HI);
    jes_bg0_scroll(0, 0);
    jes_bg1_scroll(0, 0);

    g_hiscore = 1000;
    g_score = 0;
    g_lives = 3;
    draw_title();

    for (;;) {
        jes_wait_vblank();
        g_frame++;

        uint8_t pad = P_PAD0_LO;
        uint8_t pressed = (uint8_t)(pad & (uint8_t)(~g_prev_pad));
        g_prev_pad = pad;

        if (g_state == ST_TITLE) {
            if (pressed & (BTN_START | BTN_A)) {
                jes_rng_state ^= g_frame;
                start_new_game();
            }
        } else if (g_state == ST_SERVE) {
            step_paddle(pad, pressed);
            g_balls[0].x = (int16_t)((g_px + (g_pw >> 1) - 3) << 8);
            g_balls[0].y = (int16_t)((PADDLE_Y - 7) << 8);
            if (g_state_timer > 0) g_state_timer--;
            if ((pressed & (BTN_A | BTN_START)) || g_state_timer == 0) {
                clear_center_overlay();
                g_state = ST_PLAY;
                sfx_bounce_paddle();
            }
        } else if (g_state == ST_PLAY) {
            step_play(pad, pressed);
        } else if (g_state == ST_STAGE_CLR) {
            if (--g_state_timer == 0) {
                load_stage((uint8_t)(g_stage + 1u));
            }
        } else if (g_state == ST_GAMEOVER) {
            if (g_state_timer > 0) g_state_timer--;
            if (g_state_timer == 0 && (pressed & (BTN_START | BTN_A))) {
                start_new_game();
            }
        }

        update_audio();
        render_sprites();
    }
}
