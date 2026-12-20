/*
 * PACIFIC 1943 — Native Z84C00 (4.00 MHz) 9-Bit Vertical Arcade Shooter
 * Joki Entertainment System (Model JES-01)
 *
 * Features:
 *   - Scrolling 9-bit Pacific Ocean, Tropical Atolls & Aircraft Carrier (BG1)
 *   - High-altitude parallax sunlit cloud banks + arcade HUD (BG0)
 *   - 16x16 P-38 Lightning with banking, rapid fire, twin/triple upgrades,
 *     side wingmen, and authentic 1942 invincibility Barrel-Roll Loop (B button)
 *   - Choreographed Green Zero, Red Ace POW Squadron, Heavy Bomber, and
 *     multi-part Giant Flying-Wing Boss ("AYAKO") encounters
 *   - Martial stereo JAPU wavetable march + 2A03 LFSR noise gunfire/explosions
 */

#include "jes_z80.h"
#include "art_palettes.h"

#define MAP_BG0 0x8000u
#define MAP_BG1 0xA000u

/* Game States */
#define ST_TITLE     0
#define ST_TAKEOFF   1
#define ST_PLAY      2
#define ST_STAGE_CLR 3
#define ST_GAMEOVER  4

/* Sprite Tile Bases (JPU_SPR_BANK_HI = 1) */
#define SPR_P38_MID   0x00u
#define SPR_P38_BANK  0x02u
#define SPR_P38_ROLL  0x04u
#define SPR_ZERO      0x06u
#define SPR_BOMBER_L  0x08u
#define SPR_BOMBER_R  0x0Au
#define SPR_BOSS_WING 0x0Cu
#define SPR_BOSS_CORE 0x0Eu
#define SPR_EXP0      0x20u
#define SPR_EXP1      0x22u
#define SPR_EXP2      0x24u
#define SPR_POW       0x26u
#define SPR_WINGMAN   0x28u
#define SPR_PBULLET   0x40u
#define SPR_PSPREAD   0x41u
#define SPR_EBULLET   0x42u

/* Pools */
#define MAX_PBULLETS  14
#define MAX_EBULLETS  18
#define MAX_ENEMIES   12
#define MAX_EXPS      10

typedef struct {
    uint8_t active;
    uint8_t x, y;
    int8_t  vx, vy;
    uint8_t kind; /* 0 = twin cannon, 1 = spread */
} pbullet_t;

typedef struct {
    uint8_t active;
    uint8_t x, y;
    int8_t  vx, vy;
} ebullet_t;

/* Enemy kinds */
#define EK_ZERO   1
#define EK_RED    2
#define EK_BOMBER 3

typedef struct {
    uint8_t active;
    uint8_t kind;
    uint8_t x, y;
    int8_t  vx, vy;
    uint8_t hp;
    uint8_t timer;
    uint8_t flash;
    uint8_t squad_id;
} enemy_t;

typedef struct {
    uint8_t active;
    uint8_t x, y;
    uint8_t timer;
} exp_t;

/* Global state */
static uint8_t  g_state;
static uint8_t  g_frame;
static uint8_t  g_prev_pad;
static uint16_t g_score;
static uint16_t g_hiscore;
static uint8_t  g_stage;
static uint8_t  g_lives;
static uint8_t  g_rolls;
static uint8_t  g_weapon;      /* 0=twin, 1=triple, 2=quad */
static uint8_t  g_wingmen;     /* 0=none, 1=left+right escort */
static uint8_t  g_state_timer;
static uint16_t g_bg1_y;
static uint16_t g_bg0_y;
static uint16_t g_wave_tick;
static uint8_t  g_red_alive;
static uint8_t  g_red_killed;

/* Player */
static uint8_t  g_px, g_py;
static int8_t   g_pbank;
static uint8_t  g_fire_cd;
static uint8_t  g_roll_timer;  /* >0: invincible barrel roll */
static uint8_t  g_invuln;      /* >0: respawn blink invincibility */

/* POW pickup */
static uint8_t  g_pow_active;
static uint8_t  g_pow_x, g_pow_y;

/* Stage Boss "AYAKO" (64x16 Flying Wing) */
static uint8_t  g_boss_active;
static uint8_t  g_boss_x, g_boss_y;
static int8_t   g_boss_vx;
static uint8_t  g_boss_hp;
static uint8_t  g_boss_flash;
static uint8_t  g_boss_timer;

static pbullet_t g_pb[MAX_PBULLETS];
static ebullet_t g_eb[MAX_EBULLETS];
static enemy_t   g_en[MAX_ENEMIES];
static exp_t     g_ex[MAX_EXPS];

/* Audio sequencer & SFX timers */
static uint8_t g_bgm_step;
static uint8_t g_bgm_div;
static uint8_t g_sfx_ch4;
static uint8_t g_sfx_ch5;

/* 1942-inspired upbeat martial arcade melody (32 eighth-note steps, C major / A minor) */
static const uint8_t BGM_LEAD[32] = {
    25, 0, 25, 27, 29, 0, 25, 0,  29, 32, 30, 29, 27, 0, 0, 0,
    27, 0, 27, 29, 30, 0, 27, 0,  30, 34, 32, 30, 29, 0, 25, 0
};
static const uint8_t BGM_BASS[32] = {
    13, 0, 20, 0, 13, 0, 20, 0,   18, 0, 22, 0, 20, 0, 15, 0,
    15, 0, 22, 0, 15, 0, 22, 0,   20, 0, 25, 0, 18, 0, 20, 0
};
static const uint8_t BGM_HARM[32] = {
    17, 0, 0, 20, 22, 0, 17, 0,   22, 0, 25, 0, 20, 0, 17, 0,
    20, 0, 0, 22, 24, 0, 20, 0,   24, 0, 27, 0, 22, 0, 20, 0
};

/* --- Audio Helpers --- */

static void sfx_shoot(void) {
    jes_japu_play(4, 980, 0x79u, 1);
    g_sfx_ch4 = 4;
}

static void sfx_roll(void) {
    jes_japu_play(5, 420, 0xAAu, 2);
    g_sfx_ch5 = 18;
}

static void sfx_pow(void) {
    jes_japu_play(5, 850, 0xCCu, 0);
    g_sfx_ch5 = 16;
}

static void sfx_explode(uint8_t big) {
    jes_noise_sfx(big ? 15u : 11u, big ? 13u : 9u, big ? 24u : 12u);
    jes_japu_play(5, big ? 130u : 220u, big ? 0xDDu : 0x99u, 3);
    g_sfx_ch5 = big ? 14u : 7u;
}

static void update_audio(void) {
    if (g_sfx_ch4 > 0) {
        g_sfx_ch4--;
        if (g_sfx_ch4 == 0) jes_japu_stop(4);
        else jes_japu_play(4, (uint16_t)(540u + ((uint16_t)g_sfx_ch4 << 7)), 0x67u, 1);
    }
    if (g_sfx_ch5 > 0) {
        g_sfx_ch5--;
        if (g_sfx_ch5 == 0) jes_japu_stop(5);
        else if (g_roll_timer > 0) {
            jes_japu_play(5, (uint16_t)(300u + ((uint16_t)g_sfx_ch5 << 5)), 0x89u, 2);
        }
    }

    if (g_state == ST_PLAY || g_state == ST_TAKEOFF) {
        if (++g_bgm_div >= 8) {
            g_bgm_div = 0;
            uint8_t s = g_bgm_step & 31u;
            uint8_t n0 = BGM_LEAD[s];
            uint8_t n1 = BGM_BASS[s];
            uint8_t n2 = BGM_HARM[s];
            if (n0) jes_japu_play(0, JES_NOTES[n0], 0x97u, 1); else jes_japu_stop(0);
            if (n1) jes_japu_play(1, JES_NOTES[n1], 0x79u, 3); else jes_japu_stop(1);
            if (n2) jes_japu_play(2, JES_NOTES[n2], 0x56u, 0); else jes_japu_stop(2);
            /* Crisp military snare beat on off-beats when no big explosion is active */
            if ((s & 3u) == 2u && g_sfx_ch5 == 0) {
                jes_noise_sfx(4u, 4u, 2u);
            }
            g_bgm_step++;
        }
    } else {
        jes_japu_stop(0);
        jes_japu_stop(1);
        jes_japu_stop(2);
    }
}

/* --- Background World Construction (Ocean + Atolls + Carrier on BG1, Clouds + HUD on BG0) --- */

static void draw_island_bg1(uint8_t cx, uint8_t cy, uint8_t rad) {
    uint8_t p1 = BG_PAL(1);
    for (int8_t dy = -(int8_t)rad; dy <= (int8_t)rad; dy++) {
        for (int8_t dx = -(int8_t)rad; dx <= (int8_t)rad; dx++) {
            uint8_t d = (uint8_t)((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy));
            uint8_t tx = (uint8_t)((cx + dx) & 63u);
            uint8_t ty = (uint8_t)((cy + dy) & 63u);
            if (d <= rad - 2) {
                jes_bg_set_tile(MAP_BG1, tx, ty, (uint16_t)(70u + ((tx ^ ty) & 1u)), p1);
            } else if (d == rad - 1) {
                jes_bg_set_tile(MAP_BG1, tx, ty, 69u, p1);
            } else if (d == rad) {
                jes_bg_set_tile(MAP_BG1, tx, ty, 68u, p1);
            }
        }
    }
}

static void draw_carrier_bg1(uint8_t left_x, uint8_t top_y) {
    uint8_t p2 = BG_PAL(2);
    /* Carrier bow */
    jes_bg_set_tile(MAP_BG1, left_x + 0, top_y, 80u, p2);
    jes_bg_set_tile(MAP_BG1, left_x + 1, top_y, 77u, p2);
    jes_bg_set_tile(MAP_BG1, left_x + 2, top_y, 78u, p2);
    jes_bg_set_tile(MAP_BG1, left_x + 3, top_y, 77u, p2);
    jes_bg_set_tile(MAP_BG1, left_x + 4, top_y, 81u, p2);
    for (uint8_t r = 1; r < 11; r++) {
        uint8_t ty = (uint8_t)((top_y + r) & 63u);
        jes_bg_set_tile(MAP_BG1, left_x + 0, ty, 76u, p2);
        jes_bg_set_tile(MAP_BG1, left_x + 1, ty, 77u, p2);
        jes_bg_set_tile(MAP_BG1, left_x + 2, ty, 78u, p2);
        jes_bg_set_tile(MAP_BG1, left_x + 3, ty, 77u, p2);
        jes_bg_set_tile(MAP_BG1, left_x + 4, ty, 79u, p2);
    }
}

static void draw_cloud_bg0(uint8_t x, uint8_t y) {
    uint8_t p3 = BG_PAL(3);
    jes_bg_set_tile(MAP_BG0, (x + 0) & 63u, (y + 0) & 63u, 84u, p3);
    jes_bg_set_tile(MAP_BG0, (x + 1) & 63u, (y + 0) & 63u, 85u, p3);
    jes_bg_set_tile(MAP_BG0, (x + 2) & 63u, (y + 0) & 63u, 85u, p3);
    jes_bg_set_tile(MAP_BG0, (x + 3) & 63u, (y + 0) & 63u, 86u, p3);
    jes_bg_set_tile(MAP_BG0, (x + 0) & 63u, (y + 1) & 63u, 87u, p3);
    jes_bg_set_tile(MAP_BG0, (x + 1) & 63u, (y + 1) & 63u, 88u, p3);
    jes_bg_set_tile(MAP_BG0, (x + 2) & 63u, (y + 1) & 63u, 88u, p3);
    jes_bg_set_tile(MAP_BG0, (x + 3) & 63u, (y + 1) & 63u, 89u, p3);
}

static void build_ocean_world(void) {
    /* Fill BG1 with varied 9-bit Pacific Ocean waves */
    jes_vram_addr(MAP_BG1);
    for (uint8_t y = 0; y < 64; y++) {
        for (uint8_t x = 0; x < 64; x++) {
            uint8_t t = (uint8_t)(64u + (((x * 3u) + (y * 5u)) & 3u));
            P_VDATA = t;
            P_VDATA = BG_PAL(0);
        }
    }

    /* Tropical Pacific islands scattered cleanly across 512px vertical loop */
    draw_island_bg1(6,  8,  4);
    draw_island_bg1(25, 18, 4);
    draw_island_bg1(8,  38, 5);
    draw_island_bg1(24, 52, 4);

    /* USS HORNET aircraft carrier positioned right under takeoff spawn! */
    draw_carrier_bg1(13, 18);

    /* Clear BG0 for crisp stationary HUD + title overlays */
    jes_bg_clear(MAP_BG0, 0, BG_PAL(0));
}

static void draw_hud(void) {
    uint8_t h_attr = (uint8_t)(BG_PAL(0) | BG_HI_PRIO);
    /* Top dark strip across row 0..1 */
    for (uint8_t x = 0; x < 32; x++) {
        jes_bg_set_tile(MAP_BG0, x, 0, 90u, h_attr);
        jes_bg_set_tile(MAP_BG0, x, 1, 90u, h_attr);
    }
    jes_bg_print(MAP_BG0, 1,  0, "1UP",     (uint8_t)(BG_PAL(4) | BG_HI_PRIO));
    jes_bg_print(MAP_BG0, 12, 0, "HI-SCORE",(uint8_t)(BG_PAL(4) | BG_HI_PRIO));
    jes_bg_print(MAP_BG0, 23, 0, "STG",     (uint8_t)(BG_PAL(4) | BG_HI_PRIO));
    jes_bg_print(MAP_BG0, 28, 0, "ROL",     (uint8_t)(BG_PAL(4) | BG_HI_PRIO));
}

static void update_hud_values(void) {
    uint8_t a = (uint8_t)(BG_PAL(0) | BG_HI_PRIO);
    if (g_score > g_hiscore) g_hiscore = g_score;
    jes_bg_print_u16(MAP_BG0, 1,  1, g_score,   5, a);
    jes_bg_print_u16(MAP_BG0, 13, 1, g_hiscore, 5, a);
    jes_bg_print_u16(MAP_BG0, 24, 1, g_stage,   2, a);
    jes_bg_print_u16(MAP_BG0, 29, 1, g_rolls,   1, a);

    /* Lives indicator on row 1 col 8 */
    jes_bg_print(MAP_BG0, 8, 1, "P:", a);
    jes_bg_print_u16(MAP_BG0, 10, 1, g_lives, 1, a);
}

static void clear_center_text(void) {
    for (uint8_t y = 6; y < 26; y++) {
        for (uint8_t x = 0; x < 32; x++) {
            jes_bg_set_tile(MAP_BG0, x, y, 0, BG_PAL(0));
        }
    }
}

static void draw_title_screen(void) {
    clear_center_text();
    uint8_t gold = (uint8_t)(BG_PAL(4) | BG_HI_PRIO);
    uint8_t wht  = (uint8_t)(BG_PAL(0) | BG_HI_PRIO);
    jes_bg_print(MAP_BG0, 9,  7,  "PACIFIC 1943", gold);
    jes_bg_print(MAP_BG0, 5,  9,  "Z80 4MHZ 9-BIT EDITION", wht);
    jes_bg_print(MAP_BG0, 6,  13, "A / Z : RAPID CANNON", wht);
    jes_bg_print(MAP_BG0, 6,  15, "B / X : BARREL ROLL",  wht);
    jes_bg_print(MAP_BG0, 4,  17, "WIPE RED SQUAD FOR POW!", gold);
    jes_bg_print(MAP_BG0, 7,  22, "PRESS START OR A", gold);
}

/* --- Entity Spawners --- */

static void spawn_exp(uint8_t x, uint8_t y) {
    for (uint8_t i = 0; i < MAX_EXPS; i++) {
        if (!g_ex[i].active) {
            g_ex[i].active = 1;
            g_ex[i].x = x;
            g_ex[i].y = y;
            g_ex[i].timer = 18;
            return;
        }
    }
}

static void spawn_pbullet(uint8_t x, uint8_t y, int8_t vx, int8_t vy, uint8_t kind) {
    for (uint8_t i = 0; i < MAX_PBULLETS; i++) {
        if (!g_pb[i].active) {
            g_pb[i].active = 1;
            g_pb[i].x = x;
            g_pb[i].y = y;
            g_pb[i].vx = vx;
            g_pb[i].vy = vy;
            g_pb[i].kind = kind;
            return;
        }
    }
}

static void spawn_ebullet(uint8_t x, uint8_t y, int8_t vx, int8_t vy) {
    for (uint8_t i = 0; i < MAX_EBULLETS; i++) {
        if (!g_eb[i].active) {
            g_eb[i].active = 1;
            g_eb[i].x = x;
            g_eb[i].y = y;
            g_eb[i].vx = vx;
            g_eb[i].vy = vy;
            return;
        }
    }
}

static void fire_aimed_at_player(uint8_t ex, uint8_t ey, uint8_t spd) {
    int16_t dx = (int16_t)g_px - (int16_t)ex;
    int16_t dy = (int16_t)g_py - (int16_t)ey;
    int8_t vx = 0, vy = (int8_t)spd;
    if (dx > 28) vx = (int8_t)spd;
    else if (dx < -28) vx = -(int8_t)spd;
    else if (dx > 10) vx = 1;
    else if (dx < -10) vx = -1;
    if (dy < -16) vy = -(int8_t)spd;
    else if (dy < 16) vy = 1;
    spawn_ebullet(ex + 4, ey + 8, vx, vy);
}

static void spawn_enemy(uint8_t kind, uint8_t x, uint8_t y, int8_t vx, int8_t vy, uint8_t hp) {
    for (uint8_t i = 0; i < MAX_ENEMIES; i++) {
        if (!g_en[i].active) {
            g_en[i].active = 1;
            g_en[i].kind = kind;
            g_en[i].x = x;
            g_en[i].y = y;
            g_en[i].vx = vx;
            g_en[i].vy = vy;
            g_en[i].hp = hp;
            g_en[i].timer = 0;
            g_en[i].flash = 0;
            return;
        }
    }
}

static void clear_all_entities(void) {
    for (uint8_t i = 0; i < MAX_PBULLETS; i++) g_pb[i].active = 0;
    for (uint8_t i = 0; i < MAX_EBULLETS; i++) g_eb[i].active = 0;
    for (uint8_t i = 0; i < MAX_ENEMIES;  i++) g_en[i].active = 0;
    for (uint8_t i = 0; i < MAX_EXPS;     i++) g_ex[i].active = 0;
    g_pow_active = 0;
    g_boss_active = 0;
}

static void start_stage(uint8_t stg) {
    g_stage = stg;
    clear_all_entities();
    g_px = 120;
    g_py = 194;
    g_pbank = 0;
    g_roll_timer = 0;
    g_invuln = 60;
    g_rolls = 3;
    g_wave_tick = 0;
    g_red_alive = 0;
    g_red_killed = 0;
    g_bg1_y = 0;
    g_state = ST_TAKEOFF;
    g_state_timer = 90;
    clear_center_text();
    jes_bg_print(MAP_BG0, 8,  10, "STAGE", (uint8_t)(BG_PAL(4) | BG_HI_PRIO));
    jes_bg_print_u16(MAP_BG0, 15, 10, g_stage, 2, (uint8_t)(BG_PAL(4) | BG_HI_PRIO));
    jes_bg_print(MAP_BG0, 9,  12, "TAKE OFF!", (uint8_t)(BG_PAL(0) | BG_HI_PRIO));
    update_hud_values();
}

static void start_new_game(void) {
    g_score = 0;
    g_lives = 3;
    g_weapon = 0;
    g_wingmen = 0;
    g_bgm_step = 0;
    g_bgm_div = 0;
    start_stage(1);
}

static void hit_player(void) {
    if (g_roll_timer > 0 || g_invuln > 0) return;
    if (g_wingmen > 0) {
        /* Wingmen absorb one stray hit! */
        g_wingmen = 0;
        g_invuln = 60;
        spawn_exp(g_px - 14, g_py + 4);
        spawn_exp(g_px + 14, g_py + 4);
        sfx_explode(0);
        return;
    }
    spawn_exp(g_px, g_py);
    sfx_explode(1);
    if (g_weapon > 0) g_weapon--;
    if (g_lives > 1) {
        g_lives--;
        g_px = 120;
        g_py = 190;
        g_invuln = 110;
        g_rolls = 3;
        update_hud_values();
    } else {
        g_lives = 0;
        update_hud_values();
        g_state = ST_GAMEOVER;
        g_state_timer = 90;
        jes_bg_print(MAP_BG0, 11, 12, "GAME OVER", (uint8_t)(BG_PAL(4) | BG_HI_PRIO));
        jes_bg_print(MAP_BG0, 7,  15, "PRESS START TO FLY", (uint8_t)(BG_PAL(0) | BG_HI_PRIO));
    }
}

/* --- Wave Director (Escalates by stage) --- */

static void step_wave_director(void) {
    if (g_boss_active) return;
    g_wave_tick++;

    /* Wave 1: Green Zero V-formations */
    if (g_wave_tick == 40 || g_wave_tick == 210 || g_wave_tick == 400) {
        uint8_t base_x = (uint8_t)(40u + (jes_rand() & 0x7Fu));
        spawn_enemy(EK_ZERO, base_x,      16, 0, 2, 1);
        spawn_enemy(EK_ZERO, base_x - 22, 4,  1, 2, 1);
        spawn_enemy(EK_ZERO, base_x + 22, 4, -1, 2, 1);
    }

    /* Wave 2: Red Ace Squadron (wipe all 4 to earn POW!) */
    if (g_wave_tick == 120 || g_wave_tick == 340 || g_wave_tick == 560) {
        g_red_alive = 4;
        g_red_killed = 0;
        uint8_t sx = (g_wave_tick & 64u) ? 24u : 208u;
        int8_t  svx = (sx < 128u) ? 1 : -1;
        spawn_enemy(EK_RED, sx, 20, svx, 2, 1);
        spawn_enemy(EK_RED, sx, 4,  svx, 2, 1);
        spawn_enemy(EK_RED, (uint8_t)(sx + (svx > 0 ? 18 : -18)), 12, svx, 2, 1);
        spawn_enemy(EK_RED, (uint8_t)(sx + (svx > 0 ? 18 : -18)), 28, svx, 2, 1);
    }

    /* Wave 3: Twin-Engine Heavy Bomber */
    if (g_wave_tick == 270 || g_wave_tick == 490) {
        uint8_t bx = (uint8_t)(48u + (jes_rand() & 0x7Fu));
        spawn_enemy(EK_BOMBER, bx, 16, (jes_rand() & 1u) ? 1 : -1, 1, (uint8_t)(5u + g_stage));
    }

    /* Stage Boss: Giant Flying Wing "AYAKO" */
    if (g_wave_tick == 680) {
        g_boss_active = 1;
        g_boss_x = 96;
        g_boss_y = 24;
        g_boss_vx = 1;
        g_boss_hp = (uint8_t)(22u + (g_stage * 8u));
        g_boss_flash = 0;
        g_boss_timer = 0;
        jes_bg_print(MAP_BG0, 8, 5, "WARNING: AYAKO!", (uint8_t)(BG_PAL(4) | BG_HI_PRIO));
        sfx_explode(1);
    }
}

/* --- Main Per-Frame Simulation --- */

static void step_play(uint8_t pad, uint8_t pressed) {
    /* Scroll Pacific Ocean slowly downward */
    g_bg1_y = (g_bg1_y - 1u) & 511u;
    jes_bg1_scroll(0, g_bg1_y);

    if (g_invuln > 0) g_invuln--;

    /* Clear boss warning text after 90 frames */
    if (g_boss_active && g_boss_timer == 90) {
        jes_bg_print(MAP_BG0, 8, 5, "               ", BG_PAL(0));
    }

    /* Player movement */
    g_pbank = 0;
    if (pad & BTN_LEFT)  { if (g_px > 10)  g_px -= 2; g_pbank = -1; }
    if (pad & BTN_RIGHT) { if (g_px < 230) g_px += 2; g_pbank =  1; }
    if (pad & BTN_UP)    { if (g_py > 26)  g_py -= 2; }
    if (pad & BTN_DOWN)  { if (g_py < 216) g_py += 2; }

    /* Barrel-Roll Loop (B button) */
    if ((pressed & BTN_B) && g_roll_timer == 0 && g_rolls > 0) {
        g_rolls--;
        g_roll_timer = 36;
        sfx_roll();
        update_hud_values();
    }
    if (g_roll_timer > 0) g_roll_timer--;

    /* Rapid Fire (A button) */
    if (g_fire_cd > 0) g_fire_cd--;
    if ((pad & BTN_A) && g_fire_cd == 0 && g_roll_timer == 0) {
        g_fire_cd = (g_weapon >= 2) ? 6u : 8u;
        spawn_pbullet(g_px + 4, g_py - 6, 0, -5, 0);
        if (g_weapon >= 1) {
            spawn_pbullet(g_px,     g_py - 4, -1, -5, 1);
            spawn_pbullet(g_px + 8, g_py - 4,  1, -5, 1);
        }
        if (g_wingmen) {
            spawn_pbullet(g_px - 14, g_py, 0, -5, 1);
            spawn_pbullet(g_px + 22, g_py, 0, -5, 1);
        }
        sfx_shoot();
    }

    /* Step Wave Director */
    step_wave_director();

    /* Update Player Bullets */
    for (uint8_t i = 0; i < MAX_PBULLETS; i++) {
        if (!g_pb[i].active) continue;
        int16_t nx = (int16_t)g_pb[i].x + g_pb[i].vx;
        int16_t ny = (int16_t)g_pb[i].y + g_pb[i].vy;
        if (nx < 4 || nx > 248 || ny < 16) {
            g_pb[i].active = 0;
            continue;
        }
        g_pb[i].x = (uint8_t)nx;
        g_pb[i].y = (uint8_t)ny;

        /* Hit normal enemies */
        for (uint8_t e = 0; e < MAX_ENEMIES; e++) {
            if (!g_en[e].active) continue;
            uint8_t ew = (g_en[e].kind == EK_BOMBER) ? 30u : 15u;
            if (g_pb[i].x + 6 >= g_en[e].x && g_pb[i].x <= g_en[e].x + ew &&
                g_pb[i].y + 6 >= g_en[e].y && g_pb[i].y <= g_en[e].y + 15u) {
                g_pb[i].active = 0;
                g_en[e].flash = 4;
                if (g_en[e].hp > 1) {
                    g_en[e].hp--;
                } else {
                    g_en[e].active = 0;
                    spawn_exp(g_en[e].x, g_en[e].y);
                    if (g_en[e].kind == EK_BOMBER) {
                        spawn_exp(g_en[e].x + 16, g_en[e].y);
                        g_score += 500;
                        sfx_explode(1);
                    } else if (g_en[e].kind == EK_RED) {
                        g_score += 150;
                        sfx_explode(0);
                        g_red_killed++;
                        if (g_red_killed >= g_red_alive && g_red_alive > 0) {
                            g_pow_active = 1;
                            g_pow_x = g_en[e].x;
                            g_pow_y = g_en[e].y;
                            g_red_alive = 0;
                            sfx_pow();
                        }
                    } else {
                        g_score += 100;
                        sfx_explode(0);
                    }
                    update_hud_values();
                }
                break;
            }
        }

        /* Hit Giant Boss AYAKO (64x16 bounding box) */
        if (g_pb[i].active && g_boss_active) {
            if (g_pb[i].x + 6 >= g_boss_x && g_pb[i].x <= g_boss_x + 62u &&
                g_pb[i].y + 6 >= g_boss_y && g_pb[i].y <= g_boss_y + 16u) {
                g_pb[i].active = 0;
                g_boss_flash = 4;
                if (g_boss_hp > 1) {
                    g_boss_hp--;
                    g_score += 20;
                } else {
                    /* Boss destroyed! */
                    g_boss_active = 0;
                    g_score += 2000;
                    spawn_exp(g_boss_x + 0,  g_boss_y);
                    spawn_exp(g_boss_x + 20, g_boss_y);
                    spawn_exp(g_boss_x + 40, g_boss_y);
                    spawn_exp(g_boss_x + 24, g_boss_y + 12);
                    sfx_explode(1);
                    update_hud_values();
                    g_state = ST_STAGE_CLR;
                    g_state_timer = 130;
                    jes_bg_print(MAP_BG0, 9,  10, "STAGE CLEAR!", (uint8_t)(BG_PAL(4) | BG_HI_PRIO));
                    jes_bg_print(MAP_BG0, 7,  12, "BONUS +1000 PTS", (uint8_t)(BG_PAL(0) | BG_HI_PRIO));
                    g_score += 1000;
                    update_hud_values();
                }
            }
        }
    }

    /* Update Enemies */
    for (uint8_t e = 0; e < MAX_ENEMIES; e++) {
        if (!g_en[e].active) continue;
        g_en[e].timer++;
        if (g_en[e].flash > 0) g_en[e].flash--;

        if (g_en[e].kind == EK_ZERO) {
            if ((g_en[e].timer & 31u) == 16u) g_en[e].vx = (g_en[e].x < g_px) ? 1 : -1;
            if ((g_en[e].timer == 38u || g_en[e].timer == 82u) && g_en[e].y < 160u) {
                fire_aimed_at_player(g_en[e].x, g_en[e].y, 2);
            }
        } else if (g_en[e].kind == EK_RED) {
            if (g_en[e].timer == 40u) g_en[e].vy = -1;
            if (g_en[e].timer == 72u) g_en[e].vy =  2;
            if (g_en[e].timer == 30u) fire_aimed_at_player(g_en[e].x, g_en[e].y, 2);
        } else if (g_en[e].kind == EK_BOMBER) {
            if ((g_en[e].timer & 31u) == 0u) {
                spawn_ebullet(g_en[e].x + 12, g_en[e].y + 14, -1, 2);
                spawn_ebullet(g_en[e].x + 12, g_en[e].y + 14,  0, 3);
                spawn_ebullet(g_en[e].x + 12, g_en[e].y + 14,  1, 2);
            }
            if (g_en[e].x < 16) g_en[e].vx = 1;
            if (g_en[e].x > 208) g_en[e].vx = -1;
        }

        int16_t nx = (int16_t)g_en[e].x + g_en[e].vx;
        int16_t ny = (int16_t)g_en[e].y + g_en[e].vy;
        if (ny > 236 || ny < 2 || nx < 2 || nx > 246) {
            g_en[e].active = 0;
            continue;
        }
        g_en[e].x = (uint8_t)nx;
        g_en[e].y = (uint8_t)ny;

        /* Collision with Player */
        uint8_t ew = (g_en[e].kind == EK_BOMBER) ? 28u : 13u;
        if (g_px + 12 >= g_en[e].x && g_px + 3 <= g_en[e].x + ew &&
            g_py + 12 >= g_en[e].y && g_py + 3 <= g_en[e].y + 13u) {
            hit_player();
        }
    }

    /* Update Stage Boss AYAKO */
    if (g_boss_active) {
        g_boss_timer++;
        if (g_boss_flash > 0) g_boss_flash--;
        if (g_boss_y < 44) {
            if (g_boss_timer & 1u) g_boss_y++;
        } else {
            int16_t bx = (int16_t)g_boss_x + g_boss_vx;
            if (bx <= 16)  { bx = 16;  g_boss_vx =  1; }
            if (bx >= 176) { bx = 176; g_boss_vx = -1; }
            g_boss_x = (uint8_t)bx;

            if ((g_boss_timer & 31u) == 0u) {
                spawn_ebullet(g_boss_x + 8,  g_boss_y + 14, -1, 2);
                spawn_ebullet(g_boss_x + 28, g_boss_y + 16,  0, 3);
                spawn_ebullet(g_boss_x + 50, g_boss_y + 14,  1, 2);
            } else if ((g_boss_timer & 31u) == 16u) {
                fire_aimed_at_player(g_boss_x + 28, g_boss_y + 12, 2);
            }
        }
    }

    /* Update Enemy Bullets */
    for (uint8_t i = 0; i < MAX_EBULLETS; i++) {
        if (!g_eb[i].active) continue;
        int16_t nx = (int16_t)g_eb[i].x + g_eb[i].vx;
        int16_t ny = (int16_t)g_eb[i].y + g_eb[i].vy;
        if (nx < 2 || nx > 250 || ny < 16 || ny > 236) {
            g_eb[i].active = 0;
            continue;
        }
        g_eb[i].x = (uint8_t)nx;
        g_eb[i].y = (uint8_t)ny;

        if (g_eb[i].x + 5 >= g_px + 4 && g_eb[i].x <= g_px + 12 &&
            g_eb[i].y + 5 >= g_py + 4 && g_eb[i].y <= g_py + 12) {
            g_eb[i].active = 0;
            hit_player();
        }
    }

    /* Update POW Pickup */
    if (g_pow_active) {
        if (g_frame & 1u) g_pow_y++;
        if (g_pow_y > 234) {
            g_pow_active = 0;
        } else if (g_pow_x + 14 >= g_px && g_pow_x <= g_px + 14 &&
                   g_pow_y + 14 >= g_py && g_pow_y <= g_py + 14) {
            g_pow_active = 0;
            g_score += 500;
            if (g_weapon < 2) g_weapon++;
            else if (!g_wingmen) g_wingmen = 1;
            else if (g_rolls < 5) g_rolls++;
            sfx_pow();
            update_hud_values();
        }
    }

    /* Update Explosions */
    for (uint8_t i = 0; i < MAX_EXPS; i++) {
        if (g_ex[i].active) {
            if (--g_ex[i].timer == 0) g_ex[i].active = 0;
        }
    }
}

/* --- Render 128 Hardware Sprites into Shadow OAM ($C000) --- */

static void render_sprites(void) {
    uint8_t s = 0;

    /* 1. Player P-38 + Wingmen */
    if (g_state == ST_PLAY || g_state == ST_TAKEOFF || g_state == ST_STAGE_CLR || g_state == ST_TITLE) {
        bool blink_hide = (g_invuln > 0) && ((g_frame & 4u) != 0);
        if (!blink_hide) {
            uint8_t tile = SPR_P38_MID;
            uint8_t attr = (uint8_t)(SPR_16X16 | SPR_PAL(0));
            if (g_roll_timer > 0) {
                tile = SPR_P38_ROLL;
                if ((g_roll_timer & 8u) != 0) attr |= SPR_VFLIP;
            } else if (g_pbank < 0) {
                tile = SPR_P38_BANK;
            } else if (g_pbank > 0) {
                tile = SPR_P38_BANK;
                attr |= SPR_HFLIP;
            }
            jes_spr_set(s++, g_px, g_py, tile, attr);

            if (g_wingmen && g_roll_timer == 0) {
                if (g_px > 18)  jes_spr_set(s++, g_px - 16, g_py + 4, SPR_WINGMAN, (uint8_t)(SPR_16X16 | SPR_PAL(7)));
                if (g_px < 224) jes_spr_set(s++, g_px + 16, g_py + 4, SPR_WINGMAN, (uint8_t)(SPR_16X16 | SPR_PAL(7)));
            }
        }
    }

    /* 2. Explosions (drawn high priority) */
    for (uint8_t i = 0; i < MAX_EXPS && s < 120; i++) {
        if (!g_ex[i].active) continue;
        uint8_t et = (g_ex[i].timer > 12) ? SPR_EXP0 : (g_ex[i].timer > 6) ? SPR_EXP1 : SPR_EXP2;
        jes_spr_set(s++, g_ex[i].x, g_ex[i].y, et, (uint8_t)(SPR_16X16 | SPR_PAL(5)));
    }

    /* 3. POW Emblem */
    if (g_pow_active && s < 120) {
        uint8_t pa = (g_frame & 8u) ? SPR_PAL(4) : SPR_PAL(6);
        jes_spr_set(s++, g_pow_x, g_pow_y, SPR_POW, (uint8_t)(SPR_16X16 | pa));
    }

    /* 4. Enemy Bullets */
    for (uint8_t i = 0; i < MAX_EBULLETS && s < 120; i++) {
        if (!g_eb[i].active) continue;
        jes_spr_set(s++, g_eb[i].x, g_eb[i].y, SPR_EBULLET, SPR_PAL(4));
    }

    /* 5. Player Bullets */
    for (uint8_t i = 0; i < MAX_PBULLETS && s < 120; i++) {
        if (!g_pb[i].active) continue;
        jes_spr_set(s++, g_pb[i].x, g_pb[i].y,
                    g_pb[i].kind ? SPR_PSPREAD : SPR_PBULLET, SPR_PAL(4));
    }

    /* 6. Enemies */
    for (uint8_t e = 0; e < MAX_ENEMIES && s < 118; e++) {
        if (!g_en[e].active) continue;
        uint8_t pal = g_en[e].flash ? SPR_PAL(6)
                    : (g_en[e].kind == EK_RED) ? SPR_PAL(2) : SPR_PAL(1);
        if (g_en[e].kind == EK_BOMBER) {
            jes_spr_set(s++, g_en[e].x,      g_en[e].y, SPR_BOMBER_L, (uint8_t)(SPR_16X16 | pal));
            jes_spr_set(s++, g_en[e].x + 16, g_en[e].y, SPR_BOMBER_R, (uint8_t)(SPR_16X16 | pal));
        } else {
            jes_spr_set(s++, g_en[e].x, g_en[e].y, SPR_ZERO, (uint8_t)(SPR_16X16 | pal));
        }
    }

    /* 7. Giant Flying-Wing Boss "AYAKO" (4 x 16x16 sprites = 64x16 armored wing!) */
    if (g_boss_active && s < 120) {
        uint8_t bp = g_boss_flash ? SPR_PAL(6) : SPR_PAL(3);
        jes_spr_set(s++, g_boss_x + 0,  g_boss_y, SPR_BOSS_WING, (uint8_t)(SPR_16X16 | bp));
        jes_spr_set(s++, g_boss_x + 16, g_boss_y, SPR_BOSS_CORE, (uint8_t)(SPR_16X16 | bp));
        jes_spr_set(s++, g_boss_x + 32, g_boss_y, SPR_BOSS_CORE, (uint8_t)(SPR_16X16 | bp | SPR_HFLIP));
        jes_spr_set(s++, g_boss_x + 48, g_boss_y, SPR_BOSS_WING, (uint8_t)(SPR_16X16 | bp | SPR_HFLIP));
    }

    /* Hide remaining sprites */
    while (s < 128) {
        jes_spr_hide(s++);
    }
    jes_oam_commit();
}

void main(void) {
    jes_audio_silence_all();
    jes_dma_palette(PACIFIC_PALETTES);
    build_ocean_world();
    draw_hud();

    /* Enable BG0 + BG1 + 128 Sprites with SPR_BANK_HI (tiles 512..1023) */
    P_JPU_CTRL = (uint8_t)(JPU_BG0_EN | JPU_BG1_EN | JPU_SPR_EN | JPU_SPR_BANK_HI);
    jes_bg0_scroll(0, 0);
    jes_bg1_scroll(0, 0);

    g_hiscore = 1000;
    g_score = 0;
    g_stage = 1;
    g_lives = 3;
    g_rolls = 3;
    g_px = 120;
    g_py = 166;
    g_state = ST_TITLE;
    draw_title_screen();
    update_hud_values();

    for (;;) {
        jes_wait_vblank();
        g_frame++;

        uint8_t pad = P_PAD0_LO;
        uint8_t pressed = (uint8_t)(pad & (uint8_t)(~g_prev_pad));
        g_prev_pad = pad;

        if (g_state == ST_TITLE) {
            g_bg1_y = (g_bg1_y - 1u) & 511u;
            jes_bg1_scroll(0, g_bg1_y);
            /* Demo P-38 gently patrols title sky */
            g_px = (uint8_t)(120 + ((g_frame & 64u) ? (32 - (g_frame & 63u)) : ((g_frame & 63u) - 32)));
            g_py = 164;
            if (pressed & (BTN_START | BTN_A)) {
                jes_rng_state ^= g_frame;
                start_new_game();
            }
        } else if (g_state == ST_TAKEOFF) {
            g_bg1_y = (g_bg1_y - 1u) & 511u;
            jes_bg1_scroll(0, g_bg1_y);
            if (g_py > 172 && (g_frame & 1u)) g_py--;
            if (--g_state_timer == 0) {
                clear_center_text();
                g_state = ST_PLAY;
            }
        } else if (g_state == ST_PLAY) {
            step_play(pad, pressed);
        } else if (g_state == ST_STAGE_CLR) {
            g_bg1_y = (g_bg1_y - 2u) & 511u;
            jes_bg1_scroll(0, g_bg1_y);
            if (g_py > 32) g_py -= 2;
            for (uint8_t i = 0; i < MAX_EXPS; i++) {
                if (g_ex[i].active && --g_ex[i].timer == 0) g_ex[i].active = 0;
            }
            if (--g_state_timer == 0) {
                start_stage((uint8_t)(g_stage + 1u));
            }
        } else if (g_state == ST_GAMEOVER) {
            g_bg1_y = (g_bg1_y - 1u) & 511u;
            jes_bg1_scroll(0, g_bg1_y);
            for (uint8_t i = 0; i < MAX_EXPS; i++) {
                if (g_ex[i].active && --g_ex[i].timer == 0) g_ex[i].active = 0;
            }
            if (g_state_timer > 0) g_state_timer--;
            if (g_state_timer == 0 && (pressed & (BTN_START | BTN_A))) {
                start_new_game();
            }
        }

        update_audio();
        render_sprites();
    }
}
