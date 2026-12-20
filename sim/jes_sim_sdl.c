/*
 * Joki Entertainment System (JES) — Phase 0 Desktop Console Simulator (SDL2)
 *
 * Links the exact production C chipset (firmware/chipset/jes_chipset.c) with
 * the W65C02S core, virtual microSD folder (sdcard/roms/), 48 kHz stereo HDMI
 * audio stream, Bluetooth/USB SDL_GameController input, and static-clock
 * Home-button OSD overlay.
 */

#include <SDL.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "../firmware/chipset/cpu_65c02.h"
#include "../firmware/chipset/cpu_z80.h"
#include "../firmware/chipset/jes_bios_rom.h"
#include "../firmware/chipset/jes_chipset.h"
#include "../firmware/chipset/jes_osd.h"

typedef struct {
    jes_system_t sys;
    cpu_65c02_t  cpu;
    cpu_z80_t    z80;
    uint8_t     *prg_arena;
    uint8_t     *chr_arena;

    char         rom_dir_path[512];
    char         saves_dir_path[512];
    char         rom_full_paths[JES_MAX_ROMS][512];
    int          active_rom_idx; /* -1 when running Boot BIOS */

    bool         pending_launch;
    uint8_t      pending_rom_idx;

    jes_osd_state_t osd;
    bool         audio_muted;
    SDL_AudioDeviceID aud_dev;
    uint8_t      reset_chord_frames;
    bool         running;
} sim_app_t;

static void clear_and_prime_audio(sim_app_t *app) {
    if (!app->aud_dev) return;
    SDL_ClearQueuedAudio(app->aud_dev);
    /* Pre-prime 2 silent frames (~33ms) so CoreAudio never underruns on frame 1! */
    int16_t silence[(JES_AUDIO_RATE / 60) * 2 * 2];
    memset(silence, 0, sizeof(silence));
    SDL_QueueAudio(app->aud_dev, silence, sizeof(silence));
}

static int cmp_rom_entries(const void *a, const void *b) {
    const char *pa = (const char *)a;
    const char *pb = (const char *)b;
    return strcasecmp(pa, pb);
}

static void save_active_wram(sim_app_t *app) {
    if (app->sys.cpu_mode == JES_CPU_MODE_Z80_SBC ||
        app->sys.cpu_mode == JES_CPU_MODE_TI85) return;
    if (app->active_rom_idx < 0 || app->active_rom_idx >= app->sys.bios_rom_count) return;
    mkdir(app->saves_dir_path, 0755);
    char sav_path[600];
    snprintf(sav_path, sizeof(sav_path), "%s/%s.sav",
             app->saves_dir_path, app->sys.rom_dir[app->active_rom_idx].title);
    FILE *f = fopen(sav_path, "wb");
    if (f) {
        fwrite(app->sys.wram, 1, 8192, f);
        fclose(f);
    }
}

static void load_active_wram(sim_app_t *app) {
    if (app->active_rom_idx < 0 || app->active_rom_idx >= app->sys.bios_rom_count) return;
    char sav_path[600];
    snprintf(sav_path, sizeof(sav_path), "%s/%s.sav",
             app->saves_dir_path, app->sys.rom_dir[app->active_rom_idx].title);
    FILE *f = fopen(sav_path, "rb");
    if (f) {
        size_t n = fread(app->sys.wram, 1, 8192, f);
        (void)n;
        fclose(f);
    }
}

static void scan_sdcard_roms(sim_app_t *app) {
    app->sys.bios_rom_count = 0;
    DIR *d = opendir(app->rom_dir_path);
    if (!d) return;

    char names[JES_MAX_ROMS][256];
    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && count < JES_MAX_ROMS) {
        if (ent->d_name[0] == '.') continue; /* Ignore '.' '..' and macOS '._*' AppleDouble files */
        const char *dot = strrchr(ent->d_name, '.');
        if (!dot) continue;
        if (strcasecmp(dot, ".jes") == 0 || strcasecmp(dot, ".jez") == 0 ||
            strcasecmp(dot, ".nes") == 0 || strcasecmp(dot, ".sms") == 0 ||
            strcasecmp(dot, ".z80") == 0 || strcasecmp(dot, ".sbc") == 0 ||
            strcasecmp(dot, ".85r") == 0 || strcasecmp(dot, ".ti85") == 0) {
            snprintf(names[count], sizeof(names[count]), "%s", ent->d_name);
            count++;
        }
    }
    closedir(d);

    /* Sort alphabetically with .jes native games grouped cleanly */
    qsort(names, (size_t)count, sizeof(names[0]), cmp_rom_entries);

    for (int i = 0; i < count; i++) {
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", app->rom_dir_path, names[i]);
        FILE *f = fopen(full, "rb");
        if (!f) continue;
        uint8_t hdr[16] = {0};
        fseek(f, 0, SEEK_END);
        long fsize = ftell(f);
        fseek(f, 0, SEEK_SET);
        size_t n = fread(hdr, 1, 16, f);
        fclose(f);
        if (n < 16 || fsize < 16) continue;

        const char *dot = strrchr(names[i], '.');
        bool is_ti85_ext = (dot && (strcasecmp(dot, ".85r") == 0 || strcasecmp(dot, ".ti85") == 0) && fsize == 131072L);
        bool is_sbc_ext = (dot && (strcasecmp(dot, ".z80") == 0 || strcasecmp(dot, ".sbc") == 0 || strcasecmp(dot, ".cpm") == 0));
        bool is_sms_ext = (dot && strcasecmp(dot, ".sms") == 0);
        bool is_jes = (memcmp(hdr, "JES\x1A", 4) == 0);
        bool is_jez = (memcmp(hdr, "JEZ\x1A", 4) == 0);
        bool is_nes = (memcmp(hdr, "NES\x1A", 4) == 0);
        if (is_sbc_ext && fsize > (long)JES_MAX_PRG_SIZE) continue;
        if (!is_ti85_ext && !is_sbc_ext && !is_jes && !is_jez && !is_nes && !is_sms_ext) continue;

        uint8_t idx = app->sys.bios_rom_count++;
        snprintf(app->rom_full_paths[idx], sizeof(app->rom_full_paths[idx]), "%s", full);

        jes_dir_entry_t *de = &app->sys.rom_dir[idx];
        memset(de, 0, sizeof(*de));
        if (is_ti85_ext) {
            de->flags = JES_DIR_TI85;
        } else if (is_sbc_ext) {
            de->flags = JES_DIR_Z80_SBC;
        } else if (is_sms_ext) {
            de->flags = JES_DIR_SMS;
        } else if (is_jez) {
            de->flags = JES_DIR_NATIVE | JES_DIR_Z80_SOLO;
        } else if (is_jes) {
            de->flags = JES_DIR_NATIVE | ((hdr[8] & 0x08u) ? JES_DIR_DUAL_CPU : 0u);
        } else {
            de->flags = 0x00u;
        }
        bool native = (is_jes || is_jez);
        de->mapper_id = (native || is_sms_ext || is_sbc_ext || is_ti85_ext) ? 0 : (uint8_t)((hdr[7] & 0xF0u) | (hdr[6] >> 4));
        de->prg_banks8k = is_ti85_ext ? 16u
                        : is_sbc_ext ? (uint8_t)((fsize + 8191) / 8192)
                        : is_sms_ext ? 4u : (native ? hdr[5] : (uint8_t)(hdr[4] * 2u));
        de->chr_banks8k = (is_sms_ext || is_sbc_ext || is_ti85_ext) ? 0u : (native ? hdr[6] : hdr[5]);

        /* Strip file extension for clean TV menu title */
        snprintf(de->title, sizeof(de->title), "%s", names[i]);
        char *ext = strrchr(de->title, '.');
        if (ext) *ext = '\0';
    }
}

static void on_bios_launch_request(jes_system_t *sys, uint8_t rom_index, void *user_data) {
    (void)sys;
    sim_app_t *app = (sim_app_t *)user_data;
    if (rom_index < app->sys.bios_rom_count) {
        app->pending_launch = true;
        app->pending_rom_idx = rom_index;
    }
}

static void boot_to_bios_menu(sim_app_t *app) {
    save_active_wram(app);
    clear_and_prime_audio(app);
    app->active_rom_idx = -1;
    scan_sdcard_roms(app);
    jes_load_bios(&app->sys, k_jes_bios_rom, sizeof(k_jes_bios_rom));
    cpu_65c02_reset(&app->cpu, &app->sys);
    cpu_z80_reset(&app->z80);
}

static bool boot_rom_file(sim_app_t *app, const char *path, int dir_idx) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "Failed to open ROM: %s\n", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 16) {
        fclose(f);
        return false;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);

    const char *ext = strrchr(path, '.');
    bool is_ti85 = (rd == 131072u && ext &&
                    (strcasecmp(ext, ".85r") == 0 || strcasecmp(ext, ".ti85") == 0 ||
                     strcasecmp(ext, ".rom") == 0 || strcasecmp(ext, ".bin") == 0));
    bool is_sbc = (ext && (strcasecmp(ext, ".z80") == 0 || strcasecmp(ext, ".sbc") == 0));
    bool ok = is_ti85
        ? jes_load_ti85_rom(&app->sys, buf, rd)
        : is_sbc
            ? jes_load_z80_sbc_rom(&app->sys, buf, rd)
            : (ext && strcasecmp(ext, ".sms") == 0)
                ? jes_load_sms_rom(&app->sys, buf, rd)
                : jes_load_rom_image(&app->sys, buf, rd);
    free(buf);
    if (!ok) {
        fprintf(stderr, "Unsupported or corrupt ROM format: %s\n", path);
        return false;
    }

    app->active_rom_idx = dir_idx;
    clear_and_prime_audio(app);
    if (app->sys.cpu_mode != JES_CPU_MODE_Z80_SBC && app->sys.cpu_mode != JES_CPU_MODE_TI85) {
        memset(app->sys.wram, 0, sizeof(app->sys.wram));
        load_active_wram(app);
    }
    cpu_65c02_reset(&app->cpu, &app->sys);
    cpu_z80_reset(&app->z80);
    const char *mode_str = "65C02 1.79 MHz NES";
    const char *sys_tag  = app->sys.is_jes_rom ? "JES 9-BIT" : "NES 8-BIT";
    if (app->sys.cpu_mode == JES_CPU_MODE_TI85) {
        sys_tag  = "TI-85";
        mode_str = "Z84C00 Z80 6.00 MHz TI-85 Graphing Calculator";
    } else if (app->sys.cpu_mode == JES_CPU_MODE_Z80_SBC) {
        sys_tag  = "Z80 SBC";
        mode_str = "Z84C00 Z80 4.00 MHz RetroShield Computer";
    } else if (app->sys.cpu_mode == JES_CPU_MODE_SMS) {
        sys_tag  = "SEGA SMS";
        mode_str = "Z84C00 Z80 3.58 MHz Master System";
    } else if (app->sys.cpu_mode == JES_CPU_MODE_Z80_SOLO) {
        mode_str = "Z84C00 Z80 4.00 MHz Solo";
    } else if (app->sys.cpu_mode == JES_CPU_MODE_DUAL_COOP) {
        mode_str = "DUAL W65C02S 3.58 MHz + Z84C00 Z80 4.00 MHz";
    } else if (app->sys.sys_ctrl & JES_SYS_TURBO_3M58) {
        mode_str = "W65C02S 3.58 MHz Native";
    }
    printf("Launched [%s] %s (Mapper %u, PRG %u KB, Silicon: %s)\n",
           sys_tag,
           path,
           app->sys.mapper_id,
           app->sys.prg_rom_size / 1024u,
           mode_str);
    return true;
}

static void step_one_frame(sim_app_t *app, uint32_t *framebuf_256x240, int16_t *audio_out, size_t audio_frames) {
    jes_begin_frame(&app->sys);

    bool turbo = app->sys.native_unlocked && ((app->sys.sys_ctrl & JES_SYS_TURBO_3M58) != 0);
    const uint32_t cyc_6502_per_line = turbo ? 227u : 114u;
    const uint32_t tstates_z80_per_line = (app->sys.cpu_mode == JES_CPU_MODE_TI85) ? 382u
                                        : (app->sys.cpu_mode == JES_CPU_MODE_SMS)  ? 228u : 254u;

    for (uint16_t y = 0; y < 262; y++) {
        if (app->sys.cpu_mode == JES_CPU_MODE_TI85) {
            uint32_t z_acc = 0;
            while (z_acc < tstates_z80_per_line) {
                z_acc += cpu_z80_step(&app->z80, &app->sys);
            }
        } else if (app->sys.cpu_mode == JES_CPU_MODE_Z80_SBC) {
            uint32_t z_acc = 0;
            while (z_acc < tstates_z80_per_line) {
                z_acc += cpu_z80_step(&app->z80, &app->sys);
            }
        } else if (app->sys.cpu_mode == JES_CPU_MODE_SMS) {
            uint32_t z_acc = 0;
            while (z_acc < tstates_z80_per_line) {
                z_acc += cpu_z80_step(&app->z80, &app->sys);
            }
        } else if (app->sys.cpu_mode == JES_CPU_MODE_Z80_SOLO) {
            uint32_t z_acc = 0;
            while (z_acc < tstates_z80_per_line) {
                uint32_t ts = cpu_z80_step(&app->z80, &app->sys);
                z_acc += ts;
            }
            /* Normalize 4.00 MHz Z80 T-states (254) -> 1.79 MHz 2A03 APU ticks (114) */
            jes_audio_tick_cpu_cycles(&app->sys, 114u, false);
        } else {
            uint32_t acc = 0;
            while (acc < cyc_6502_per_line) {
                uint32_t c = cpu_65c02_step(&app->cpu, &app->sys);
                acc += c;
                jes_audio_tick_cpu_cycles(&app->sys, c, turbo);
                if (app->pending_launch) break;
            }
            if (app->pending_launch) break;

            /* Asymmetric Dual-CPU Co-Op slice: static-CMOS bus handoff to Z84C00! */
            if (app->sys.z80_ctrl & JES_Z80_RUN) {
                uint32_t z_acc = 0;
                while (z_acc < tstates_z80_per_line) {
                    uint32_t ts = cpu_z80_step(&app->z80, &app->sys);
                    z_acc += ts;
                }
            }
        }

        if (y < JES_SCREEN_H) {
            jes_render_scanline(&app->sys, y, &framebuf_256x240[y * JES_SCREEN_W]);
        }
        jes_end_scanline(&app->sys, y);
    }

    if (app->pending_launch) {
        app->pending_launch = false;
        boot_rom_file(app, app->rom_full_paths[app->pending_rom_idx], app->pending_rom_idx);
    }

    if (audio_out && audio_frames > 0) {
        if (app->audio_muted) {
            memset(audio_out, 0, audio_frames * 2 * sizeof(int16_t));
        } else {
            jes_audio_render_samples(&app->sys, audio_out, audio_frames, turbo);
        }
    }
}

/* --- Shared Hardware Home-Button OSD Overlay --- */
static void render_osd_overlay(sim_app_t *app, uint32_t *fb) {
    app->osd.active_rom_idx = app->active_rom_idx;
    jes_osd_render_argb(&app->osd, &app->sys, fb);
}

static void save_bmp_screenshot(const char *path, const uint32_t *fb) {
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormatFrom(
        (void *)fb, JES_SCREEN_W, JES_SCREEN_H, 32, JES_SCREEN_W * 4, SDL_PIXELFORMAT_ARGB8888
    );
    if (surf) {
        SDL_SaveBMP(surf, path);
        SDL_FreeSurface(surf);
    }
}

/* --- TI-85 Live Keyboard Matrix Polling & Headless Key Script Helper --- */
static void ti85_poll_sdl_keyboard(jes_system_t *sys, const uint8_t *ks) {
    jes_ti85_clear_keys(sys);
    bool shift = (ks[SDL_SCANCODE_LSHIFT] || ks[SDL_SCANCODE_RSHIFT]);

    /* BIT0 (col 0): Down, ENTER, (-), ., 0, F5 */
    if (ks[SDL_SCANCODE_DOWN])                                   jes_ti85_set_key(sys, 0, 0, true);
    if (ks[SDL_SCANCODE_RETURN] || ks[SDL_SCANCODE_KP_ENTER])    jes_ti85_set_key(sys, 0, 1, true);
    if (ks[SDL_SCANCODE_M] || ks[SDL_SCANCODE_RCTRL])            jes_ti85_set_key(sys, 0, 2, true);
    if (ks[SDL_SCANCODE_PERIOD] || ks[SDL_SCANCODE_KP_PERIOD])   jes_ti85_set_key(sys, 0, 3, true);
    if ((!shift && ks[SDL_SCANCODE_0]) || ks[SDL_SCANCODE_KP_0]) jes_ti85_set_key(sys, 0, 4, true);
    if (ks[SDL_SCANCODE_F5])                                     jes_ti85_set_key(sys, 0, 6, true);

    /* BIT1 (col 1): Left, +, 3, 2, 1, STO>, F4 */
    if (ks[SDL_SCANCODE_LEFT])                                   jes_ti85_set_key(sys, 1, 0, true);
    if (ks[SDL_SCANCODE_EQUALS] || ks[SDL_SCANCODE_KP_PLUS])     jes_ti85_set_key(sys, 1, 1, true);
    if (ks[SDL_SCANCODE_3] || ks[SDL_SCANCODE_KP_3])             jes_ti85_set_key(sys, 1, 2, true);
    if (ks[SDL_SCANCODE_2] || ks[SDL_SCANCODE_KP_2])             jes_ti85_set_key(sys, 1, 3, true);
    if (ks[SDL_SCANCODE_1] || ks[SDL_SCANCODE_KP_1])             jes_ti85_set_key(sys, 1, 4, true);
    if (ks[SDL_SCANCODE_TAB])                                    jes_ti85_set_key(sys, 1, 5, true);
    if (ks[SDL_SCANCODE_F4])                                     jes_ti85_set_key(sys, 1, 6, true);

    /* BIT2 (col 2): Right, -, 6, 5, 4, ',', F3 */
    if (ks[SDL_SCANCODE_RIGHT])                                  jes_ti85_set_key(sys, 2, 0, true);
    if (ks[SDL_SCANCODE_MINUS] || ks[SDL_SCANCODE_KP_MINUS])     jes_ti85_set_key(sys, 2, 1, true);
    if ((!shift && ks[SDL_SCANCODE_6]) || ks[SDL_SCANCODE_KP_6]) jes_ti85_set_key(sys, 2, 2, true);
    if (ks[SDL_SCANCODE_5] || ks[SDL_SCANCODE_KP_5])             jes_ti85_set_key(sys, 2, 3, true);
    if (ks[SDL_SCANCODE_4] || ks[SDL_SCANCODE_KP_4])             jes_ti85_set_key(sys, 2, 4, true);
    if (ks[SDL_SCANCODE_COMMA])                                  jes_ti85_set_key(sys, 2, 5, true);
    if (ks[SDL_SCANCODE_F3])                                     jes_ti85_set_key(sys, 2, 6, true);

    /* BIT3 (col 3): Up, *, 9, 8, 7, x^2, F2 */
    if (ks[SDL_SCANCODE_UP])                                     jes_ti85_set_key(sys, 3, 0, true);
    if ((shift && ks[SDL_SCANCODE_8]) || ks[SDL_SCANCODE_KP_MULTIPLY]) jes_ti85_set_key(sys, 3, 1, true);
    if ((!shift && ks[SDL_SCANCODE_9]) || ks[SDL_SCANCODE_KP_9]) jes_ti85_set_key(sys, 3, 2, true);
    if ((!shift && ks[SDL_SCANCODE_8]) || ks[SDL_SCANCODE_KP_8]) jes_ti85_set_key(sys, 3, 3, true);
    if (ks[SDL_SCANCODE_7] || ks[SDL_SCANCODE_KP_7])             jes_ti85_set_key(sys, 3, 4, true);
    if (ks[SDL_SCANCODE_SEMICOLON])                              jes_ti85_set_key(sys, 3, 5, true);
    if (ks[SDL_SCANCODE_F2])                                     jes_ti85_set_key(sys, 3, 6, true);

    /* BIT4 (col 4): /, ), (, EE, LN, F1 */
    if (ks[SDL_SCANCODE_SLASH] || ks[SDL_SCANCODE_KP_DIVIDE])    jes_ti85_set_key(sys, 4, 1, true);
    if (ks[SDL_SCANCODE_RIGHTBRACKET] || (shift && ks[SDL_SCANCODE_0])) jes_ti85_set_key(sys, 4, 2, true);
    if (ks[SDL_SCANCODE_LEFTBRACKET]  || (shift && ks[SDL_SCANCODE_9])) jes_ti85_set_key(sys, 4, 3, true);
    if (ks[SDL_SCANCODE_E])                                      jes_ti85_set_key(sys, 4, 4, true);
    if (ks[SDL_SCANCODE_L])                                      jes_ti85_set_key(sys, 4, 5, true);
    if (ks[SDL_SCANCODE_F1])                                     jes_ti85_set_key(sys, 4, 6, true);

    /* BIT5 (col 5): ^, TAN, COS, SIN, LOG, 2nd */
    if (ks[SDL_SCANCODE_P] || (shift && ks[SDL_SCANCODE_6]))     jes_ti85_set_key(sys, 5, 1, true);
    if (ks[SDL_SCANCODE_T])                                      jes_ti85_set_key(sys, 5, 2, true);
    if (ks[SDL_SCANCODE_C])                                      jes_ti85_set_key(sys, 5, 3, true);
    if (ks[SDL_SCANCODE_S])                                      jes_ti85_set_key(sys, 5, 4, true);
    if (ks[SDL_SCANCODE_G])                                      jes_ti85_set_key(sys, 5, 5, true);
    if (ks[SDL_SCANCODE_LALT] || ks[SDL_SCANCODE_RALT])          jes_ti85_set_key(sys, 5, 6, true);

    /* BIT6 (col 6): CLEAR, CUSTOM, PRGM, STAT, GRAPH, EXIT */
    if (ks[SDL_SCANCODE_DELETE] || ks[SDL_SCANCODE_K])           jes_ti85_set_key(sys, 6, 1, true);
    if (ks[SDL_SCANCODE_F9])                                     jes_ti85_set_key(sys, 6, 2, true);
    if (ks[SDL_SCANCODE_F8])                                     jes_ti85_set_key(sys, 6, 3, true);
    if (ks[SDL_SCANCODE_F7])                                     jes_ti85_set_key(sys, 6, 4, true);
    if (ks[SDL_SCANCODE_F6])                                     jes_ti85_set_key(sys, 6, 5, true);
    if (ks[SDL_SCANCODE_ESCAPE])                                 jes_ti85_set_key(sys, 6, 6, true);

    /* BIT7 (col 7): DEL, x-VAR, ALPHA, MORE */
    if (ks[SDL_SCANCODE_BACKSPACE])                              jes_ti85_set_key(sys, 7, 3, true);
    if (ks[SDL_SCANCODE_X])                                      jes_ti85_set_key(sys, 7, 4, true);
    if (ks[SDL_SCANCODE_CAPSLOCK] || ks[SDL_SCANCODE_APOSTROPHE]) jes_ti85_set_key(sys, 7, 5, true);
    if (ks[SDL_SCANCODE_GRAVE])                                  jes_ti85_set_key(sys, 7, 6, true);

    /* Separate [ON] interrupt line */
    if (ks[SDL_SCANCODE_Q])                                      jes_ti85_set_on(sys, true);
}

static bool ti85_press_named_key(jes_system_t *sys, const char *tok) {
    if (strcasecmp(tok, "ON") == 0)     { jes_ti85_set_on(sys, true); return true; }
    static const struct { const char *name; uint8_t col; uint8_t row; } k_map[] = {
        {"DOWN",0,0}, {"ENTER",0,1}, {"NEG",0,2}, {"(-)",0,2}, {"DOT",0,3}, {".",0,3}, {"0",0,4}, {"F5",0,6},
        {"LEFT",1,0}, {"PLUS",1,1},  {"+",1,1},   {"3",1,2},   {"2",1,3},   {"1",1,4}, {"STO",1,5}, {"F4",1,6},
        {"RIGHT",2,0},{"MINUS",2,1}, {"-",2,1},   {"6",2,2},   {"5",2,3},   {"4",2,4}, {"COMMA",2,5},{",",2,5},{"F3",2,6},
        {"UP",3,0},   {"MUL",3,1},   {"*",3,1},   {"9",3,2},   {"8",3,3},   {"7",3,4}, {"X2",3,5},  {"SQ",3,5},{"F2",3,6},
        {"DIV",4,1},  {"/",4,1},     {"RPAREN",4,2},{")",4,2}, {"LPAREN",4,3},{"(",4,3},{"EE",4,4}, {"LN",4,5},{"F1",4,6},
        {"POW",5,1},  {"^",5,1},     {"TAN",5,2}, {"COS",5,3}, {"SIN",5,4}, {"LOG",5,5},{"2ND",5,6},
        {"CLEAR",6,1},{"CUSTOM",6,2},{"PRGM",6,3},{"STAT",6,4},{"GRAPH",6,5},{"EXIT",6,6},
        {"DEL",7,3},  {"XVAR",7,4},  {"X",7,4},   {"ALPHA",7,5},{"MORE",7,6},
    };
    for (size_t i = 0; i < sizeof(k_map) / sizeof(k_map[0]); i++) {
        if (strcasecmp(tok, k_map[i].name) == 0) {
            jes_ti85_set_key(sys, k_map[i].col, k_map[i].row, true);
            return true;
        }
    }
    return false;
}

int main(int argc, char **argv) {
    sim_app_t *app = (sim_app_t *)calloc(1, sizeof(sim_app_t));
    uint8_t *prg_arena = (uint8_t *)malloc(JES_MAX_PRG_SIZE);
    uint8_t *chr_arena = (uint8_t *)malloc(JES_MAX_CHR_SIZE);
    jes_init(&app->sys, prg_arena, chr_arena);
    jes_osd_init(&app->osd, false);
    app->sys.launch_cb = on_bios_launch_request;
    app->sys.launch_user_data = app;

    snprintf(app->rom_dir_path, sizeof(app->rom_dir_path), "sdcard/roms");
    snprintf(app->saves_dir_path, sizeof(app->saves_dir_path), "sdcard/saves");

    const char *direct_rom = NULL;
    const char *dump_bmp = NULL;
    const char *type_str = NULL;
    const char *ti85_script = NULL;
    int headless_frames = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--romdir") == 0 && i + 1 < argc) {
            snprintf(app->rom_dir_path, sizeof(app->rom_dir_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--rom") == 0 && i + 1 < argc) {
            direct_rom = argv[++i];
        } else if (strcmp(argv[i], "--headless-frames") == 0 && i + 1 < argc) {
            headless_frames = atoi(argv[++i]);
        } else if ((strcmp(argv[i], "--dump-bmp") == 0 || strcmp(argv[i], "--screenshot") == 0) && i + 1 < argc) {
            dump_bmp = argv[++i];
        } else if (strcmp(argv[i], "--type") == 0 && i + 1 < argc) {
            type_str = argv[++i];
        } else if (strcmp(argv[i], "--ti85-script") == 0 && i + 1 < argc) {
            ti85_script = argv[++i];
        } else if (strcmp(argv[i], "--theme") == 0 && i + 1 < argc) {
            const char *th = argv[++i];
            if (strcasecmp(th, "green") == 0)      app->sys.sbc_term_theme = JES_TERM_THEME_GREEN;
            else if (strcasecmp(th, "navy") == 0)  app->sys.sbc_term_theme = JES_TERM_THEME_NAVY;
            else                                   app->sys.sbc_term_theme = JES_TERM_THEME_AMBER;
        } else if (argv[i][0] != '-' && !direct_rom) {
            direct_rom = argv[i];
        }
    }

    if (direct_rom) {
        scan_sdcard_roms(app);
        if (!boot_rom_file(app, direct_rom, -1)) return 1;
    } else {
        boot_to_bios_menu(app);
    }

    uint32_t framebuf[JES_SCREEN_W * JES_SCREEN_H];
    int16_t  audiobuf[1024 * 2];

    /* Headless verification / screenshot mode */
    if (headless_frames > 0 || ti85_script) {
        SDL_Init(0);
        app->sys.pad_buttons[0] = JES_BTN_CONNECTED;
        app->sys.kbd_connected = true;

        if (ti85_script && app->sys.cpu_mode == JES_CPU_MODE_TI85) {
            /* Step initial boot frames before executing comma-separated TI-85 key script */
            for (int f = 0; f < 16; f++) {
                step_one_frame(app, framebuf, audiobuf, JES_AUDIO_RATE / 60);
            }
            char sbuf[1024];
            snprintf(sbuf, sizeof(sbuf), "%s", ti85_script);
            char *savep = NULL;
            for (char *tok = strtok_r(sbuf, ",", &savep); tok; tok = strtok_r(NULL, ",", &savep)) {
                while (*tok == ' ') tok++;
                if (strncasecmp(tok, "WAIT", 4) == 0) {
                    int w = atoi(tok + 4);
                    if (w < 1) w = 1;
                    jes_ti85_clear_keys(&app->sys);
                    for (int f = 0; f < w; f++) {
                        step_one_frame(app, framebuf, audiobuf, JES_AUDIO_RATE / 60);
                    }
                } else {
                    /* Support key combos separated by ':' e.g. 2ND:UP or single key e.g. GRAPH */
                    jes_ti85_clear_keys(&app->sys);
                    char cbuf[64];
                    snprintf(cbuf, sizeof(cbuf), "%s", tok);
                    char *sp2 = NULL;
                    for (char *k = strtok_r(cbuf, ":", &sp2); k; k = strtok_r(NULL, ":", &sp2)) {
                        ti85_press_named_key(&app->sys, k);
                    }
                    for (int f = 0; f < 6; f++) {
                        step_one_frame(app, framebuf, audiobuf, JES_AUDIO_RATE / 60);
                    }
                    jes_ti85_clear_keys(&app->sys);
                    for (int f = 0; f < 10; f++) {
                        step_one_frame(app, framebuf, audiobuf, JES_AUDIO_RATE / 60);
                    }
                }
            }
            for (int f = 0; f < headless_frames; f++) {
                step_one_frame(app, framebuf, audiobuf, JES_AUDIO_RATE / 60);
            }
        } else {
            /* Unescape \r, \n, \b, \t in --type script */
            uint8_t type_buf[512];
            size_t  type_len = 0u, type_pos = 0u;
            if (type_str) {
                for (const char *p = type_str; *p && type_len < sizeof(type_buf); p++) {
                    if (*p == '\\' && p[1]) {
                        p++;
                        if (*p == 'r')      type_buf[type_len++] = '\r';
                        else if (*p == 'n') type_buf[type_len++] = '\n';
                        else if (*p == 'b') type_buf[type_len++] = '\b';
                        else if (*p == 't') type_buf[type_len++] = '\t';
                        else                type_buf[type_len++] = (uint8_t)*p;
                    } else {
                        type_buf[type_len++] = (uint8_t)*p;
                    }
                }
            }

            for (int f = 0; f < headless_frames; f++) {
                /* Drip typed characters smoothly starting after 8-frame boot banner */
                if (f >= 8 && type_pos < type_len && (f & 1) == 0) {
                    (void)jes_keyboard_push_ascii(&app->sys, type_buf[type_pos++]);
                }
                step_one_frame(app, framebuf, audiobuf, JES_AUDIO_RATE / 60);
            }
        }
        if (dump_bmp) {
            save_bmp_screenshot(dump_bmp, framebuf);
            printf("Wrote verification frame: %s\n", dump_bmp);
        }
        SDL_Quit();
        return 0;
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init error: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window *win = SDL_CreateWindow(
        "Joki Entertainment System (JES Phase 0) — 65C02 + Z80 + 9-Bit RGB333 + NES",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        JES_SCREEN_W * 3, JES_SCREEN_H * 3,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI
    );
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    SDL_RenderSetLogicalSize(ren, JES_SCREEN_W, JES_SCREEN_H);
    SDL_Texture *tex = SDL_CreateTexture(
        ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, JES_SCREEN_W, JES_SCREEN_H
    );

    SDL_AudioSpec want = {0}, have = {0};
    want.freq = JES_AUDIO_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512; /* Smaller than 1 frame (800 samples) -> zero frame-1 underrun! */
    SDL_AudioDeviceID aud = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    app->aud_dev = aud;
    if (aud) {
        clear_and_prime_audio(app);
        SDL_PauseAudioDevice(aud, 0);
    }

    SDL_GameController *pads[4] = {NULL, NULL, NULL, NULL};
    for (int i = 0, p = 0; i < SDL_NumJoysticks() && p < 4; i++) {
        if (SDL_IsGameController(i)) {
            pads[p] = SDL_GameControllerOpen(i);
            if (pads[p]) {
                printf("Paired Wireless/USB Controller P%d: %s\n", p + 1, SDL_GameControllerName(pads[p]));
                p++;
            }
        }
    }

    app->sys.kbd_connected = true;
    SDL_StartTextInput();

    app->running = true;
    uint64_t perf_freq = SDL_GetPerformanceFrequency();
    uint64_t next_tick = SDL_GetPerformanceCounter();

    while (app->running) {
        bool sbc_typing  = (app->sys.cpu_mode == JES_CPU_MODE_Z80_SBC) && !app->osd.open;
        bool ti85_active = (app->sys.cpu_mode == JES_CPU_MODE_TI85) && !app->osd.open;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                app->running = false;
            } else if (ev.type == SDL_CONTROLLERDEVICEADDED) {
                for (int p = 0; p < 4; p++) {
                    if (!pads[p] && SDL_IsGameController(ev.cdevice.which)) {
                        pads[p] = SDL_GameControllerOpen(ev.cdevice.which);
                        break;
                    }
                }
            } else if (ev.type == SDL_TEXTINPUT && sbc_typing) {
                for (const char *p = ev.text.text; *p; p++) {
                    uint8_t ch = (uint8_t)*p;
                    if (ch >= 0x20u && ch <= 0x7Eu) {
                        (void)jes_keyboard_push_ascii(&app->sys, ch);
                    }
                }
            } else if (ev.type == SDL_KEYDOWN) {
                SDL_Keycode k = ev.key.keysym.sym;
                SDL_Keymod km = (SDL_Keymod)ev.key.keysym.mod;
                if (!ev.key.repeat && k == SDLK_r && (km & KMOD_GUI)) {
                    /* Instant keyboard shortcut: Cmd+R hard-resets straight to Boot BIOS Menu */
                    app->osd.open = false;
                    if (aud) SDL_ClearQueuedAudio(aud);
                    boot_to_bios_menu(app);
                    printf("Hard reset -> JES Boot Menu BIOS\n");
                } else if (!ev.key.repeat && k == SDLK_F12) {
                    app->osd.open = false;
                    if (aud) SDL_ClearQueuedAudio(aud);
                    boot_to_bios_menu(app);
                    printf("Hard reset -> JES Boot Menu BIOS\n");
                } else if (!ev.key.repeat && k == SDLK_F11 && ti85_active) {
                    app->osd.open = !app->osd.open;
                    app->osd.cursor = 0;
                    clear_and_prime_audio(app);
                } else if (!ev.key.repeat && k == SDLK_F9 && !ti85_active) {
                    jes_sbc_term_cycle_theme(&app->sys);
                } else if (!ev.key.repeat && k == SDLK_TAB && !ti85_active) {
                    app->osd.open = !app->osd.open;
                    app->osd.cursor = 0;
                    clear_and_prime_audio(app);
                } else if (ti85_active) {
                    /* All other keys go straight to the live TI-85 7x8 keypad matrix below */
                } else if (sbc_typing) {
                    if (k == SDLK_RETURN || k == SDLK_KP_ENTER) {
                        (void)jes_keyboard_push_ascii(&app->sys, '\r');
                    } else if (k == SDLK_BACKSPACE) {
                        (void)jes_keyboard_push_ascii(&app->sys, '\b');
                    } else if (k == SDLK_DELETE) {
                        (void)jes_keyboard_push_ascii(&app->sys, 0x7Fu);
                    } else if (k == SDLK_ESCAPE) {
                        (void)jes_keyboard_push_ascii(&app->sys, 0x1Bu);
                    } else if ((km & KMOD_CTRL) && k >= SDLK_a && k <= SDLK_z) {
                        (void)jes_keyboard_push_ascii(&app->sys, (uint8_t)(1u + (k - SDLK_a)));
                    }
                } else if (!ev.key.repeat && k == SDLK_r && (km & KMOD_CTRL)) {
                    app->osd.open = false;
                    if (aud) SDL_ClearQueuedAudio(aud);
                    boot_to_bios_menu(app);
                    printf("Hard reset -> JES Boot Menu BIOS\n");
                } else if (!ev.key.repeat && k == SDLK_m && !app->osd.open) {
                    app->audio_muted = !app->audio_muted;
                    clear_and_prime_audio(app);
                    printf("Audio %s\n", app->audio_muted ? "MUTED" : "UNMUTED");
                } else if (!ev.key.repeat && k == SDLK_ESCAPE) {
                    app->osd.open = !app->osd.open;
                    app->osd.cursor = 0;
                    clear_and_prime_audio(app);
                } else if (!ev.key.repeat && app->osd.open) {
                    int n_items = jes_osd_item_count(&app->osd);
                    if (k == SDLK_UP)   app->osd.cursor = (app->osd.cursor + n_items - 1) % n_items;
                    if (k == SDLK_DOWN) app->osd.cursor = (app->osd.cursor + 1) % n_items;
                    if (k == SDLK_RETURN || k == SDLK_z || k == SDLK_SPACE) {
                        jes_osd_action_t act = jes_osd_select_current(&app->osd);
                        if (act == JES_OSD_ACT_RESUME) {
                            app->osd.open = false;
                        } else if (act == JES_OSD_ACT_RETURN_OR_RESCAN) {
                            boot_to_bios_menu(app);
                            app->osd.open = false;
                        } else if (act == JES_OSD_ACT_SOFT_RESET) {
                            jes_reset(&app->sys, false);
                            cpu_65c02_reset(&app->cpu, &app->sys);
                            cpu_z80_reset(&app->z80);
                            app->osd.open = false;
                        } else if (act == JES_OSD_ACT_SAVE_WRAM) {
                            save_active_wram(app);
                            app->osd.open = false;
                        } else if (act == JES_OSD_ACT_TOGGLE_ASPECT) {
                            app->osd.wide_4_3 = !app->osd.wide_4_3;
                            SDL_RenderSetLogicalSize(ren, app->osd.wide_4_3 ? 320 : JES_SCREEN_W, JES_SCREEN_H);
                        } else if (act == JES_OSD_ACT_BT_PAIR_OR_QUIT) {
                            app->running = false;
                        }
                    }
                }
            } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE) {
                    app->osd.open = !app->osd.open;
                    app->osd.cursor = 0;
                } else if (app->osd.open) {
                    int n_items = jes_osd_item_count(&app->osd);
                    if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_UP)
                        app->osd.cursor = (app->osd.cursor + n_items - 1) % n_items;
                    if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_DOWN)
                        app->osd.cursor = (app->osd.cursor + 1) % n_items;
                    if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_A) {
                        jes_osd_action_t act = jes_osd_select_current(&app->osd);
                        if (act == JES_OSD_ACT_RESUME) app->osd.open = false;
                        else if (act == JES_OSD_ACT_RETURN_OR_RESCAN) { boot_to_bios_menu(app); app->osd.open = false; }
                        else if (act == JES_OSD_ACT_SOFT_RESET) { jes_reset(&app->sys, false); cpu_65c02_reset(&app->cpu, &app->sys); cpu_z80_reset(&app->z80); app->osd.open = false; }
                        else if (act == JES_OSD_ACT_SAVE_WRAM) { save_active_wram(app); app->osd.open = false; }
                        else if (act == JES_OSD_ACT_TOGGLE_ASPECT) {
                            app->osd.wide_4_3 = !app->osd.wide_4_3;
                            SDL_RenderSetLogicalSize(ren, app->osd.wide_4_3 ? 320 : JES_SCREEN_W, JES_SCREEN_H);
                        }
                        else if (act == JES_OSD_ACT_BT_PAIR_OR_QUIT) app->running = false;
                    }
                }
            }
        }

        /* Aggregate Keyboard + Bluetooth/USB GameControllers -> JES PAD0..PAD3 (or TI-85 Matrix) */
        const uint8_t *ks = SDL_GetKeyboardState(NULL);
        if (ti85_active) {
            ti85_poll_sdl_keyboard(&app->sys, ks);
        }
        uint16_t kmask = JES_BTN_CONNECTED;
        if (!sbc_typing && !ti85_active) {
            if (ks[SDL_SCANCODE_Z] || ks[SDL_SCANCODE_RETURN])      kmask |= JES_BTN_A;
            if (ks[SDL_SCANCODE_X] || ks[SDL_SCANCODE_RSHIFT])      kmask |= JES_BTN_B;
            if (ks[SDL_SCANCODE_BACKSPACE])                         kmask |= JES_BTN_SELECT;
            if (ks[SDL_SCANCODE_SPACE])                             kmask |= JES_BTN_START;
            if (ks[SDL_SCANCODE_UP])                                kmask |= JES_BTN_UP;
            if (ks[SDL_SCANCODE_DOWN])                              kmask |= JES_BTN_DOWN;
            if (ks[SDL_SCANCODE_LEFT])                              kmask |= JES_BTN_LEFT;
            if (ks[SDL_SCANCODE_RIGHT])                             kmask |= JES_BTN_RIGHT;
            if (ks[SDL_SCANCODE_A])                                 kmask |= JES_BTN_X;
            if (ks[SDL_SCANCODE_S])                                 kmask |= JES_BTN_Y;
            if (ks[SDL_SCANCODE_Q])                                 kmask |= JES_BTN_L1;
            if (ks[SDL_SCANCODE_W])                                 kmask |= JES_BTN_R1;
        }

        for (int p = 0; p < 4; p++) {
            uint16_t m = (p == 0) ? kmask : 0;
            if (pads[p] && SDL_GameControllerGetAttached(pads[p])) {
                m |= JES_BTN_CONNECTED;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_A))             m |= JES_BTN_A;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_B))             m |= JES_BTN_B;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_X))             m |= JES_BTN_X;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_Y))             m |= JES_BTN_Y;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_BACK))          m |= JES_BTN_SELECT;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_START))         m |= JES_BTN_START;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_DPAD_UP))       m |= JES_BTN_UP;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_DPAD_DOWN))     m |= JES_BTN_DOWN;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_DPAD_LEFT))     m |= JES_BTN_LEFT;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_DPAD_RIGHT))    m |= JES_BTN_RIGHT;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_LEFTSHOULDER))  m |= JES_BTN_L1;
                if (SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) m |= JES_BTN_R1;

                int16_t lx = SDL_GameControllerGetAxis(pads[p], SDL_CONTROLLER_AXIS_LEFTX);
                int16_t ly = SDL_GameControllerGetAxis(pads[p], SDL_CONTROLLER_AXIS_LEFTY);
                if (lx < -12000) m |= JES_BTN_LEFT;
                if (lx >  12000) m |= JES_BTN_RIGHT;
                if (ly < -12000) m |= JES_BTN_UP;
                if (ly >  12000) m |= JES_BTN_DOWN;
            }
            app->sys.pad_buttons[p] = m;
        }

        /*
         * Hardware Controller Hard-Reset Trap (evaluated outside 6502 on RP2350B!):
         *   - Instant chord:  Start + Select + A + B  (classic 4-button retro reset)
         *   - Or hold 0.75s:  Start + Select          (45 frames, works on any pad)
         * Asserts CPU_RESB low, flushes .sav WRAM, and cold-boots back to the BIOS ROM menu.
         */
        uint16_t p0 = app->sys.pad_buttons[0];
        const uint16_t abss = JES_BTN_A | JES_BTN_B | JES_BTN_SELECT | JES_BTN_START;
        const uint16_t sel_start = JES_BTN_SELECT | JES_BTN_START;
        if (app->active_rom_idx >= 0 && ((p0 & abss) == abss)) {
            app->reset_chord_frames = 0;
            app->osd.open = false;
            if (aud) SDL_ClearQueuedAudio(aud);
            boot_to_bios_menu(app);
            printf("Controller chord (A+B+Select+Start) -> Hard Reset to BIOS Menu\n");
        } else if (app->active_rom_idx >= 0 && ((p0 & sel_start) == sel_start)) {
            if (++app->reset_chord_frames >= 45) {
                app->reset_chord_frames = 0;
                app->osd.open = false;
                if (aud) SDL_ClearQueuedAudio(aud);
                boot_to_bios_menu(app);
                printf("Controller hold (Select+Start) -> Hard Reset to BIOS Menu\n");
            }
        } else {
            app->reset_chord_frames = 0;
        }

        if (!app->osd.open) {
            /* Adaptive CoreAudio queue pacing: keep queue steadily centered around ~2400 samples (50ms) */
            uint32_t queued_samples = aud ? (SDL_GetQueuedAudioSize(aud) / 4u) : 2400u;
            size_t render_n = JES_AUDIO_RATE / 60; /* 800 nominal */
            if (queued_samples < 1800u)      render_n = 832u;
            else if (queued_samples > 3400u) render_n = 768u;
            step_one_frame(app, framebuf, audiobuf, render_n);
            if (aud) {
                if (queued_samples > 6400u) {
                    clear_and_prime_audio(app);
                }
                SDL_QueueAudio(aud, audiobuf, (uint32_t)(render_n * 2u * sizeof(int16_t)));
            }
        }

        uint32_t display_fb[JES_SCREEN_W * JES_SCREEN_H];
        memcpy(display_fb, framebuf, sizeof(display_fb));
        if (app->osd.open) {
            render_osd_overlay(app, display_fb);
        }

        SDL_UpdateTexture(tex, NULL, display_fb, JES_SCREEN_W * 4);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);

        /* Frame pacing at exact 60.00 Hz */
        next_tick += perf_freq / 60;
        uint64_t now = SDL_GetPerformanceCounter();
        if (now < next_tick) {
            uint32_t wait_ms = (uint32_t)(((next_tick - now) * 1000) / perf_freq);
            if (wait_ms > 1) SDL_Delay(wait_ms - 1);
        } else if (now - next_tick > perf_freq / 10) {
            next_tick = now;
        }
    }

    save_active_wram(app);
    if (aud) SDL_CloseAudioDevice(aud);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
