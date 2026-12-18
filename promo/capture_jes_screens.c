/*
 * Headless JES Screen Capturer: runs our real C11 chipset + W65C02S + Z84C00 Z80
 * for several frames on each bundled ROM and writes raw PPM frames into promo/textures/
 * so Blender displays 100% authentic live JES gameplay on the 1985 CRT TV!
 */
#include "jes_chipset.h"
#include "cpu_65c02.h"
#include "cpu_z80.h"
#include "jes_bios_rom.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t g_prg[JES_MAX_PRG_SIZE];
static uint8_t g_chr[JES_MAX_CHR_SIZE];
static uint32_t g_fb[JES_SCREEN_W * JES_SCREEN_H];

static void run_frames(jes_system_t *sys, cpu_65c02_t *c65, cpu_z80_t *cz80, int frames, uint16_t pad0) {
    sys->pad_buttons[0] = pad0 | JES_BTN_CONNECTED;
    for (int f = 0; f < frames; f++) {
        jes_begin_frame(sys);
        for (uint16_t y = 0; y < 262; y++) {
            bool turbo = (sys->sys_ctrl & JES_SYS_TURBO_3M58) != 0;
            if (sys->cpu_mode == JES_CPU_MODE_6502_SOLO) {
                uint32_t cyc = turbo ? 228u : 114u, ran = 0;
                while (ran < cyc) ran += cpu_65c02_step(c65, sys);
            } else if (sys->cpu_mode == JES_CPU_MODE_Z80_SOLO || sys->cpu_mode == JES_CPU_MODE_SMS) {
                uint32_t cyc = (sys->cpu_mode == JES_CPU_MODE_SMS) ? 228u : 254u, ran = 0;
                while (ran < cyc) ran += cpu_z80_step(cz80, sys);
            } else {
                uint32_t ran = 0;
                while (ran < 228u) ran += cpu_65c02_step(c65, sys);
                if (sys->z80_ctrl & JES_Z80_RUN) {
                    if (sys->z80_reset_req) { sys->z80_reset_req = false; cpu_z80_reset(cz80); }
                    uint32_t zran = 0;
                    while (zran < 254u) zran += cpu_z80_step(cz80, sys);
                }
            }
            if (y < JES_SCREEN_H) jes_render_scanline(sys, y, &g_fb[y * JES_SCREEN_W]);
            jes_end_scanline(sys, y);
        }
    }
}

static void save_ppm(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", JES_SCREEN_W, JES_SCREEN_H);
    for (int i = 0; i < JES_SCREEN_W * JES_SCREEN_H; i++) {
        uint32_t c = g_fb[i];
        uint8_t rgb[3] = { (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    printf("Captured real JES frame -> %s\n", path);
}

static void capture_rom(const char *rom_path, bool is_sms, int frames, uint16_t pad0, const char *out_ppm) {
    jes_system_t sys;
    cpu_65c02_t c65;
    cpu_z80_t cz80;
    jes_init(&sys, g_prg, g_chr);
    if (!rom_path) {
        jes_load_bios(&sys, k_jes_bios_rom, sizeof(k_jes_bios_rom));
        const struct { uint8_t f; const char *t; } demo_list[] = {
            { JES_DIR_NATIVE, "512-Color Spectrum Lab" },
            { JES_DIR_NATIVE | JES_DIR_DUAL_CPU, "Dual-CPU 6502+Z80 Co-Op" },
            { JES_DIR_NATIVE, "Neon Horizon 512" },
            { JES_DIR_SMS, "SMS Emerald Hill Runner" },
            { JES_DIR_NATIVE | JES_DIR_Z80_SOLO, "Z80 Star Swarm 9-Bit" },
        };
        sys.bios_rom_count = 5;
        for (int i = 0; i < 5; i++) {
            sys.rom_dir[i].flags = demo_list[i].f;
            strncpy(sys.rom_dir[i].title, demo_list[i].t, 59);
        }
        jes_populate_rom_dir_wram(&sys, 0);
    } else {
        FILE *f = fopen(rom_path, "rb");
        if (!f) { fprintf(stderr, "Missing ROM: %s\n", rom_path); return; }
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *buf = malloc((size_t)sz);
        fread(buf, 1, (size_t)sz, f); fclose(f);
        if (is_sms) jes_load_sms_rom(&sys, buf, (size_t)sz);
        else        jes_load_rom_image(&sys, buf, (size_t)sz);
        free(buf);
    }
    cpu_65c02_reset(&c65, &sys);
    cpu_z80_reset(&cz80);
    run_frames(&sys, &c65, &cz80, frames, pad0);
    save_ppm(out_ppm);
}

int main(void) {
    capture_rom(NULL, false, 45, 0, "promo/textures/screen_bios.ppm");
    capture_rom("sdcard/roms/Neon Horizon 512.jes", false, 110, JES_BTN_A | JES_BTN_RIGHT, "promo/textures/screen_neon.ppm");
    capture_rom("sdcard/roms/512-Color Spectrum Lab.jes", false, 60, 0, "promo/textures/screen_spectrum.ppm");
    capture_rom("sdcard/roms/Dual-CPU 6502+Z80 Co-Op.jes", false, 95, JES_BTN_A, "promo/textures/screen_dualcpu.ppm");
    capture_rom("sdcard/roms/SMS Emerald Hill Runner.sms", true, 120, JES_BTN_RIGHT | JES_BTN_A, "promo/textures/screen_sms.ppm");
    capture_rom("sdcard/roms/Z80 Star Swarm 9-Bit.jez", false, 95, JES_BTN_A, "promo/textures/screen_z80.ppm");
    return 0;
}
