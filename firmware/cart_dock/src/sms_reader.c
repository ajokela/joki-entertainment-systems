#include "dock_hw.h"
#include <string.h>

/* ============================================================================
 * JES SMS 50-Pin Cartridge Auto-Prober & Mapper Reader/Writer
 * Supports:
 *   - Unbanked 8 KB / 16 KB / 32 KB / 48 KB Sega Master System cartridges
 *   - Standard Sega Mapper (315-5235 / $FFFC-$FFFF, up to 1 MB + 8/16/32 KB SRAM)
 *   - Codemasters Mapper ($0000 / $4000 / $8000, up to 512 KB)
 * ============================================================================ */

static void sega_map_slot2(const jes_dock_hal_t *hal, uint8_t bank16k) {
    hal->sms_mem_write(0xFFFCu, 0x00u);   /* Disable cart SRAM overlay */
    hal->sms_mem_write(0xFFFFu, bank16k); /* Map 16KB bank into $8000-$BFFF */
}

static void sega_enable_sram(const jes_dock_hal_t *hal, uint8_t bank_sel) {
    /* $FFFC bit 3 = enable cart SRAM at $8000-$BFFF; bit 2 = 16KB SRAM bank 0/1 */
    hal->sms_mem_write(0xFFFCu, (uint8_t)(0x08u | ((bank_sel & 1u) << 2)));
}

static void sega_disable_sram(const jes_dock_hal_t *hal) {
    hal->sms_mem_write(0xFFFCu, 0x00u);
}

static void sms_read_slice(const jes_dock_hal_t *hal, uint16_t addr, uint8_t *dst, size_t n) {
    for (size_t i = 0; i < n; i++) {
        dst[i] = hal->sms_mem_read((uint16_t)(addr + i));
    }
}

static uint32_t sms_header_size_bytes(uint8_t size_code) {
    switch (size_code & 0x0Fu) {
        case 0x0Au: return 8192u;
        case 0x0Bu: return 16384u;
        case 0x0Cu: return 32768u;
        case 0x0Du: return 49152u;
        case 0x0Eu: return 65536u;
        case 0x0Fu: return 131072u;
        case 0x00u: return 262144u;
        case 0x01u: return 524288u;
        case 0x02u: return 1048576u;
        default:    return 0u;
    }
}

static bool sms_check_tmr_sega(const uint8_t hdr[16]) {
    return memcmp(hdr, "TMR SEGA", 8) == 0;
}

static uint32_t sms_probe_sram(const jes_dock_hal_t *hal) {
    sega_enable_sram(hal, 0u);
    uint8_t o0 = hal->sms_mem_read(0x8000u);
    uint8_t o1 = hal->sms_mem_read(0x9FFFu);
    uint8_t t0 = (uint8_t)(o0 ^ 0x5Au);
    uint8_t t1 = (uint8_t)(o1 ^ 0xA5u);
    hal->sms_mem_write(0x8000u, t0);
    hal->sms_mem_write(0x9FFFu, t1);
    bool has_8k = (hal->sms_mem_read(0x8000u) == t0) &&
                  (hal->sms_mem_read(0x9FFFu) == t1);
    hal->sms_mem_write(0x8000u, o0);
    hal->sms_mem_write(0x9FFFu, o1);

    uint32_t sram_size = 0u;
    if (has_8k) {
        sram_size = 8192u;
        /* Check if $A000-$BFFF is distinct from $8000-$9FFF (16KB SRAM) */
        uint8_t oa = hal->sms_mem_read(0xA000u);
        uint8_t ob = hal->sms_mem_read(0x8000u);
        hal->sms_mem_write(0xA000u, (uint8_t)(oa ^ 0x33u));
        if (hal->sms_mem_read(0xA000u) == (uint8_t)(oa ^ 0x33u) &&
            hal->sms_mem_read(0x8000u) == ob) {
            sram_size = 16384u;
        }
        hal->sms_mem_write(0xA000u, oa);

        /* Check second 16KB SRAM page via $FFFC bit 2 (32KB SRAM, e.g. Phantasy Star) */
        if (sram_size == 16384u) {
            uint8_t p0_orig = hal->sms_mem_read(0x8000u);
            sega_enable_sram(hal, 1u);
            uint8_t p1_orig = hal->sms_mem_read(0x8000u);
            hal->sms_mem_write(0x8000u, (uint8_t)(p1_orig ^ 0xC3u));
            bool p1_ok = (hal->sms_mem_read(0x8000u) == (uint8_t)(p1_orig ^ 0xC3u));
            sega_enable_sram(hal, 0u);
            bool p0_untouched = (hal->sms_mem_read(0x8000u) == p0_orig);
            sega_enable_sram(hal, 1u);
            hal->sms_mem_write(0x8000u, p1_orig);
            if (p1_ok && p0_untouched) {
                sram_size = 32768u;
            }
        }
    }
    sega_disable_sram(hal);
    return sram_size;
}

jes_dock_err_t jes_sms_probe(const jes_dock_hal_t *hal, jes_cart_info_t *out) {
    if (!hal || !out) return JES_DOCK_ERR_BAD_ARG;
    if (!hal->is_powered()) return JES_DOCK_ERR_NO_POWER;
    if (hal->is_fault()) return JES_DOCK_ERR_OVERCURRENT;

    memset(out, 0, sizeof(*out));
    out->dock_type = JES_DOCK_TYPE_SMS_50PIN;

    hal->sms_reset_pulse();
    /* Initialize standard Sega Mapper defaults */
    hal->sms_mem_write(0xFFFCu, 0x00u);
    hal->sms_mem_write(0xFFFDu, 0x00u);
    hal->sms_mem_write(0xFFFEu, 0x01u);
    hal->sms_mem_write(0xFFFFu, 0x02u);

    uint8_t bank0_sig[64], bank1_sig[64], tmp[64];
    sms_read_slice(hal, 0x0000u, bank0_sig, 64);

    /* Empty-slot check */
    bool all_ff = true, all_00 = true;
    for (int i = 0; i < 64; i++) {
        if (bank0_sig[i] != 0xFFu) all_ff = false;
        if (bank0_sig[i] != 0x00u) all_00 = false;
    }
    if (all_ff || all_00) {
        return JES_DOCK_ERR_NO_CART;
    }

    /* Check TMR SEGA header at $7FF0, $3FF0, or $1FF0 */
    uint8_t hdr[16];
    uint16_t hdr_addrs[3] = { 0x7FF0u, 0x3FF0u, 0x1FF0u };
    uint32_t hdr_declared_size = 0u;
    for (int h = 0; h < 3; h++) {
        sms_read_slice(hal, hdr_addrs[h], hdr, 16);
        if (sms_check_tmr_sega(hdr)) {
            out->flags |= JES_CART_FLAG_TMR_SEGA;
            out->sms_region = (uint8_t)(hdr[15] >> 4);
            hdr_declared_size = sms_header_size_bytes(hdr[15]);
            memcpy(out->ines_header, hdr, 16);
            break;
        }
    }

    /* Detect Sega Mapper vs Codemasters vs unbanked ROM size by probing bank aliasing */
    uint8_t mapper = 0u; /* 0 = Standard Sega Mapper / unbanked */
    uint32_t rom_size = 32768u;

    sega_map_slot2(hal, 0u);
    sms_read_slice(hal, 0x8000u, bank0_sig, 64);
    sega_map_slot2(hal, 1u);
    sms_read_slice(hal, 0x8000u, bank1_sig, 64);

    if (memcmp(bank0_sig, bank1_sig, 64) != 0) {
        /* Active Sega Mapper! Walk powers of 2 from 32KB (2 banks) up to 1MB (64 banks) */
        rom_size = 1048576u;
        for (uint32_t banks16k = 2u; banks16k <= 64u; banks16k <<= 1) {
            if (banks16k == 64u) { rom_size = 1048576u; break; }
            sega_map_slot2(hal, (uint8_t)banks16k);
            sms_read_slice(hal, 0x8000u, tmp, 64);
            if (memcmp(tmp, bank0_sig, 64) == 0) {
                rom_size = banks16k * 16384u;
                break;
            }
        }
        sega_map_slot2(hal, 2u);
    } else {
        /* Try Codemasters mapper ($8000 write selects slot 2 bank) */
        hal->sms_mem_write(0x8000u, 0u);
        sms_read_slice(hal, 0x8000u, bank0_sig, 64);
        hal->sms_mem_write(0x8000u, 1u);
        sms_read_slice(hal, 0x8000u, bank1_sig, 64);
        if (memcmp(bank0_sig, bank1_sig, 64) != 0) {
            mapper = 1u;
            out->flags |= JES_CART_FLAG_CODEMASTERS;
            rom_size = 524288u;
            for (uint32_t banks16k = 2u; banks16k <= 32u; banks16k <<= 1) {
                hal->sms_mem_write(0x8000u, (uint8_t)banks16k);
                sms_read_slice(hal, 0x8000u, tmp, 64);
                if (memcmp(tmp, bank0_sig, 64) == 0) {
                    rom_size = banks16k * 16384u;
                    break;
                }
            }
            hal->sms_mem_write(0x8000u, 2u);
        } else {
            /* Unbanked 8KB / 16KB / 32KB / 48KB ROM */
            uint8_t s0[64], s2k[64], s4k[64];
            sms_read_slice(hal, 0x0000u, s0, 64);
            sms_read_slice(hal, 0x2000u, s2k, 64);
            sms_read_slice(hal, 0x4000u, s4k, 64);
            if (memcmp(s0, s2k, 64) == 0) {
                rom_size = 8192u;
            } else if (memcmp(s0, s4k, 64) == 0) {
                rom_size = 16384u;
            } else if (hdr_declared_size == 49152u) {
                rom_size = 49152u;
            } else {
                rom_size = 32768u;
            }
        }
    }

    if (mapper == 0u) {
        out->sram_size = sms_probe_sram(hal);
        if (out->sram_size > 0u) {
            out->flags |= JES_CART_FLAG_HAS_SRAM;
        }
    }

    /* Fingerprint CRC-32 over first 4 KB */
    uint32_t crc = 0u;
    uint8_t chunk[256];
    for (uint32_t off = 0; off < 4096u; off += 256u) {
        if (jes_sms_read_rom(hal, mapper, off, chunk, 256u) == JES_DOCK_OK) {
            crc = jes_dock_crc32_update(crc, chunk, 256u);
        }
    }

    out->mapper_id    = mapper;
    out->prg_size     = rom_size;
    out->chr_size     = 0u;
    out->header_crc32 = crc;
    return JES_DOCK_OK;
}

jes_dock_err_t jes_sms_read_rom(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, uint8_t *dst, uint16_t len) {
    if (!hal || !dst || len == 0u) return JES_DOCK_ERR_BAD_ARG;
    if (!hal->is_powered()) return JES_DOCK_ERR_NO_POWER;

    uint32_t cur_bank = 0xFFFFFFFFu;
    for (uint16_t i = 0; i < len; i++) {
        uint32_t pos = offset + i;
        uint16_t addr;
        if (pos < 32768u && mapper == 0u) {
            /* Direct unbanked access to $0000-$7FFF (works for 8KB/16KB/32KB & Sega Mapper bank 0/1) */
            if (cur_bank != 0xFFFFFFFEu) {
                hal->sms_mem_write(0xFFFCu, 0x00u);
                hal->sms_mem_write(0xFFFDu, 0x00u);
                hal->sms_mem_write(0xFFFEu, 0x01u);
                cur_bank = 0xFFFFFFFEu;
            }
            addr = (uint16_t)pos;
        } else {
            uint32_t bank16k = pos >> 14;
            if (bank16k != cur_bank) {
                if (mapper == 0u) {
                    sega_map_slot2(hal, (uint8_t)(bank16k & 0x3Fu));
                } else {
                    hal->sms_mem_write(0x8000u, (uint8_t)(bank16k & 0x3Fu));
                }
                cur_bank = bank16k;
            }
            addr = (uint16_t)(0x8000u + (pos & 0x3FFFu));
        }
        dst[i] = hal->sms_mem_read(addr);
    }
    return JES_DOCK_OK;
}

jes_dock_err_t jes_sms_read_sram(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, uint8_t *dst, uint16_t len) {
    if (!hal || !dst || mapper != 0u || offset + len > 32768u) return JES_DOCK_ERR_BAD_ARG;
    if (!hal->is_powered()) return JES_DOCK_ERR_NO_POWER;

    uint32_t cur_page = 0xFFFFFFFFu;
    for (uint16_t i = 0; i < len; i++) {
        uint32_t pos = offset + i;
        uint32_t page = pos >> 14;
        if (page != cur_page) {
            sega_enable_sram(hal, (uint8_t)page);
            cur_page = page;
        }
        dst[i] = hal->sms_mem_read((uint16_t)(0x8000u + (pos & 0x3FFFu)));
    }
    sega_disable_sram(hal);
    return JES_DOCK_OK;
}

jes_dock_err_t jes_sms_write_sram(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, const uint8_t *src, uint16_t len) {
    if (!hal || !src || mapper != 0u || offset + len > 32768u) return JES_DOCK_ERR_BAD_ARG;
    if (!hal->is_powered()) return JES_DOCK_ERR_NO_POWER;

    uint32_t cur_page = 0xFFFFFFFFu;
    for (uint16_t i = 0; i < len; i++) {
        uint32_t pos = offset + i;
        uint32_t page = pos >> 14;
        if (page != cur_page) {
            sega_enable_sram(hal, (uint8_t)page);
            cur_page = page;
        }
        hal->sms_mem_write((uint16_t)(0x8000u + (pos & 0x3FFFu)), src[i]);
    }
    sega_disable_sram(hal);
    return JES_DOCK_OK;
}
