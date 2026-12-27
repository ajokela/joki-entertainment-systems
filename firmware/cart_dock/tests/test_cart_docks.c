/*
 * Automated Virtual-Cartridge Verification Suite for JES NES & SMS USB-C Docks
 * Tests full JECD USB-C protocol framing, CRC-16 checks, overcurrent protection,
 * non-destructive battery SRAM probing, bus-conflict-free UxROM/AxROM/CNROM/NROM/MMC1/MMC3
 * detection, Codemasters & Sega SMS mappers, and byte-exact ROM/CHR/SRAM read & write.
 */

#include "dock_hw.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Virtual NES Cartridge Simulator (NROM / MMC1 / UxROM / CNROM / MMC3 / AxROM)
 * Includes hardware Mask-ROM bus-conflict detector (OE=GND, CE=/ROMSEL)!
 * ============================================================================ */
typedef struct {
    uint8_t  mapper;
    bool     vert_mirror;
    bool     has_wram;
    bool     chr_is_ram;
    uint32_t prg_size;
    uint32_t chr_size;
    uint8_t *prg;
    uint8_t *chr;
    uint8_t  wram[8192];
    bool     powered;
    bool     fault;
    uint32_t bus_conflicts;
    uint32_t idle_m2_resumes;
    /* Discrete 74HC161 latch (UxROM / CNROM / AxROM) */
    uint8_t  discrete_bank;
    /* MMC1 state */
    uint8_t  mmc1_sr, mmc1_cnt, mmc1_ctrl, mmc1_chr0, mmc1_chr1, mmc1_prg;
    bool     last_was_write;   /* the MMC1 ignores a write in the bus cycle right after another write */
    uint32_t mmc1_ignored;
    bool     snrom;            /* bit 4 of the CHR bank is a second switch for the save RAM (1 = off) */
    /* MMC3 state */
    uint8_t  mmc3_sel, mmc3_regs[8], mmc3_ram_prot;
} vnes_t;

static vnes_t g_vnes;
static bool   g_led_act, g_led_err;

static jes_dock_type_t vnes_type(void) { return JES_DOCK_TYPE_NES_72PIN; }
static void vnes_init(void) {}
/* As on the board: a refused power on leaves the supply off, and with the supply off U2 (AP2171)
 * lets go of its fault flag. */
static bool vnes_power(bool en) {
    g_vnes.powered = en && !g_vnes.fault;
    return g_vnes.powered == en;
}
static bool vnes_is_powered(void) { return g_vnes.powered; }
static bool vnes_is_fault(void) { return g_vnes.powered && g_vnes.fault; }
static bool vnes_btn(void) { return false; }
static void vnes_leds(bool a, bool e) { g_led_act = a; g_led_err = e; }
static void vnes_delay(uint32_t us) { (void)us; }
static void vnes_m2(uint32_t n) { (void)n; }
static void vnes_idle(void) { if (g_vnes.powered) g_vnes.idle_m2_resumes++; }

static bool vnes_mmc1_wram_off(void) {
    if (g_vnes.mapper != 1) return false;
    if (g_vnes.mmc1_prg & 0x10u) return true;
    if (!g_vnes.snrom) return false;
    if (g_vnes.mmc1_chr0 & 0x10u) return true;
    return (g_vnes.mmc1_ctrl & 0x10u) && (g_vnes.mmc1_chr1 & 0x10u); /* 4 KB mode: PPU A12 picks the bank */
}

static uint8_t vnes_prg_read(uint16_t addr) {
    if (!g_vnes.powered) return 0xFF;
    g_vnes.last_was_write = false;
    if (addr >= 0x6000u && addr < 0x8000u) {
        if (!g_vnes.has_wram) return 0xFF;
        if (vnes_mmc1_wram_off()) return 0xFF;
        if (g_vnes.mapper == 4 && !(g_vnes.mmc3_ram_prot & 0x80u)) return 0xFF;
        return g_vnes.wram[addr - 0x6000u];
    }
    if (addr < 0x8000u) return 0xFF;
    uint32_t off = addr - 0x8000u;
    if (g_vnes.mapper == 0 || g_vnes.mapper == 3) {
        return g_vnes.prg[off % g_vnes.prg_size];
    } else if (g_vnes.mapper == 1) {
        uint8_t prg_mode = (uint8_t)((g_vnes.mmc1_ctrl >> 2) & 0x03u);
        if (prg_mode <= 1u) {
            /* 32 KB switchable mode at $8000-$FFFF (ignores bit 0 of mmc1_prg) */
            uint32_t b32 = (uint32_t)(g_vnes.mmc1_prg & 0x0Eu) * 16384u;
            return g_vnes.prg[(b32 + (addr - 0x8000u)) % g_vnes.prg_size];
        } else if (prg_mode == 2u) {
            /* Fixed first 16 KB bank at $8000-$BFFF, switchable 16 KB at $C000-$FFFF */
            if (addr < 0xC000u) {
                return g_vnes.prg[(addr - 0x8000u) % g_vnes.prg_size];
            } else {
                uint32_t b = (uint32_t)(g_vnes.mmc1_prg & 0x0Fu) * 16384u;
                return g_vnes.prg[(b + (addr & 0x3FFFu)) % g_vnes.prg_size];
            }
        } else {
            /* Mode 3 (ctrl |= 0x0C): switchable 16 KB at $8000-$BFFF, fixed last 16 KB at $C000-$FFFF */
            if (addr < 0xC000u) {
                uint32_t b = (uint32_t)(g_vnes.mmc1_prg & 0x0Fu) * 16384u;
                return g_vnes.prg[(b + (addr & 0x3FFFu)) % g_vnes.prg_size];
            } else {
                uint32_t last = g_vnes.prg_size - 16384u;
                return g_vnes.prg[last + (addr & 0x3FFFu)];
            }
        }
    } else if (g_vnes.mapper == 2) {
        if (addr < 0xC000u) {
            uint32_t b = (uint32_t)(g_vnes.discrete_bank & 0x0Fu) * 16384u;
            return g_vnes.prg[(b + (addr & 0x3FFFu)) % g_vnes.prg_size];
        } else {
            uint32_t last = g_vnes.prg_size - 16384u;
            return g_vnes.prg[last + (addr & 0x3FFFu)];
        }
    } else if (g_vnes.mapper == 4) {
        if (addr < 0xA000u) {
            uint32_t b = (uint32_t)g_vnes.mmc3_regs[6] * 8192u;
            return g_vnes.prg[(b + (addr & 0x1FFFu)) % g_vnes.prg_size];
        } else if (addr < 0xC000u) {
            uint32_t b = (uint32_t)g_vnes.mmc3_regs[7] * 8192u;
            return g_vnes.prg[(b + (addr & 0x1FFFu)) % g_vnes.prg_size];
        } else {
            uint32_t last16 = g_vnes.prg_size - 16384u;
            return g_vnes.prg[last16 + (addr & 0x3FFFu)];
        }
    } else if (g_vnes.mapper == 7) {
        uint32_t b = (uint32_t)(g_vnes.discrete_bank & 0x07u) * 32768u;
        return g_vnes.prg[(b + off) % g_vnes.prg_size];
    }
    return 0xFF;
}

static void vnes_prg_write(uint16_t addr, uint8_t val) {
    if (!g_vnes.powered) return;
    bool right_after_write = g_vnes.last_was_write;
    g_vnes.last_was_write = true;
    if (addr >= 0x6000u && addr < 0x8000u) {
        if (!g_vnes.has_wram) return;
        if (vnes_mmc1_wram_off()) return;
        if (g_vnes.mapper == 4 && ((g_vnes.mmc3_ram_prot & 0xC0u) != 0x80u)) return;
        g_vnes.wram[addr - 0x6000u] = val;
        return;
    }
    if (addr < 0x8000u) return;

    /* Model 5V Mask-ROM output contention (OE=GND, CE=/ROMSEL) on NROM/UxROM/CNROM/AxROM! */
    if (g_vnes.mapper == 0 || g_vnes.mapper == 2 || g_vnes.mapper == 3 || g_vnes.mapper == 7) {
        uint8_t rom_byte = vnes_prg_read(addr);
        if (val != rom_byte) {
            g_vnes.bus_conflicts++;
        }
        uint8_t latched = (uint8_t)(val & rom_byte); /* NMOS/CMOS low-dominant bus conflict */
        if (g_vnes.mapper != 0) {
            g_vnes.discrete_bank = latched;
        }
        return;
    }

    if (g_vnes.mapper == 1) {
        if (right_after_write) { g_vnes.mmc1_ignored++; return; }
        if (val & 0x80u) { g_vnes.mmc1_sr = 0; g_vnes.mmc1_cnt = 0; g_vnes.mmc1_ctrl |= 0x0Cu; return; }
        g_vnes.mmc1_sr |= (uint8_t)((val & 1u) << g_vnes.mmc1_cnt++);
        if (g_vnes.mmc1_cnt == 5) {
            uint8_t r = g_vnes.mmc1_sr;
            g_vnes.mmc1_sr = 0; g_vnes.mmc1_cnt = 0;
            if (addr < 0xA000u)      g_vnes.mmc1_ctrl = r;
            else if (addr < 0xC000u) g_vnes.mmc1_chr0 = r;
            else if (addr < 0xE000u) g_vnes.mmc1_chr1 = r;
            else                     g_vnes.mmc1_prg = r;
        }
    } else if (g_vnes.mapper == 4) {
        if (addr < 0xA000u) {
            if ((addr & 1u) == 0u) g_vnes.mmc3_sel = val;
            else g_vnes.mmc3_regs[g_vnes.mmc3_sel & 7u] = val;
        } else if (addr < 0xC000u && (addr & 1u)) {
            g_vnes.mmc3_ram_prot = val;
        }
    }
}

static uint8_t vnes_chr_read(uint16_t addr) {
    if (!g_vnes.powered) return 0xFF;
    if (g_vnes.chr_is_ram) return g_vnes.chr[addr & 0x1FFFu];
    if (g_vnes.mapper == 0) return g_vnes.chr[addr % g_vnes.chr_size];
    if (g_vnes.mapper == 3) {
        uint32_t b = (uint32_t)(g_vnes.discrete_bank & 0x03u) * 8192u;
        return g_vnes.chr[(b + (addr & 0x1FFFu)) % g_vnes.chr_size];
    }
    if (g_vnes.mapper == 1) {
        uint32_t b = (uint32_t)g_vnes.mmc1_chr0 * 4096u;
        return g_vnes.chr[(b + (addr & 0x0FFFu)) % g_vnes.chr_size];
    }
    if (g_vnes.mapper == 4) {
        if (addr >= 0x1000u && addr < 0x1400u) {
            uint32_t b = (uint32_t)g_vnes.mmc3_regs[2] * 1024u;
            return g_vnes.chr[(b + (addr & 0x03FFu)) % g_vnes.chr_size];
        }
        return g_vnes.chr[addr % g_vnes.chr_size];
    }
    return 0xFF;
}

static void vnes_chr_write(uint16_t addr, uint8_t val) {
    if (g_vnes.powered && g_vnes.chr_is_ram) g_vnes.chr[addr & 0x1FFFu] = val;
}

static uint8_t vnes_sense(uint16_t chr_addr) {
    uint8_t a10 = g_vnes.vert_mirror ? (uint8_t)((chr_addr >> 10) & 1u) : (uint8_t)((chr_addr >> 11) & 1u);
    uint8_t ciram_ce_n = (chr_addr & 0x2000u) ? 0u : 2u; /* active low for $2000-$3FFF */
    return (uint8_t)(a10 | ciram_ce_n | 0x04u);
}

static const jes_dock_hal_t g_vnes_hal = {
    .get_dock_type = vnes_type, .init = vnes_init, .power_set = vnes_power,
    .is_powered = vnes_is_powered, .is_fault = vnes_is_fault, .button_pressed = vnes_btn,
    .set_leds = vnes_leds, .delay_us = vnes_delay, .on_bus_idle = vnes_idle,
    .nes_prg_read = vnes_prg_read, .nes_prg_write = vnes_prg_write,
    .nes_chr_read = vnes_chr_read, .nes_chr_write = vnes_chr_write,
    .nes_sense_pins = vnes_sense, .nes_m2_idle_cycles = vnes_m2,
};

/* ============================================================================
 * Virtual SMS Cartridge Simulator (Unbanked + Sega 315-5235 + Codemasters + 32KB SRAM)
 * ============================================================================ */
typedef struct {
    uint8_t  mapper_type; /* 0 = unbanked, 1 = Sega 315-5235, 2 = Codemasters */
    uint32_t rom_size;
    uint32_t sram_size;
    uint8_t *rom;
    uint8_t  sram[32768];
    uint8_t  slot[3];
    uint8_t  ram_ctrl;
    bool     powered;
    bool     fault;
} vsms_t;

static vsms_t g_vsms;

static jes_dock_type_t vsms_type(void) { return JES_DOCK_TYPE_SMS_50PIN; }
static void vsms_init(void) {}
static bool vsms_power(bool en) {
    g_vsms.powered = en && !g_vsms.fault;
    return g_vsms.powered == en;
}
static bool vsms_is_powered(void) { return g_vsms.powered; }
static bool vsms_is_fault(void) { return g_vsms.powered && g_vsms.fault; }
static bool vsms_btn(void) { return false; }
static void vsms_leds(bool a, bool e) { g_led_act = a; g_led_err = e; }
static void vsms_reset(void) {
    g_vsms.slot[0] = 0;
    g_vsms.slot[1] = 1;
    g_vsms.slot[2] = (g_vsms.mapper_type == 2u) ? 0u : 2u;
    g_vsms.ram_ctrl = 0;
}
static uint8_t vsms_sense(void) { return 0x0Eu; } /* CONT=0 (cart present), WAIT/INT/NMI high */

static uint8_t vsms_read(uint16_t addr) {
    if (!g_vsms.powered) return 0xFF;
    if (g_vsms.mapper_type == 2u) {
        if ((addr >> 14) >= 3u) return 0xFF;
        uint32_t bank = g_vsms.slot[(addr >> 14) & 3u];
        return g_vsms.rom[(bank * 16384u + (addr & 0x3FFFu)) % g_vsms.rom_size];
    }
    if (addr >= 0x8000u && addr < 0xC000u && g_vsms.sram_size > 0 && (g_vsms.ram_ctrl & 0x08u)) {
        uint32_t page = (g_vsms.ram_ctrl & 0x04u) ? 16384u : 0u;
        return g_vsms.sram[(page + (addr - 0x8000u)) % g_vsms.sram_size];
    }
    if (g_vsms.mapper_type == 0u) return g_vsms.rom[addr % g_vsms.rom_size];
    if (addr < 0x0400u) return g_vsms.rom[addr];
    uint32_t bank = g_vsms.slot[(addr >> 14) & 3u];
    if ((addr >> 14) >= 3u) return 0xFF;
    return g_vsms.rom[(bank * 16384u + (addr & 0x3FFFu)) % g_vsms.rom_size];
}

static void vsms_write(uint16_t addr, uint8_t val) {
    if (!g_vsms.powered) return;
    if (g_vsms.mapper_type == 2u) {
        if (addr < 0x4000u)      g_vsms.slot[0] = (uint8_t)(val & 0x3Fu);
        else if (addr < 0x8000u) g_vsms.slot[1] = (uint8_t)(val & 0x3Fu);
        else if (addr < 0xC000u) g_vsms.slot[2] = (uint8_t)(val & 0x3Fu);
        return;
    }
    if (addr >= 0x8000u && addr < 0xC000u && g_vsms.sram_size > 0 && (g_vsms.ram_ctrl & 0x08u)) {
        uint32_t page = (g_vsms.ram_ctrl & 0x04u) ? 16384u : 0u;
        g_vsms.sram[(page + (addr - 0x8000u)) % g_vsms.sram_size] = val;
        return;
    }
    if (g_vsms.mapper_type == 1u && addr >= 0xFFFCu) {
        if (addr == 0xFFFCu) g_vsms.ram_ctrl = val;
        else g_vsms.slot[addr - 0xFFFDu] = val;
    }
}

static const jes_dock_hal_t g_vsms_hal = {
    .get_dock_type = vsms_type, .init = vsms_init, .power_set = vsms_power,
    .is_powered = vsms_is_powered, .is_fault = vsms_is_fault, .button_pressed = vsms_btn,
    .set_leds = vsms_leds, .delay_us = vnes_delay, .on_bus_idle = NULL,
    .sms_mem_read = vsms_read, .sms_mem_write = vsms_write,
    .sms_reset_pulse = vsms_reset, .sms_sense_pins = vsms_sense,
};

/* ============================================================================
 * Protocol Frame Helper
 * ============================================================================ */
static uint8_t g_seq = 0;

static size_t send_cmd(jes_dock_proto_t *p, uint8_t cmd, const uint8_t *pl, uint16_t plen,
                       uint8_t *out_pl, uint8_t *out_status) {
    uint8_t req[JES_DOCK_HEADER_LEN + JES_DOCK_MAX_PAYLOAD + JES_DOCK_CRC_LEN];
    uint8_t rsp[JES_DOCK_HEADER_LEN + JES_DOCK_MAX_PAYLOAD + JES_DOCK_CRC_LEN];
    req[0] = 'J'; req[1] = 'E'; req[2] = 'C'; req[3] = 'D';
    req[4] = cmd; req[5] = ++g_seq;
    req[6] = (uint8_t)(plen & 0xFFu); req[7] = (uint8_t)(plen >> 8);
    if (pl && plen) memcpy(req + 8, pl, plen);
    uint16_t crc = jes_dock_crc16(req + 4, 4u + plen);
    req[8 + plen] = (uint8_t)(crc & 0xFFu);
    req[9 + plen] = (uint8_t)(crc >> 8);

    size_t rlen = jes_dock_proto_handle_frame(p, req, 10u + plen, rsp, sizeof(rsp));
    assert(rlen >= 10u);
    assert(rsp[0] == 'J' && rsp[1] == 'E' && rsp[2] == 'C' && rsp[3] == 'D');
    assert(rsp[5] == g_seq);
    uint16_t rplen = (uint16_t)rsp[6] | ((uint16_t)rsp[7] << 8);
    uint16_t rcrc  = (uint16_t)rsp[8 + rplen] | ((uint16_t)rsp[9 + rplen] << 8);
    assert(rcrc == jes_dock_crc16(rsp + 4, 4u + rplen));
    *out_status = rsp[4];
    if (out_pl && rplen) memcpy(out_pl, rsp + 8, rplen);
    return rplen;
}

static void fill_pattern(uint8_t *buf, size_t len, uint32_t seed) {
    for (size_t i = 0; i < len; i++) {
        seed = seed * 1664525u + 1013904223u;
        buf[i] = (uint8_t)((seed >> 16) ^ (i >> 8));
    }
}

static void verify_nes_case_ex(const char *label, uint8_t mapper, uint32_t prg_sz, uint32_t chr_sz,
                               bool vert, bool wram, bool force_8001_bit0,
                               uint8_t init_mmc1_prg, uint8_t init_mmc1_cnt, uint8_t init_mmc1_ctrl) {
    memset(&g_vnes, 0, sizeof(g_vnes));
    g_vnes.mapper = mapper; g_vnes.prg_size = prg_sz; g_vnes.chr_size = chr_sz;
    g_vnes.chr_is_ram = (chr_sz == 0u);
    g_vnes.vert_mirror = vert; g_vnes.has_wram = wram;
    g_vnes.mmc1_prg = init_mmc1_prg;
    g_vnes.mmc1_cnt = init_mmc1_cnt;
    g_vnes.mmc1_ctrl = init_mmc1_ctrl;
    if (mapper == 1u && chr_sz == 0u) {
        /* SNROM (Zelda, Metroid, Final Fantasy). Worst power-on state: both CHR banks switch the save RAM off. */
        g_vnes.snrom = true;
        g_vnes.mmc1_chr0 = 0x10u;
        g_vnes.mmc1_chr1 = 0x10u;
    }
    g_vnes.prg = malloc(prg_sz);
    g_vnes.chr = malloc(chr_sz ? chr_sz : 8192u);
    fill_pattern(g_vnes.prg, prg_sz, 0x1111u + mapper * 97u);
    fill_pattern(g_vnes.chr, chr_sz ? chr_sz : 8192u, 0x2222u + mapper * 53u);
    if (force_8001_bit0) {
        /* Adversarial regression trigger (J01-CRIT-FW6): force ROM[$8001] bit 0 = 1 across all banks!
         * Previously caused 100% misdetection of UxROM (Mapper 2) & AxROM (Mapper 7) as MMC3 (Mapper 4)! */
        for (uint32_t off = 0x0001u; off < prg_sz; off += 0x4000u) {
            g_vnes.prg[off] |= 0x01u;
        }
    }
    memcpy(g_vnes.wram, "ZELDA-SAVE-SLOT-1", 18);

    jes_dock_proto_t p;
    jes_dock_proto_init(&p, &g_vnes_hal);
    uint8_t st = 0, buf[4096];

    /* 1. IDENTIFY (unpowered -> idle M2 clock NOT started) */
    size_t n = send_cmd(&p, JES_DOCK_CMD_IDENTIFY, NULL, 0, buf, &st);
    assert(st == (0x80u | JES_DOCK_CMD_IDENTIFY) && n == sizeof(jes_dock_ident_t));
    jes_dock_ident_t id; memcpy(&id, buf, sizeof(id));
    assert(id.dock_type == JES_DOCK_TYPE_NES_72PIN);
    assert(id.hw_rev == 0x03u);
    assert(g_vnes.idle_m2_resumes == 0u);

    /* 2. POWER ON (powered -> idle M2 clock resumed after packet!) */
    uint8_t on = 1;
    send_cmd(&p, JES_DOCK_CMD_POWER, &on, 1, buf, &st);
    assert(st == (0x80u | JES_DOCK_CMD_POWER) && buf[0] == 1 && buf[1] == 0);
    assert(g_vnes.idle_m2_resumes == 1u);

    /* 3. PROBE */
    n = send_cmd(&p, JES_DOCK_CMD_PROBE_CART, NULL, 0, buf, &st);
    assert(st == (0x80u | JES_DOCK_CMD_PROBE_CART) && n == sizeof(jes_cart_info_t));
    jes_cart_info_t info; memcpy(&info, buf, sizeof(info));
    assert(info.mapper_id == mapper);
    assert(info.prg_size == prg_sz);
    assert(info.chr_size == chr_sz);
    assert(((info.flags & JES_CART_FLAG_CHR_RAM) != 0) == (chr_sz == 0u));
    assert(((info.flags & JES_CART_FLAG_VERT_MIRROR) != 0) == vert);
    assert(((info.flags & JES_CART_FLAG_HAS_SRAM) != 0) == wram);
    /* Verify non-destructive WRAM probe left original save untouched! */
    assert(memcmp(g_vnes.wram, "ZELDA-SAVE-SLOT-1", 18) == 0);

    /* 4. Dump all PRG & CHR byte-for-byte */
    for (uint32_t off = 0; off < prg_sz; off += 2048u) {
        jes_cart_rw_req_t rq = { off, 2048u, info.mapper_id, 0 };
        n = send_cmd(&p, JES_DOCK_CMD_READ_PRG, (const uint8_t *)&rq, sizeof(rq), buf, &st);
        assert(st == (0x80u | JES_DOCK_CMD_READ_PRG) && n == 2048u);
        assert(memcmp(buf, g_vnes.prg + off, 2048u) == 0);
    }
    for (uint32_t off = 0; off < chr_sz; off += 2048u) {
        jes_cart_rw_req_t rq = { off, 2048u, info.mapper_id, 0 };
        n = send_cmd(&p, JES_DOCK_CMD_READ_CHR, (const uint8_t *)&rq, sizeof(rq), buf, &st);
        assert(st == (0x80u | JES_DOCK_CMD_READ_CHR) && n == 2048u);
        assert(memcmp(buf, g_vnes.chr + off, 2048u) == 0);
    }

    /* CRITICAL HARDWARE ASSERTION: ZERO 5V Mask-ROM bus conflicts during probe + full dump! */
    assert(g_vnes.bus_conflicts == 0u);
    assert(g_vnes.idle_m2_resumes >= 2u + (prg_sz / 2048u));

    /* 5. Battery SRAM backup & restore roundtrip */
    if (wram) {
        uint8_t new_sav[512], wreq[sizeof(jes_cart_rw_req_t) + 512];
        fill_pattern(new_sav, 512, 0xCAFEu);
        jes_cart_rw_req_t wrq = { 0, 512, info.mapper_id, 0 };
        memcpy(wreq, &wrq, sizeof(wrq));
        memcpy(wreq + sizeof(wrq), new_sav, 512);
        send_cmd(&p, JES_DOCK_CMD_WRITE_SRAM, wreq, sizeof(wreq), buf, &st);
        assert(st == (0x80u | JES_DOCK_CMD_WRITE_SRAM));

        n = send_cmd(&p, JES_DOCK_CMD_READ_SRAM, (const uint8_t *)&wrq, sizeof(wrq), buf, &st);
        assert(st == (0x80u | JES_DOCK_CMD_READ_SRAM) && n == 512 && memcmp(buf, new_sav, 512) == 0);
    }

    /* 6. Safe Power Off */
    uint8_t off = 0;
    uint32_t resumes_before_off = g_vnes.idle_m2_resumes;
    send_cmd(&p, JES_DOCK_CMD_POWER, &off, 1, buf, &st);
    assert(st == (0x80u | JES_DOCK_CMD_POWER) && buf[0] == 0);
    assert(g_vnes.idle_m2_resumes == resumes_before_off); /* Never resumes M2 after power off! */

    printf("  [PASS] NES %-12s: mapper=%u PRG=%3uKB CHR=%3uKB mir=%s SRAM=%uKB conflicts=%u CRC=0x%08X\n",
           label, info.mapper_id, info.prg_size / 1024u, info.chr_size / 1024u,
           vert ? "V" : "H", info.sram_size / 1024u, g_vnes.bus_conflicts, info.header_crc32);
    free(g_vnes.prg); free(g_vnes.chr);
}

static void verify_nes_case(const char *label, uint8_t mapper, uint32_t prg_sz, uint32_t chr_sz,
                            bool vert, bool wram, bool force_8001_bit0) {
    verify_nes_case_ex(label, mapper, prg_sz, chr_sz, vert, wram, force_8001_bit0, 0u, 0u, 0x0Cu);
}

static void verify_sms_case(const char *label, const uint8_t *rom_in, uint32_t rom_sz,
                            uint8_t mapper_type, uint32_t sram_sz) {
    memset(&g_vsms, 0, sizeof(g_vsms));
    g_vsms.mapper_type = mapper_type; g_vsms.rom_size = rom_sz; g_vsms.sram_size = sram_sz;
    g_vsms.rom = malloc(rom_sz);
    if (rom_in) {
        memcpy(g_vsms.rom, rom_in, rom_sz);
    } else {
        fill_pattern(g_vsms.rom, rom_sz, 0x5555u + rom_sz + mapper_type);
        if (mapper_type != 2u) {
            memcpy(g_vsms.rom + 0x7FF0u, "TMR SEGA  \x00\x00\x01\x02\x03\x40", 16);
        }
    }
    memcpy(g_vsms.sram, "PHANTASY-STAR-SAV", 18);

    jes_dock_proto_t p;
    jes_dock_proto_init(&p, &g_vsms_hal);
    uint8_t st = 0, buf[4096], on = 1, off = 0;

    size_t n = send_cmd(&p, JES_DOCK_CMD_IDENTIFY, NULL, 0, buf, &st);
    assert(st == (0x80u | JES_DOCK_CMD_IDENTIFY) && n == sizeof(jes_dock_ident_t));
    jes_dock_ident_t id; memcpy(&id, buf, sizeof(id));
    assert(id.dock_type == JES_DOCK_TYPE_SMS_50PIN);
    assert(id.hw_rev == 0x04u);

    send_cmd(&p, JES_DOCK_CMD_POWER, &on, 1, buf, &st);
    assert(st == (0x80u | JES_DOCK_CMD_POWER));

    n = send_cmd(&p, JES_DOCK_CMD_PROBE_CART, NULL, 0, buf, &st);
    assert(st == (0x80u | JES_DOCK_CMD_PROBE_CART) && n == sizeof(jes_cart_info_t));
    jes_cart_info_t info; memcpy(&info, buf, sizeof(info));
    assert(info.dock_type == JES_DOCK_TYPE_SMS_50PIN);
    assert(info.prg_size == rom_sz);
    assert(info.sram_size == sram_sz);
    if (mapper_type == 2u) {
        assert(info.mapper_id == 1u);
        assert((info.flags & JES_CART_FLAG_CODEMASTERS) != 0);
    } else {
        assert(info.mapper_id == 0u);
        assert((info.flags & JES_CART_FLAG_TMR_SEGA) != 0);
    }
    assert(memcmp(g_vsms.sram, "PHANTASY-STAR-SAV", 18) == 0);

    for (uint32_t o = 0; o < rom_sz; o += 2048u) {
        jes_cart_rw_req_t rq = { o, 2048u, info.mapper_id, 0 };
        n = send_cmd(&p, JES_DOCK_CMD_READ_PRG, (const uint8_t *)&rq, sizeof(rq), buf, &st);
        assert(st == (0x80u | JES_DOCK_CMD_READ_PRG) && n == 2048u);
        assert(memcmp(buf, g_vsms.rom + o, 2048u) == 0);
    }

    if (sram_sz >= 32768u) {
        /* Test writing & reading across BOTH 16KB SRAM banks (offset 20480 = page 1!) */
        uint8_t sav[512], wreq[sizeof(jes_cart_rw_req_t) + 512];
        fill_pattern(sav, 512, 0xBEEFu);
        jes_cart_rw_req_t wrq = { 20480u, 512u, 0, 0 };
        memcpy(wreq, &wrq, sizeof(wrq));
        memcpy(wreq + sizeof(wrq), sav, 512);
        send_cmd(&p, JES_DOCK_CMD_WRITE_SRAM, wreq, sizeof(wreq), buf, &st);
        assert(st == (0x80u | JES_DOCK_CMD_WRITE_SRAM));
        n = send_cmd(&p, JES_DOCK_CMD_READ_SRAM, (const uint8_t *)&wrq, sizeof(wrq), buf, &st);
        assert(st == (0x80u | JES_DOCK_CMD_READ_SRAM) && n == 512 && memcmp(buf, sav, 512) == 0);
    }

    send_cmd(&p, JES_DOCK_CMD_POWER, &off, 1, buf, &st);
    printf("  [PASS] SMS %-12s: mapper=%u ROM=%3uKB CODEMASTERS=%d SRAM=%uKB CRC=0x%08X\n",
           label, info.mapper_id, info.prg_size / 1024u,
           (info.flags & JES_CART_FLAG_CODEMASTERS) ? 1 : 0,
           info.sram_size / 1024u, info.header_crc32);
    free(g_vsms.rom);
}

int main(void) {
    printf("=== JES USB-C Cartridge Reader Docks Verification Suite ===\n");
    verify_nes_case("NROM-128",  0,  16384u,   8192u, true,  false, false);
    verify_nes_case("NROM-256",  0,  32768u,   8192u, true,  false, true);
    verify_nes_case("UxROM-128", 2, 131072u,      0u, true,  false, true); /* ROM[$8001].0=1 vs MMC3! */
    verify_nes_case("CNROM-32K", 3,  32768u,  32768u, false, false, true);
    verify_nes_case("AxROM-256", 7, 262144u,      0u, false, false, true); /* ROM[$8001].0=1 vs MMC3! */
    verify_nes_case("MMC1+SRAM", 1, 131072u,  65536u, false, true,  false);
    /* FW-NEW-2 Regression: MMC1 with odd power-on mmc1_prg=3 and dirty shift_count=0..4 & ctrl=0x00/0x0C! */
    for (uint8_t cnt = 0u; cnt <= 4u; cnt++) {
        char lbl[16];
        snprintf(lbl, sizeof(lbl), "MMC1-P3-C%u", cnt);
        verify_nes_case_ex(lbl, 1, 131072u, 65536u, false, true, true,
                           3u, cnt, (cnt & 1u) ? 0x00u : 0x0Cu);
    }
    verify_nes_case("SNROM", 1, 131072u, 0u, false, true, false);
    verify_nes_case_ex("SNROM-CHR4K", 1, 262144u, 0u, false, true, true, 0x1Fu, 3u, 0x1Fu);
    verify_nes_case("MMC3+SRAM", 4, 262144u, 131072u, false, true,  false);

    /* Load our real built SMS Emerald Hill Runner.sms cartridge! */
    FILE *f = fopen("sdcard/roms/SMS Emerald Hill Runner.sms", "rb");
    if (f) {
        uint8_t sms32[32768];
        size_t got = fread(sms32, 1, sizeof(sms32), f);
        fclose(f);
        assert(got == 32768u);
        verify_sms_case("EmeraldHill", sms32, 32768u, 0u, 0u);
    }
    verify_sms_case("Sega256+32K", NULL, 262144u, 1u, 32768u);
    verify_sms_case("CodeMst128K", NULL, 131072u, 2u, 0u);

    /* Overcurrent fault safety check: the flag has cleared by the time the dock answers, but the
     * reply and the red light must still report the fault. POWER off puts the light out. */
    for (int sms = 0; sms <= 1; sms++) {
        memset(&g_vnes, 0, sizeof(g_vnes));
        memset(&g_vsms, 0, sizeof(g_vsms));
        g_vnes.fault = g_vsms.fault = true;
        g_led_act = g_led_err = false;
        jes_dock_proto_t p;
        jes_dock_proto_init(&p, sms ? &g_vsms_hal : &g_vnes_hal);
        uint8_t st = 0, buf[32], on = 1, off = 0;
        send_cmd(&p, JES_DOCK_CMD_POWER, &on, 1, buf, &st);
        assert(st == 0xFFu && buf[0] == JES_DOCK_ERR_OVERCURRENT);
        assert(!g_vnes.powered && !g_vsms.powered);
        assert(!g_led_act && g_led_err);
        send_cmd(&p, JES_DOCK_CMD_POWER, &off, 1, buf, &st);
        assert(st == (0x80u | JES_DOCK_CMD_POWER) && buf[0] == 0 && buf[1] == 0);
        assert(!g_led_act && !g_led_err);
    }
    printf("  [PASS] AP2171 overcurrent fault latch & automatic cut-off verified.\n");
    printf("=== ALL CART DOCK TESTS PASSED! ===\n");
    return 0;
}
