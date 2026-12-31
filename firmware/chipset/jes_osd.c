#include "jes_osd.h"
#include <stdio.h>
#include <string.h>

/* Minimal 5x7 pixel OSD font shared across desktop simulator and RP2350B HDMI */
static const uint8_t k_osd_font5x7[64][7] = {
    [' ' - 32] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    ['(' - 32] = {0x04,0x08,0x10,0x10,0x10,0x08,0x04},
    [')' - 32] = {0x10,0x08,0x04,0x04,0x04,0x08,0x10},
    ['+' - 32] = {0x00,0x04,0x04,0x1F,0x04,0x04,0x00},
    ['-' - 32] = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00},
    ['%' - 32] = {0x18,0x19,0x02,0x04,0x08,0x13,0x03},
    ['.' - 32] = {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C},
    ['/' - 32] = {0x01,0x02,0x04,0x08,0x10,0x00,0x00},
    ['0' - 32] = {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},
    ['1' - 32] = {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    ['2' - 32] = {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F},
    ['3' - 32] = {0x1F,0x02,0x04,0x06,0x01,0x11,0x0E},
    ['4' - 32] = {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},
    ['5' - 32] = {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    ['6' - 32] = {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},
    ['7' - 32] = {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    ['8' - 32] = {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
    ['9' - 32] = {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
    [':' - 32] = {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00},
    ['>' - 32] = {0x10,0x08,0x04,0x02,0x04,0x08,0x10},
    ['A' - 32] = {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['B' - 32] = {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    ['C' - 32] = {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
    ['D' - 32] = {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
    ['E' - 32] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
    ['F' - 32] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    ['G' - 32] = {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},
    ['H' - 32] = {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['I' - 32] = {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
    ['J' - 32] = {0x07,0x02,0x02,0x02,0x12,0x12,0x0C},
    ['K' - 32] = {0x11,0x12,0x14,0x18,0x14,0x12,0x11},
    ['L' - 32] = {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    ['M' - 32] = {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},
    ['N' - 32] = {0x11,0x19,0x15,0x13,0x11,0x11,0x11},
    ['O' - 32] = {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['P' - 32] = {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    ['Q' - 32] = {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},
    ['R' - 32] = {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    ['S' - 32] = {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
    ['T' - 32] = {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    ['U' - 32] = {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['V' - 32] = {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
    ['W' - 32] = {0x11,0x11,0x11,0x15,0x15,0x1B,0x11},
    ['X' - 32] = {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    ['Y' - 32] = {0x11,0x11,0x0A,0x04,0x04,0x04,0x04},
    ['Z' - 32] = {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
};

void jes_osd_init(jes_osd_state_t *osd, bool is_hardware) {
    memset(osd, 0, sizeof(*osd));
    osd->is_hardware = is_hardware;
    osd->active_rom_idx = -1;
}

int jes_osd_item_count(const jes_osd_state_t *osd) {
    return osd->is_hardware ? 7 : 6;
}

jes_osd_action_t jes_osd_select_current(const jes_osd_state_t *osd) {
    if (osd->is_hardware) {
        switch (osd->cursor) {
            case 0: return JES_OSD_ACT_RESUME;
            case 1: return JES_OSD_ACT_RETURN_OR_RESCAN;
            case 2: return JES_OSD_ACT_LOAD_CART;
            case 3: return JES_OSD_ACT_SOFT_RESET;
            case 4: return JES_OSD_ACT_SAVE_WRAM;
            case 5: return JES_OSD_ACT_TOGGLE_ASPECT;
            case 6: return JES_OSD_ACT_BT_PAIR_OR_QUIT;
            default: return JES_OSD_ACT_NONE;
        }
    } else {
        switch (osd->cursor) {
            case 0: return JES_OSD_ACT_RESUME;
            case 1: return JES_OSD_ACT_RETURN_OR_RESCAN;
            case 2: return JES_OSD_ACT_SOFT_RESET;
            case 3: return JES_OSD_ACT_SAVE_WRAM;
            case 4: return JES_OSD_ACT_TOGGLE_ASPECT;
            case 5: return JES_OSD_ACT_BT_PAIR_OR_QUIT;
            default: return JES_OSD_ACT_NONE;
        }
    }
}

jes_osd_action_t jes_osd_handle_buttons(jes_osd_state_t *osd, uint16_t buttons) {
    uint16_t rising = (uint16_t)(buttons & (uint16_t)(~osd->prev_buttons));
    osd->prev_buttons = buttons;
    if (!osd->open) return JES_OSD_ACT_NONE;

    int count = jes_osd_item_count(osd);
    if (rising & JES_BTN_UP) {
        osd->cursor = (osd->cursor + count - 1) % count;
    } else if (rising & JES_BTN_DOWN) {
        osd->cursor = (osd->cursor + 1) % count;
    } else if (rising & JES_BTN_B) {
        osd->open = false;
        return JES_OSD_ACT_RESUME;
    } else if (rising & (JES_BTN_A | JES_BTN_START)) {
        return jes_osd_select_current(osd);
    }
    return JES_OSD_ACT_NONE;
}

static inline uint16_t argb_to_rgb565(uint32_t c) {
    return (uint16_t)((((c >> 19) & 0x1Fu) << 11) |
                      (((c >> 10) & 0x3Fu) << 5)  |
                      (((c >> 3)  & 0x1Fu)));
}

static void draw_pixel(uint32_t *fb32, uint16_t *fb16, int x, int y, uint32_t color) {
    if (x < 0 || x >= JES_SCREEN_W || y < 0 || y >= JES_SCREEN_H) return;
    if (fb32) fb32[y * JES_SCREEN_W + x] = color;
    if (fb16) fb16[y * JES_SCREEN_W + x] = argb_to_rgb565(color);
}

static void draw_text(uint32_t *fb32, uint16_t *fb16, int x, int y, const char *s, uint32_t color) {
    for (; *s; s++, x += 6) {
        char c = *s;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c < 32 || c >= 96) continue;
        const uint8_t *glyph = k_osd_font5x7[c - 32];
        for (int r = 0; r < 7; r++) {
            uint8_t bits = glyph[r];
            for (int col = 0; col < 5; col++) {
                if (bits & (0x10u >> col)) {
                    draw_pixel(fb32, fb16, x + col, y + r, color);
                }
            }
        }
    }
}

static void render_osd_common(const jes_osd_state_t *osd,
                              const jes_system_t *sys,
                              uint32_t *fb32,
                              uint16_t *fb16) {
    for (int y = 0; y < JES_SCREEN_H; y++) {
        uint32_t bg = (y < 28 || y >= 216) ? 0xFF0B152Cu : 0xFF060B18u;
        for (int x = 0; x < JES_SCREEN_W; x++) {
            draw_pixel(fb32, fb16, x, y, bg);
        }
    }
    for (int x = 0; x < JES_SCREEN_W; x++) {
        draw_pixel(fb32, fb16, x, 28,  0xFF38B8F8u);
        draw_pixel(fb32, fb16, x, 215, 0xFF244C78u);
    }

    draw_text(fb32, fb16, 16, 10, "JES HARDWARE SYSTEM MENU", 0xFF48D8FFu);

    bool turbo = sys->native_unlocked && ((sys->sys_ctrl & JES_SYS_TURBO_3M58) != 0);
    const char *cpu_banner = turbo ? "CPU: W65C02S 3.58MHZ (HALTED)" : "CPU: W65C02S 1.79MHZ (HALTED)";
    const char *vid_banner = (sys->native_unlocked && (sys->sys_ctrl & JES_SYS_JPU_EN))
                           ? "VIDEO: 9-BIT RGB333 (512 COL)"
                           : "VIDEO: 8-BIT NES 2C02 PPU";
    if (sys->cpu_mode == JES_CPU_MODE_Z80_SBC) {
        cpu_banner = "CPU: Z84C00 Z80 4.00MHZ (SBC)";
        vid_banner = "VIDEO: HDMI 42X29 CRT TERM";
    } else if (sys->cpu_mode == JES_CPU_MODE_MICRONIX) {
        cpu_banner = "CPU: Z84C00 Z80 4.00MHZ (MNX)";
        vid_banner = "VIDEO: HDMI 80X24 CRT TERM";
    } else if (sys->cpu_mode == JES_CPU_MODE_SMS) {
        cpu_banner = "CPU: Z84C00 Z80 3.58MHZ (SMS)";
        vid_banner = "VIDEO: SEGA 315-5124 VDP (64C)";
    } else if (sys->cpu_mode == JES_CPU_MODE_Z80_SOLO) {
        cpu_banner = "CPU: Z84C00 Z80 4.00MHZ (HALTED)";
    } else if ((sys->z80_ctrl & JES_Z80_RUN) != 0) {
        cpu_banner = "CPU: DUAL 65C02 + Z80 (HALTED)";
    }
    draw_text(fb32, fb16, 16, 33, cpu_banner, 0xFF98B4D0u);
    draw_text(fb32, fb16, 16, 42, vid_banner, 0xFF98B4D0u);

    if (osd->is_hardware && osd->notice) {
        draw_text(fb32, fb16, 16, 51, osd->notice, 0xFFFFB420u);
    } else if (osd->is_hardware && osd->frame_us != 0u) {
        /* A frame of the picture is 16667 us. When a game frame needs less, the console waits for the next one. */
        const uint32_t frame = 16667u;
        char line[64];
        uint32_t game = (osd->frame_us <= frame) ? 100u : frame * 100u / osd->frame_us;
        uint32_t used = (osd->frame_us < 160000u) ? (osd->frame_us * 100u + frame / 2u) / frame : 999u;
        snprintf(line, sizeof(line), "SPEED %u%%  CPU %u%%  TIME USED %u%%", (unsigned)game, (unsigned)osd->cpu_percent,
                 (unsigned)used);
        draw_text(fb32, fb16, 16, 51, line, (game == 100u) ? 0xFF98B4D0u : 0xFFFFB420u);
    }

    const char *items[JES_OSD_MAX_ITEMS];
    int count = jes_osd_item_count(osd);

    if (osd->is_hardware) {
        items[0] = (osd->active_rom_idx >= 0) ? "RESUME GAME" : "BACK TO ROM SELECTOR";
        items[1] = osd->save_failed ? "LEAVE WITHOUT SAVING"
                 : (osd->active_rom_idx >= 0) ? "RETURN TO ROM SELECTOR" : "RESCAN MICROSD (/ROMS)";
        items[2] = osd->dock_present ? "LOAD CARTRIDGE (J-ACC READY)" : "LOAD CARTRIDGE (NO DOCK)";
        items[3] = "SOFT RESET";
        items[4] = "SAVE WRAM (.SAV)";
        items[5] = osd->wide_4_3 ? "TV ASPECT: 4:3 CRT STRETCH" : "TV ASPECT: 1:1 PIXEL EXACT";
        items[6] = osd->bt_pairing ? "BLUETOOTH: PAIRING ACTIVE" : "PAIR BLUETOOTH CONTROLLER";
    } else {
        items[0] = (osd->active_rom_idx >= 0) ? "RESUME GAME" : "BACK TO ROM SELECTOR";
        items[1] = (osd->active_rom_idx >= 0) ? "RETURN TO ROM SELECTOR" : "RESCAN MICROSD (/ROMS)";
        items[2] = "SOFT RESET";
        items[3] = "SAVE WRAM (.SAV)";
        items[4] = osd->wide_4_3 ? "TV ASPECT: 4:3 CRT STRETCH" : "TV ASPECT: 1:1 PIXEL EXACT";
        items[5] = "QUIT SIMULATOR";
    }

    int row_step = osd->is_hardware ? 19 : 20;
    int start_y  = osd->is_hardware ? 66 : 76;

    for (int i = 0; i < count; i++) {
        bool sel = (osd->cursor == i);
        int iy = start_y + i * row_step;
        if (sel) {
            for (int ry = iy - 3; ry < iy + 10; ry++) {
                for (int rx = 16; rx < 240; rx++) {
                    draw_pixel(fb32, fb16, rx, ry, 0xFF14284Cu);
                }
            }
            draw_text(fb32, fb16, 22, iy, ">", 0xFFFFB420u);
        }
        draw_text(fb32, fb16, 34, iy, items[i], sel ? 0xFFFFE860u : 0xFFE0E8F0u);
    }

    if (osd->is_hardware && osd->status) {
        draw_text(fb32, fb16, 16, 202, osd->status, 0xFF98B4D0u);
    }

    const char *footer = osd->is_hardware
        ? "UP/DN:MOVE  A:OK  B/HOME:EXIT"
        : "UP/DN:SELECT  ENTER:OK  ESC:EXIT";
    draw_text(fb32, fb16, 16, 224, footer, 0xFF48D8FFu);
}

void jes_osd_render_argb(const jes_osd_state_t *osd, const jes_system_t *sys, uint32_t *fb_256x240) {
    render_osd_common(osd, sys, fb_256x240, NULL);
}

void jes_osd_render_rgb565(const jes_osd_state_t *osd, const jes_system_t *sys, uint16_t *fb_256x240) {
    render_osd_common(osd, sys, NULL, fb_256x240);
}
