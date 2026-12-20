/*
 * IRON CITADEL — Native Z84C00 (4.00 MHz) 9-Bit Armored Tank Battle Arena
 * Joki Entertainment System (Model JES-01)
 *
 * Features:
 *   - 24x24 tile tactical arena + right-hand 8-column Arcade Battle Status Sidebar
 *   - Real live-destructible red brick masonry (BG1 VRAM patched in real time!),
 *     armored steel walls, cobalt rivers (bullets pass over water!), and
 *     high-priority BG0 emerald forest canopy that tanks drive UNDERNEATH!
 *   - Defend your Golden Eagle HQ against 16-tank waves across 6 handcrafted stages
 *   - 4 Enemy Tank classes (Scout, Fast Recon, 3-HP Heavy Armor, Red Command Dropper)
 *   - Power-ups (Rapid Twin Cannon, Steel HQ Fortification, Enemy Freeze, Screen Bomb)
 *   - Stereo JAPU battle march + 2A03 LFSR noise cannon & tank-explosion audio
 */

#include "jes_z80.h"
#include "art_palettes.h"

#define MAP_BG0 0x8000u
#define MAP_BG1 0xA000u

/* Arena occupies tile cols 1..24 (24 tiles = 192 px), rows 3..26 (24 tiles = 192 px) */
#define ARENA_X0  1
#define ARENA_Y0  3
#define ARENA_W   24
#define ARENA_H   24

/* Tile cell types in RAM map[24*24] */
#define CELL_EMPTY  0
#define CELL_BRICK  1
#define CELL_STEEL  2
#define CELL_WATER  3
#define CELL_FOREST 4
#define CELL_HQ     5
#define CELL_HQ_DED 6

/* Directions */
#define DIR_UP    0
#define DIR_RIGHT 1
#define DIR_DOWN  2
#define DIR_LEFT  3

/* States */
#define ST_TITLE     0
#define ST_INTRO     1
#define ST_PLAY      2
#define ST_STAGE_CLR 3
#define ST_GAMEOVER  4

/* Enemy classes */
#define T_SCOUT  0
#define T_FAST   1
#define T_HEAVY  2
#define T_RED    3

/* Power-up kinds */
#define PU_RAPID  0
#define PU_STEEL  1
#define PU_FREEZE 2
#define PU_BOMB   3

/* Sprite indices */
#define SPR_TANK_U0 0x00u
#define SPR_TANK_U1 0x02u
#define SPR_TANK_R0 0x04u
#define SPR_TANK_R1 0x06u
#define SPR_EXP0    0x20u
#define SPR_EXP1    0x22u
#define SPR_EXP2    0x24u
#define SPR_POWERUP 0x26u
#define SPR_SHELL   0x40u

#define MAX_ENEMIES 5
#define MAX_SHELLS  10
#define MAX_EXPS    8

typedef struct {
    uint8_t active;
    uint8_t kind;
    uint8_t x, y;      /* arena-local pixel coords (0..176) */
    uint8_t dir;
    uint8_t hp;
    uint8_t anim;
    uint8_t turn_cd;
    uint8_t fire_cd;
    uint8_t flash;
} etank_t;

typedef struct {
    uint8_t active;
    uint8_t from_player;
    uint8_t x, y;      /* arena-local pixel coords */
    uint8_t dir;
} shell_t;

typedef struct {
    uint8_t active;
    uint8_t x, y;      /* screen pixel coords */
    uint8_t timer;
} exp_t;

/* 24x24 arena grid (576 bytes in Z80 fast RAM) */
static uint8_t g_grid[ARENA_W * ARENA_H];

static uint8_t  g_state;
static uint8_t  g_frame;
static uint8_t  g_prev_pad;
static uint8_t  g_state_timer;
static uint16_t g_score;
static uint16_t g_hiscore;
static uint8_t  g_stage;
static uint8_t  g_lives;
static uint8_t  g_rem_spawn;
static uint8_t  g_spawn_cd;
static uint8_t  g_spawn_slot;
static uint8_t  g_freeze_timer;
static uint8_t  g_fortify_timer;
static uint8_t  g_hq_dead;

/* Player tank */
static uint8_t  g_px, g_py;
static uint8_t  g_pdir;
static uint8_t  g_panim;
static uint8_t  g_pfire_cd;
static uint8_t  g_pinvuln;
static uint8_t  g_prapid;

/* Power-up crate */
static uint8_t  g_pu_active;
static uint8_t  g_pu_kind;
static uint8_t  g_pu_x, g_pu_y;
static uint8_t  g_pu_timer;

static etank_t  g_en[MAX_ENEMIES];
static shell_t  g_sh[MAX_SHELLS];
static exp_t    g_ex[MAX_EXPS];

/* Audio */
static uint8_t  g_bgm_step;
static uint8_t  g_bgm_div;
static uint8_t  g_sfx_t;

static const uint8_t MARCH_LEAD[16] = {
    20, 20, 23, 25,  27, 0, 25, 23,  20, 23, 25, 20,  18, 0, 20, 0
};
static const uint8_t MARCH_BASS[16] = {
    8,  0, 15, 0,    8, 0, 15, 0,    13, 0, 15, 0,    10, 0, 15, 0
};

/* --- Audio --- */

static void sfx_cannon(void) {
    jes_noise_sfx(9u, 6u, 5u);
    jes_japu_play(4, 240u, 0x89u, 3);
    g_sfx_t = 5;
}

static void sfx_boom(uint8_t big) {
    jes_noise_sfx(big ? 15u : 11u, big ? 14u : 10u, big ? 26u : 12u);
    jes_japu_play(4, big ? 110u : 180u, big ? 0xDDu : 0xAAu, 3);
    g_sfx_t = big ? 16 : 8;
}

static void sfx_pickup(void) {
    jes_japu_play(5, 900u, 0xBBu, 0);
    g_sfx_t = 12;
}

static void update_audio(void) {
    if (g_sfx_t > 0) {
        g_sfx_t--;
        if (g_sfx_t == 0) {
            jes_japu_stop(4);
            jes_japu_stop(5);
        }
    }
    if (g_state == ST_PLAY) {
        if (++g_bgm_div >= 11) {
            g_bgm_div = 0;
            uint8_t s = g_bgm_step & 15u;
            uint8_t n0 = MARCH_LEAD[s];
            uint8_t n1 = MARCH_BASS[s];
            if (n0) jes_japu_play(0, JES_NOTES[n0], 0x65u, 1); else jes_japu_stop(0);
            if (n1) jes_japu_play(1, JES_NOTES[n1], 0x67u, 2); else jes_japu_stop(1);
            g_bgm_step++;
        }
    } else {
        jes_japu_stop(0);
        jes_japu_stop(1);
    }
}

/* --- Grid & Live VRAM Patching --- */

static inline uint8_t cell_get(uint8_t cx, uint8_t cy) {
    if (cx >= ARENA_W || cy >= ARENA_H) return CELL_STEEL;
    return g_grid[(uint16_t)cy * ARENA_W + cx];
}

static void cell_set(uint8_t cx, uint8_t cy, uint8_t val) {
    if (cx >= ARENA_W || cy >= ARENA_H) return;
    g_grid[(uint16_t)cy * ARENA_W + cx] = val;
    uint8_t tx = (uint8_t)(ARENA_X0 + cx);
    uint8_t ty = (uint8_t)(ARENA_Y0 + cy);

    /* Forest canopy lives on BG0 with BG_HI_PRIO so tanks hide underneath! */
    if (val == CELL_FOREST) {
        jes_bg_set_tile(MAP_BG1, tx, ty, 64u, BG_PAL(0));
        jes_bg_set_tile(MAP_BG0, tx, ty, 69u, (uint8_t)(BG_PAL(2) | BG_HI_PRIO));
        return;
    }

    jes_bg_set_tile(MAP_BG0, tx, ty, 0u, BG_PAL(0));
    if (val == CELL_EMPTY) {
        jes_bg_set_tile(MAP_BG1, tx, ty, 64u, BG_PAL(0));
    } else if (val == CELL_BRICK) {
        jes_bg_set_tile(MAP_BG1, tx, ty, 66u, BG_PAL(1));
    } else if (val == CELL_STEEL) {
        jes_bg_set_tile(MAP_BG1, tx, ty, 67u, BG_PAL(1));
    } else if (val == CELL_WATER) {
        jes_bg_set_tile(MAP_BG1, tx, ty, 68u, BG_PAL(1));
    } else if (val == CELL_HQ_DED) {
        jes_bg_set_tile(MAP_BG1, tx, ty, 74u, BG_PAL(3));
    }
}

static void draw_hq_eagle(uint8_t alive) {
    uint8_t cx = 11, cy = 22;
    for (uint8_t dy = 0; dy < 2; dy++) {
        for (uint8_t dx = 0; dx < 2; dx++) {
            g_grid[(uint16_t)(cy + dy) * ARENA_W + (cx + dx)] = alive ? CELL_HQ : CELL_HQ_DED;
            uint16_t t = alive ? (uint16_t)(70u + dy * 2u + dx) : 74u;
            jes_bg_set_tile(MAP_BG1, (uint8_t)(ARENA_X0 + cx + dx), (uint8_t)(ARENA_Y0 + cy + dy), t, BG_PAL(3));
            jes_bg_set_tile(MAP_BG0, (uint8_t)(ARENA_X0 + cx + dx), (uint8_t)(ARENA_Y0 + cy + dy), 0u, BG_PAL(0));
        }
    }
}

static void fortify_hq(uint8_t cell_type) {
    for (uint8_t x = 10; x <= 13; x++) cell_set(x, 21, cell_type);
    cell_set(10, 22, cell_type); cell_set(13, 22, cell_type);
    cell_set(10, 23, cell_type); cell_set(13, 23, cell_type);
}

static void fill_rect(uint8_t x0, uint8_t y0, uint8_t w, uint8_t h, uint8_t val) {
    for (uint8_t y = y0; y < y0 + h; y++) {
        for (uint8_t x = x0; x < x0 + w; x++) {
            cell_set(x, y, val);
        }
    }
}

static void build_frame_and_sidebar(void) {
    /* Fill entire 32x30 visible BG1 with steel panel tiles */
    jes_bg_clear(MAP_BG1, 65u, BG_PAL(0));
    jes_bg_clear(MAP_BG0, 0u, BG_PAL(0));

    uint8_t gold = (uint8_t)(BG_PAL(3) | BG_HI_PRIO);
    uint8_t wht  = (uint8_t)(BG_PAL(0) | BG_HI_PRIO);
    jes_bg_print(MAP_BG0, 1,  1, "IRON CITADEL", gold);
    jes_bg_print(MAP_BG0, 16, 1, "HI:", wht);
    jes_bg_print(MAP_BG0, 26, 3, "FOES", gold);
    jes_bg_print(MAP_BG0, 26, 14, "SCR", gold);
    jes_bg_print(MAP_BG0, 26, 18, "STG", gold);
    jes_bg_print(MAP_BG0, 26, 22, "1UP", gold);
}

static void update_sidebar(void) {
    uint8_t a = (uint8_t)(BG_PAL(0) | BG_HI_PRIO);
    if (g_score > g_hiscore) g_hiscore = g_score;
    jes_bg_print_u16(MAP_BG0, 19, 1, g_hiscore, 5, a);
    jes_bg_print_u16(MAP_BG0, 26, 15, g_score,  5, a);
    jes_bg_print_u16(MAP_BG0, 27, 19, g_stage,  2, a);
    jes_bg_print_u16(MAP_BG0, 27, 23, g_lives,  1, a);

    /* Draw remaining enemy tank icon grid (2 columns x 8 rows = 16 tanks) */
    for (uint8_t i = 0; i < 16; i++) {
        uint8_t tx = (uint8_t)(27u + (i & 1u) * 2u);
        uint8_t ty = (uint8_t)(5u + (i >> 1));
        jes_bg_set_tile(MAP_BG0, tx, ty, (i < g_rem_spawn) ? 75u : 0u, a);
    }
}

static void load_stage_map(uint8_t stg) {
    for (uint8_t y = 0; y < ARENA_H; y++) {
        for (uint8_t x = 0; x < ARENA_W; x++) {
            cell_set(x, y, CELL_EMPTY);
        }
    }

    uint8_t pat = (uint8_t)((stg - 1u) % 6u);
    if (pat == 0) {
        /* Stage 1: Classic Citadel — symmetric brick pillars + central steel + forest flanks */
        fill_rect(2,  3,  2, 8, CELL_BRICK);
        fill_rect(6,  3,  2, 8, CELL_BRICK);
        fill_rect(10, 4,  4, 4, CELL_BRICK);
        fill_rect(16, 3,  2, 8, CELL_BRICK);
        fill_rect(20, 3,  2, 8, CELL_BRICK);
        fill_rect(10, 10, 4, 2, CELL_STEEL);
        fill_rect(2,  14, 4, 3, CELL_FOREST);
        fill_rect(18, 14, 4, 3, CELL_FOREST);
        fill_rect(7,  14, 2, 6, CELL_BRICK);
        fill_rect(15, 14, 2, 6, CELL_BRICK);
        fill_rect(10, 16, 4, 2, CELL_BRICK);
    } else if (pat == 1) {
        /* Stage 2: River Crossing — twin bridges & jungle ambush */
        fill_rect(0,  10, 6, 2, CELL_WATER);
        fill_rect(9,  10, 6, 2, CELL_WATER);
        fill_rect(18, 10, 6, 2, CELL_WATER);
        fill_rect(3,  3,  3, 5, CELL_BRICK);
        fill_rect(10, 3,  4, 4, CELL_STEEL);
        fill_rect(18, 3,  3, 5, CELL_BRICK);
        fill_rect(2,  14, 5, 4, CELL_FOREST);
        fill_rect(17, 14, 5, 4, CELL_FOREST);
        fill_rect(8,  15, 8, 2, CELL_BRICK);
    } else if (pat == 2) {
        /* Stage 3: Twin Fortresses */
        fill_rect(2,  4,  6, 2, CELL_BRICK);
        fill_rect(2,  6,  2, 6, CELL_BRICK);
        fill_rect(6,  6,  2, 6, CELL_STEEL);
        fill_rect(16, 4,  6, 2, CELL_BRICK);
        fill_rect(16, 6,  2, 6, CELL_STEEL);
        fill_rect(20, 6,  2, 6, CELL_BRICK);
        fill_rect(10, 7,  4, 5, CELL_FOREST);
        fill_rect(4,  15, 5, 3, CELL_BRICK);
        fill_rect(15, 15, 5, 3, CELL_BRICK);
    } else if (pat == 3) {
        /* Stage 4: Jungle Ambush */
        fill_rect(2,  4,  6, 5, CELL_FOREST);
        fill_rect(16, 4,  6, 5, CELL_FOREST);
        fill_rect(9,  5,  6, 2, CELL_BRICK);
        fill_rect(4,  11, 16, 2, CELL_BRICK);
        fill_rect(10, 11, 4, 2, CELL_STEEL);
        fill_rect(3,  15, 4, 4, CELL_WATER);
        fill_rect(17, 15, 4, 4, CELL_WATER);
        fill_rect(9,  15, 6, 3, CELL_FOREST);
    } else if (pat == 4) {
        /* Stage 5: Steel Labyrinth */
        fill_rect(3,  4,  2, 10, CELL_STEEL);
        fill_rect(19, 4,  2, 10, CELL_STEEL);
        fill_rect(8,  6,  8, 2, CELL_BRICK);
        fill_rect(8,  11, 8, 2, CELL_STEEL);
        fill_rect(8,  15, 8, 2, CELL_BRICK);
        fill_rect(0,  16, 4, 3, CELL_FOREST);
        fill_rect(20, 16, 4, 3, CELL_FOREST);
    } else {
        /* Stage 6: Iron Keep */
        fill_rect(2,  3,  20, 2, CELL_BRICK);
        fill_rect(5,  7,  4,  3, CELL_STEEL);
        fill_rect(15, 7,  4,  3, CELL_STEEL);
        fill_rect(10, 7,  4,  5, CELL_WATER);
        fill_rect(2,  13, 6,  3, CELL_FOREST);
        fill_rect(16, 13, 6,  3, CELL_FOREST);
        fill_rect(9,  15, 6,  2, CELL_BRICK);
    }

    /* Always keep top enemy spawn zones clear (0..2, 11..13, 21..23 on rows 0..1) */
    fill_rect(0,  0, 3, 2, CELL_EMPTY);
    fill_rect(11, 0, 3, 2, CELL_EMPTY);
    fill_rect(21, 0, 3, 2, CELL_EMPTY);

    /* Player spawn clear (7..9, 22..23) + Eagle HQ + Brick Fort */
    fill_rect(7, 21, 3, 3, CELL_EMPTY);
    fortify_hq(CELL_BRICK);
    draw_hq_eagle(1);
}

/* --- Collision Helpers (16x16 tanks on 8x8 tile grid) --- */

static uint8_t tank_blocked_tile(uint8_t c) {
    return (c == CELL_BRICK || c == CELL_STEEL || c == CELL_WATER || c == CELL_HQ || c == CELL_HQ_DED);
}

static uint8_t can_tank_move(uint8_t x, uint8_t y, uint8_t skip_enemy_idx) {
    if (x > (ARENA_W * 8 - 16) || y > (ARENA_H * 8 - 16)) return 0;

    /* Check 4 corners inset by 2px for crisp arcade corner-easing */
    uint8_t x0 = (uint8_t)((x + 2u) >> 3);
    uint8_t x1 = (uint8_t)((x + 13u) >> 3);
    uint8_t y0 = (uint8_t)((y + 2u) >> 3);
    uint8_t y1 = (uint8_t)((y + 13u) >> 3);
    if (tank_blocked_tile(cell_get(x0, y0)) || tank_blocked_tile(cell_get(x1, y0)) ||
        tank_blocked_tile(cell_get(x0, y1)) || tank_blocked_tile(cell_get(x1, y1))) {
        return 0;
    }

    /* Tank-vs-tank separation */
    if (skip_enemy_idx != 0xFFu) {
        /* Enemy checking against player */
        if (x + 13 >= g_px && x <= g_px + 13 && y + 13 >= g_py && y <= g_py + 13) return 0;
    }
    for (uint8_t i = 0; i < MAX_ENEMIES; i++) {
        if (i == skip_enemy_idx || !g_en[i].active) continue;
        if (x + 13 >= g_en[i].x && x <= g_en[i].x + 13 &&
            y + 13 >= g_en[i].y && y <= g_en[i].y + 13) {
            return 0;
        }
    }
    return 1;
}

static void spawn_exp_arena(uint8_t ax, uint8_t ay) {
    for (uint8_t i = 0; i < MAX_EXPS; i++) {
        if (!g_ex[i].active) {
            g_ex[i].active = 1;
            g_ex[i].x = (uint8_t)(ARENA_X0 * 8u + ax);
            g_ex[i].y = (uint8_t)(ARENA_Y0 * 8u + ay);
            g_ex[i].timer = 16;
            return;
        }
    }
}

static void spawn_shell(uint8_t x, uint8_t y, uint8_t dir, uint8_t from_player) {
    for (uint8_t i = 0; i < MAX_SHELLS; i++) {
        if (!g_sh[i].active) {
            g_sh[i].active = 1;
            g_sh[i].from_player = from_player;
            g_sh[i].dir = dir;
            g_sh[i].x = (uint8_t)(x + 5u);
            g_sh[i].y = (uint8_t)(y + 5u);
            return;
        }
    }
}

static void clear_entities(void) {
    for (uint8_t i = 0; i < MAX_ENEMIES; i++) g_en[i].active = 0;
    for (uint8_t i = 0; i < MAX_SHELLS;  i++) g_sh[i].active = 0;
    for (uint8_t i = 0; i < MAX_EXPS;    i++) g_ex[i].active = 0;
    g_pu_active = 0;
}

static void start_stage(uint8_t stg) {
    g_stage = stg;
    clear_entities();
    load_stage_map(stg);
    g_px = 60;
    g_py = 176;
    g_pdir = DIR_UP;
    g_pinvuln = 90;
    g_rem_spawn = 16;
    g_spawn_cd = 20;
    g_freeze_timer = 0;
    g_fortify_timer = 0;
    g_hq_dead = 0;
    g_state = ST_INTRO;
    g_state_timer = 65;
    update_sidebar();
    jes_bg_print(MAP_BG0, 8, 12, "STAGE", (uint8_t)(BG_PAL(3) | BG_HI_PRIO));
    jes_bg_print_u16(MAP_BG0, 14, 12, g_stage, 2, (uint8_t)(BG_PAL(3) | BG_HI_PRIO));
}

static void start_game(void) {
    g_score = 0;
    g_lives = 3;
    g_prapid = 0;
    start_stage(1);
}

static void draw_title(void) {
    load_stage_map(1);
    update_sidebar();
    uint8_t gold = (uint8_t)(BG_PAL(3) | BG_HI_PRIO);
    uint8_t wht  = (uint8_t)(BG_PAL(0) | BG_HI_PRIO);
    jes_bg_print(MAP_BG0, 5,  8,  "IRON CITADEL 9-BIT", gold);
    jes_bg_print(MAP_BG0, 4,  10, "Z80 4MHZ TANK ARENA", wht);
    jes_bg_print(MAP_BG0, 4,  14, "DEFEND EAGLE BASE!", gold);
    jes_bg_print(MAP_BG0, 5,  16, "ARROWS:DRIVE A:FIRE", wht);
    jes_bg_print(MAP_BG0, 5,  19, "PRESS START OR A", gold);
}

static void clear_arena_text(void) {
    for (uint8_t y = 7; y <= 20; y++) {
        for (uint8_t x = 1; x <= 24; x++) {
            /* Restore forest tile if present, else blank BG0 */
            uint8_t cx = (uint8_t)(x - ARENA_X0);
            uint8_t cy = (uint8_t)(y - ARENA_Y0);
            if (cell_get(cx, cy) == CELL_FOREST) {
                jes_bg_set_tile(MAP_BG0, x, y, 69u, (uint8_t)(BG_PAL(2) | BG_HI_PRIO));
            } else {
                jes_bg_set_tile(MAP_BG0, x, y, 0u, BG_PAL(0));
            }
        }
    }
}

static void spawn_enemy_tank(void) {
    uint8_t active_cnt = 0;
    uint8_t free_idx = 0xFFu;
    for (uint8_t i = 0; i < MAX_ENEMIES; i++) {
        if (g_en[i].active) active_cnt++;
        else if (free_idx == 0xFFu) free_idx = i;
    }
    if (active_cnt >= 4 || free_idx == 0xFFu || g_rem_spawn == 0) return;

    static const uint8_t SPAWN_X[3] = { 4, 88, 172 };
    uint8_t sx = SPAWN_X[g_spawn_slot % 3u];
    g_spawn_slot++;
    if (!can_tank_move(sx, 2, free_idx)) return;

    uint8_t kind = T_SCOUT;
    if ((g_rem_spawn & 3u) == 0u) kind = T_RED;
    else if (g_rem_spawn <= 5) kind = T_HEAVY;
    else if ((g_rem_spawn & 1u) == 0u) kind = T_FAST;

    g_en[free_idx].active = 1;
    g_en[free_idx].kind = kind;
    g_en[free_idx].x = sx;
    g_en[free_idx].y = 2;
    g_en[free_idx].dir = DIR_DOWN;
    g_en[free_idx].hp = (kind == T_HEAVY) ? 3u : 1u;
    g_en[free_idx].anim = 0;
    g_en[free_idx].turn_cd = 30;
    g_en[free_idx].fire_cd = 40;
    g_en[free_idx].flash = 0;
    g_rem_spawn--;
    update_sidebar();
}

static void trigger_game_over(void) {
    g_state = ST_GAMEOVER;
    g_state_timer = 90;
    jes_bg_print(MAP_BG0, 8, 12, "GAME OVER", (uint8_t)(BG_PAL(3) | BG_HI_PRIO));
    jes_bg_print(MAP_BG0, 5, 14, "PRESS START", (uint8_t)(BG_PAL(0) | BG_HI_PRIO));
}

static void hit_player_tank(void) {
    if (g_pinvuln > 0) return;
    spawn_exp_arena(g_px, g_py);
    sfx_boom(1);
    g_prapid = 0;
    if (g_lives > 1) {
        g_lives--;
        g_px = 60;
        g_py = 176;
        g_pdir = DIR_UP;
        g_pinvuln = 100;
        update_sidebar();
    } else {
        g_lives = 0;
        update_sidebar();
        trigger_game_over();
    }
}

static void step_play(uint8_t pad, uint8_t pressed) {
    if (g_pinvuln > 0) g_pinvuln--;
    if (g_freeze_timer > 0) g_freeze_timer--;
    if (g_fortify_timer > 0) {
        g_fortify_timer--;
        if (g_fortify_timer == 0 && !g_hq_dead) fortify_hq(CELL_BRICK);
    }

    /* Player movement (cardinal grid-aligned feel) */
    uint8_t moved = 0;
    uint8_t nx = g_px, ny = g_py;
    if (pad & BTN_UP)         { g_pdir = DIR_UP;    if (ny > 0) ny--; moved = 1; }
    else if (pad & BTN_DOWN)  { g_pdir = DIR_DOWN;  ny++;             moved = 1; }
    else if (pad & BTN_LEFT)  { g_pdir = DIR_LEFT;  if (nx > 0) nx--; moved = 1; }
    else if (pad & BTN_RIGHT) { g_pdir = DIR_RIGHT; nx++;             moved = 1; }

    if (moved) {
        g_panim++;
        if (can_tank_move(nx, ny, 0xFFu)) {
            g_px = nx;
            g_py = ny;
        }
    }

    /* Player cannon */
    if (g_pfire_cd > 0) g_pfire_cd--;
    if (((pressed & BTN_A) || ((pad & BTN_A) && g_pfire_cd == 0)) && g_pfire_cd == 0) {
        g_pfire_cd = g_prapid ? 10u : 20u;
        spawn_shell(g_px, g_py, g_pdir, 1);
        sfx_cannon();
    }

    /* Enemy spawner */
    if (g_spawn_cd > 0) g_spawn_cd--;
    if (g_spawn_cd == 0 && g_rem_spawn > 0) {
        spawn_enemy_tank();
        g_spawn_cd = 85;
    }

    /* Check stage clear */
    uint8_t any_enemy = 0;
    for (uint8_t i = 0; i < MAX_ENEMIES; i++) {
        if (g_en[i].active) any_enemy = 1;
    }
    if (!any_enemy && g_rem_spawn == 0) {
        g_score += 500;
        update_sidebar();
        g_state = ST_STAGE_CLR;
        g_state_timer = 110;
        jes_bg_print(MAP_BG0, 6, 12, "STAGE CLEAR!", (uint8_t)(BG_PAL(3) | BG_HI_PRIO));
        sfx_pickup();
        return;
    }

    /* Update enemy tanks */
    for (uint8_t i = 0; i < MAX_ENEMIES; i++) {
        if (!g_en[i].active) continue;
        if (g_en[i].flash > 0) g_en[i].flash--;
        if (g_freeze_timer > 0) continue;

        uint8_t spd = (g_en[i].kind == T_FAST) ? 1u : (g_frame & 1u);
        if (spd) {
            uint8_t ex = g_en[i].x, ey = g_en[i].y;
            if (g_en[i].dir == DIR_UP && ey > 0) ey--;
            else if (g_en[i].dir == DIR_DOWN) ey++;
            else if (g_en[i].dir == DIR_LEFT && ex > 0) ex--;
            else if (g_en[i].dir == DIR_RIGHT) ex++;

            if (can_tank_move(ex, ey, i)) {
                g_en[i].x = ex;
                g_en[i].y = ey;
                g_en[i].anim++;
            } else {
                g_en[i].turn_cd = 1;
            }
        }

        if (--g_en[i].turn_cd == 0) {
            uint8_t r = jes_rand();
            /* Bias movement downward toward Eagle HQ! */
            if ((r & 7u) < 3u) g_en[i].dir = DIR_DOWN;
            else g_en[i].dir = r & 3u;
            g_en[i].turn_cd = (uint8_t)(28u + (jes_rand() & 31u));
        }

        if (--g_en[i].fire_cd == 0) {
            spawn_shell(g_en[i].x, g_en[i].y, g_en[i].dir, 0);
            g_en[i].fire_cd = (uint8_t)(48u + (jes_rand() & 63u));
        }
    }

    /* Update shells */
    for (uint8_t i = 0; i < MAX_SHELLS; i++) {
        if (!g_sh[i].active) continue;
        int16_t sx = g_sh[i].x, sy = g_sh[i].y;
        uint8_t step = g_sh[i].from_player ? 3u : 2u;
        if (g_sh[i].dir == DIR_UP)    sy -= step;
        else if (g_sh[i].dir == DIR_DOWN)  sy += step;
        else if (g_sh[i].dir == DIR_LEFT)  sx -= step;
        else                               sx += step;

        if (sx < 0 || sy < 0 || sx >= ARENA_W * 8 - 4 || sy >= ARENA_H * 8 - 4) {
            g_sh[i].active = 0;
            continue;
        }
        g_sh[i].x = (uint8_t)sx;
        g_sh[i].y = (uint8_t)sy;

        /* Tile collision (water & forest let shells fly cleanly!) */
        uint8_t cx = (uint8_t)((g_sh[i].x + 2u) >> 3);
        uint8_t cy = (uint8_t)((g_sh[i].y + 2u) >> 3);
        uint8_t cell = cell_get(cx, cy);
        if (cell == CELL_BRICK) {
            cell_set(cx, cy, CELL_EMPTY);
            /* Blast adjacent brick along perpendicular axis for crisp 16px tank breach */
            if (g_sh[i].dir == DIR_UP || g_sh[i].dir == DIR_DOWN) {
                if (cell_get(cx + 1, cy) == CELL_BRICK) cell_set(cx + 1, cy, CELL_EMPTY);
            } else {
                if (cell_get(cx, cy + 1) == CELL_BRICK) cell_set(cx, cy + 1, CELL_EMPTY);
            }
            g_sh[i].active = 0;
            spawn_exp_arena(cx * 8u, cy * 8u);
            sfx_boom(0);
            continue;
        } else if (cell == CELL_STEEL) {
            g_sh[i].active = 0;
            spawn_exp_arena(cx * 8u, cy * 8u);
            continue;
        } else if (cell == CELL_HQ) {
            g_sh[i].active = 0;
            g_hq_dead = 1;
            draw_hq_eagle(0);
            spawn_exp_arena(11 * 8u, 22 * 8u);
            sfx_boom(1);
            trigger_game_over();
            return;
        }

        /* Shell vs Tanks */
        if (g_sh[i].from_player) {
            for (uint8_t e = 0; e < MAX_ENEMIES; e++) {
                if (!g_en[e].active) continue;
                if (g_sh[i].x + 4 >= g_en[e].x && g_sh[i].x <= g_en[e].x + 14 &&
                    g_sh[i].y + 4 >= g_en[e].y && g_sh[i].y <= g_en[e].y + 14) {
                    g_sh[i].active = 0;
                    g_en[e].flash = 5;
                    if (g_en[e].hp > 1) {
                        g_en[e].hp--;
                        sfx_cannon();
                    } else {
                        g_en[e].active = 0;
                        spawn_exp_arena(g_en[e].x, g_en[e].y);
                        sfx_boom(1);
                        g_score += (g_en[e].kind == T_HEAVY) ? 300u : (g_en[e].kind == T_RED) ? 250u : 100u;
                        if (g_en[e].kind == T_RED) {
                            g_pu_active = 1;
                            g_pu_kind = jes_rand() & 3u;
                            g_pu_x = (uint8_t)(24u + (jes_rand() & 0x7Fu));
                            g_pu_y = (uint8_t)(32u + (jes_rand() & 0x7Fu));
                            g_pu_timer = 240;
                            sfx_pickup();
                        }
                        update_sidebar();
                    }
                    break;
                }
            }
        } else {
            if (g_sh[i].x + 4 >= g_px && g_sh[i].x <= g_px + 14 &&
                g_sh[i].y + 4 >= g_py && g_sh[i].y <= g_py + 14) {
                g_sh[i].active = 0;
                hit_player_tank();
            }
        }
    }

    /* Power-up pickup */
    if (g_pu_active) {
        if (--g_pu_timer == 0) g_pu_active = 0;
        else if (g_pu_x + 14 >= g_px && g_pu_x <= g_px + 14 &&
                 g_pu_y + 14 >= g_py && g_pu_y <= g_py + 14) {
            g_pu_active = 0;
            g_score += 250;
            sfx_pickup();
            if (g_pu_kind == PU_RAPID) {
                g_prapid = 1;
            } else if (g_pu_kind == PU_STEEL) {
                fortify_hq(CELL_STEEL);
                g_fortify_timer = 250;
            } else if (g_pu_kind == PU_FREEZE) {
                g_freeze_timer = 240;
            } else {
                /* Screen Bomb: destroy all active enemies! */
                for (uint8_t e = 0; e < MAX_ENEMIES; e++) {
                    if (g_en[e].active) {
                        g_en[e].active = 0;
                        spawn_exp_arena(g_en[e].x, g_en[e].y);
                        g_score += 100;
                    }
                }
                sfx_boom(1);
            }
            update_sidebar();
        }
    }

    for (uint8_t i = 0; i < MAX_EXPS; i++) {
        if (g_ex[i].active && --g_ex[i].timer == 0) g_ex[i].active = 0;
    }
}

static uint8_t draw_tank_spr(uint8_t slot, uint8_t ax, uint8_t ay, uint8_t dir, uint8_t anim, uint8_t pal) {
    uint8_t sx = (uint8_t)(ARENA_X0 * 8u + ax);
    uint8_t sy = (uint8_t)(ARENA_Y0 * 8u + ay);
    uint8_t t = 0;
    uint8_t attr = (uint8_t)(SPR_16X16 | SPR_PAL(pal));
    uint8_t f = (anim >> 2) & 1u;
    if (dir == DIR_UP)         { t = f ? SPR_TANK_U1 : SPR_TANK_U0; }
    else if (dir == DIR_DOWN)  { t = f ? SPR_TANK_U1 : SPR_TANK_U0; attr |= SPR_VFLIP; }
    else if (dir == DIR_RIGHT) { t = f ? SPR_TANK_R1 : SPR_TANK_R0; }
    else                       { t = f ? SPR_TANK_R1 : SPR_TANK_R0; attr |= SPR_HFLIP; }
    jes_spr_set(slot, sx, sy, t, attr);
    return (uint8_t)(slot + 1u);
}

static void render_sprites(void) {
    uint8_t s = 0;

    if (g_state == ST_PLAY || g_state == ST_INTRO || g_state == ST_STAGE_CLR) {
        if (g_pinvuln == 0 || ((g_frame & 4u) == 0)) {
            s = draw_tank_spr(s, g_px, g_py, g_pdir, g_panim, 0);
        }
    }

    for (uint8_t i = 0; i < MAX_ENEMIES; i++) {
        if (!g_en[i].active) continue;
        uint8_t pal = g_en[i].flash ? 7u : (uint8_t)(1u + g_en[i].kind);
        s = draw_tank_spr(s, g_en[i].x, g_en[i].y, g_en[i].dir, g_en[i].anim, pal);
    }

    if (g_pu_active && ((g_frame & 8u) == 0)) {
        jes_spr_set(s++, (uint8_t)(ARENA_X0 * 8u + g_pu_x), (uint8_t)(ARENA_Y0 * 8u + g_pu_y),
                    SPR_POWERUP, (uint8_t)(SPR_16X16 | SPR_PAL(6)));
    }

    for (uint8_t i = 0; i < MAX_SHELLS; i++) {
        if (!g_sh[i].active) continue;
        jes_spr_set(s++, (uint8_t)(ARENA_X0 * 8u + g_sh[i].x), (uint8_t)(ARENA_Y0 * 8u + g_sh[i].y),
                    SPR_SHELL, SPR_PAL(5));
    }

    for (uint8_t i = 0; i < MAX_EXPS; i++) {
        if (!g_ex[i].active) continue;
        uint8_t et = (g_ex[i].timer > 10) ? SPR_EXP0 : (g_ex[i].timer > 5) ? SPR_EXP1 : SPR_EXP2;
        jes_spr_set(s++, g_ex[i].x, g_ex[i].y, et, (uint8_t)(SPR_16X16 | SPR_PAL(5)));
    }

    while (s < 128) jes_spr_hide(s++);
    jes_oam_commit();
}

void main(void) {
    jes_audio_silence_all();
    jes_dma_palette(CITADEL_PALETTES);
    build_frame_and_sidebar();

    P_JPU_CTRL = (uint8_t)(JPU_BG0_EN | JPU_BG1_EN | JPU_SPR_EN | JPU_SPR_BANK_HI);
    jes_bg0_scroll(0, 0);
    jes_bg1_scroll(0, 0);

    g_hiscore = 1000;
    g_score = 0;
    g_stage = 1;
    g_lives = 3;
    g_rem_spawn = 16;
    g_state = ST_TITLE;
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
                start_game();
            }
        } else if (g_state == ST_INTRO) {
            if (--g_state_timer == 0) {
                clear_arena_text();
                g_state = ST_PLAY;
            }
        } else if (g_state == ST_PLAY) {
            step_play(pad, pressed);
        } else if (g_state == ST_STAGE_CLR) {
            if (--g_state_timer == 0) {
                start_stage((uint8_t)(g_stage + 1u));
            }
        } else if (g_state == ST_GAMEOVER) {
            for (uint8_t i = 0; i < MAX_EXPS; i++) {
                if (g_ex[i].active && --g_ex[i].timer == 0) g_ex[i].active = 0;
            }
            if (g_state_timer > 0) g_state_timer--;
            if (g_state_timer == 0 && (pressed & (BTN_START | BTN_A))) {
                start_game();
            }
        }

        update_audio();
        render_sprites();
    }
}
