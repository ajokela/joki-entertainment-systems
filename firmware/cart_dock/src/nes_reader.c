#include "dock_hw.h"
#include <string.h>

/* ============================================================================
 * JES NES 72-Pin Cartridge Auto-Prober & Mapper Reader/Writer
 * Supports:
 *   - Mapper 0 (NROM-128 / NROM-256)
 *   - Mapper 1 (MMC1 / SxROM — serial shift register + 8KB WRAM enable)
 *   - Mapper 2 (UxROM — 16KB switchable $8000 + fixed $C000, bus-conflict safe)
 *   - Mapper 3 (CNROM — 8KB CHR banking, bus-conflict safe)
 *   - Mapper 4 (MMC3 / TxROM — 8KB PRG + 1KB/2KB CHR + $A001 WRAM enable)
 *   - Mapper 7 (AxROM — 32KB PRG banking + 1-screen mirroring)
 * ============================================================================ */

static void mmc1_reset(const jes_dock_hal_t *hal) {
    hal->nes_prg_write(0x8000u, 0x80u);
}

static void mmc1_write_reg(const jes_dock_hal_t *hal, uint16_t addr, uint8_t val) {
    for (int i = 0; i < 5; i++) {
        hal->nes_prg_write(addr, (uint8_t)((val >> i) & 1u));
    }
}

/* Bus-conflict-safe write for discrete 74HC161 mappers (UxROM, CNROM, AxROM):
 * scan $8000-$FFFF for a ROM byte matching `val` so ROM & CPU drive identical levels. */
static void discrete_mapper_write(const jes_dock_hal_t *hal, uint8_t val) {
    uint16_t safe_addr = 0x8000u;
    for (uint32_t a = 0x8000u; a <= 0xFFFFu; a++) {
        if (hal->nes_prg_read((uint16_t)a) == val) {
            safe_addr = (uint16_t)a;
            break;
        }
    }
    hal->nes_prg_write(safe_addr, val);
}

static void mmc3_select_prg(const jes_dock_hal_t *hal, uint8_t bank8k) {
    hal->nes_prg_write(0x8000u, 0x06u); /* R6 -> $8000-$9FFF (PRG mode 0) */
    hal->nes_prg_write(0x8001u, bank8k);
}

static void mmc3_select_chr1k(const jes_dock_hal_t *hal, uint8_t bank1k) {
    hal->nes_prg_write(0x8000u, 0x02u); /* R2 -> PPU $1000-$13FF (1KB window) */
    hal->nes_prg_write(0x8001u, bank1k);
}

static void nes_enable_wram(const jes_dock_hal_t *hal, uint8_t mapper, bool write_enable) {
    if (mapper == 1u) {
        /* MMC1: $E000 bit 4 = 0 enables PRG-RAM */
        mmc1_write_reg(hal, 0xE000u, 0x00u);
    } else if (mapper == 4u) {
        /* MMC3: $A001 bit 7 = PRG-RAM enable, bit 6 = write-protect (0=writable) */
        hal->nes_prg_write(0xA001u, write_enable ? 0x80u : 0xC0u);
    }
}

static void nes_disable_wram(const jes_dock_hal_t *hal, uint8_t mapper) {
    if (mapper == 1u) {
        mmc1_write_reg(hal, 0xE000u, 0x10u);
    } else if (mapper == 4u) {
        hal->nes_prg_write(0xA001u, 0x40u); /* Disable + write protect */
    }
}

static bool buf_equal(const uint8_t *a, const uint8_t *b, size_t n) {
    return memcmp(a, b, n) == 0;
}

static void read_prg_slice(const jes_dock_hal_t *hal, uint16_t base, uint8_t *dst, size_t n) {
    for (size_t i = 0; i < n; i++) {
        dst[i] = hal->nes_prg_read((uint16_t)(base + i));
    }
}

static void read_chr_slice(const jes_dock_hal_t *hal, uint16_t base, uint8_t *dst, size_t n) {
    for (size_t i = 0; i < n; i++) {
        dst[i] = hal->nes_chr_read((uint16_t)(base + i));
    }
}

/* Detect nametable mirroring directly from physical CIRAM_A10 & CIRAM_/CE pins! */
static uint8_t nes_detect_mirroring_flags(const jes_dock_hal_t *hal) {
    uint8_t s00 = hal->nes_sense_pins(0x2000u); /* A10=0, A11=0 */
    uint8_t s01 = hal->nes_sense_pins(0x2400u); /* A10=1, A11=0 */
    uint8_t s10 = hal->nes_sense_pins(0x2800u); /* A10=0, A11=1 */
    uint8_t flags = 0;

    /* If CIRAM_/CE stays high at $2000, cartridge provides its own 4-screen VRAM */
    if ((s00 & 0x02u) && (s01 & 0x02u)) {
        flags |= JES_CART_FLAG_FOUR_SCREEN;
        return flags;
    }

    uint8_t a10_00 = s00 & 1u;
    uint8_t a10_01 = s01 & 1u;
    uint8_t a10_10 = s10 & 1u;
    /* Vertical mirroring: CIRAM_A10 follows PPU A10 */
    if (a10_01 != a10_00 && a10_10 == a10_00) {
        flags |= JES_CART_FLAG_VERT_MIRROR;
    }
    return flags;
}

/* Non-destructive check for CHR-RAM at PPU $0000 */
static bool nes_detect_chr_ram(const jes_dock_hal_t *hal) {
    uint8_t orig = hal->nes_chr_read(0x0000u);
    uint8_t inv  = (uint8_t)(orig ^ 0x5Au);
    hal->nes_chr_write(0x0000u, inv);
    uint8_t chk  = hal->nes_chr_read(0x0000u);
    hal->nes_chr_write(0x0000u, orig);
    return (chk == inv);
}

/* Non-destructive check for battery-backed WRAM at CPU $6000-$7FFF */
static bool nes_detect_wram(const jes_dock_hal_t *hal, uint8_t mapper) {
    nes_enable_wram(hal, mapper, true);
    uint8_t orig0 = hal->nes_prg_read(0x6000u);
    uint8_t orig1 = hal->nes_prg_read(0x7FFFu);
    uint8_t test0 = (uint8_t)(orig0 ^ 0xA5u);
    uint8_t test1 = (uint8_t)(orig1 ^ 0x3Cu);
    hal->nes_prg_write(0x6000u, test0);
    hal->nes_prg_write(0x7FFFu, test1);
    bool ok = (hal->nes_prg_read(0x6000u) == test0) &&
              (hal->nes_prg_read(0x7FFFu) == test1);
    /* Always restore original bytes to protect user's vintage save! */
    hal->nes_prg_write(0x6000u, orig0);
    hal->nes_prg_write(0x7FFFu, orig1);
    nes_disable_wram(hal, mapper);
    return ok;
}

jes_dock_err_t jes_nes_probe(const jes_dock_hal_t *hal, jes_cart_info_t *out) {
    if (!hal || !out) return JES_DOCK_ERR_BAD_ARG;
    if (!hal->is_powered()) return JES_DOCK_ERR_NO_POWER;
    if (hal->is_fault()) return JES_DOCK_ERR_OVERCURRENT;

    memset(out, 0, sizeof(*out));
    out->dock_type = JES_DOCK_TYPE_NES_72PIN;

    /* Run 16 M2 clocks so mapper ASICs exit reset cleanly */
    hal->nes_m2_idle_cycles(16);

    uint8_t sig_b0[64], sig_b1[64], sig_hi[64], tmp[64];
    read_prg_slice(hal, 0x8000u, sig_b0, 64);
    read_prg_slice(hal, 0xC000u, sig_hi, 64);

    /* Quick empty-slot sanity check: all 0xFF or all 0x00 across vectors & start */
    uint8_t vec[6];
    read_prg_slice(hal, 0xFFFAu, vec, 6);
    bool all_ff = true, all_00 = true;
    for (int i = 0; i < 6; i++) {
        if (vec[i] != 0xFFu) all_ff = false;
        if (vec[i] != 0x00u) all_00 = false;
    }
    if (all_ff || all_00) {
        return JES_DOCK_ERR_NO_CART;
    }

    uint8_t mapper = 0u;
    uint32_t prg_size = 32768u;
    uint32_t chr_size = 8192u;
    bool is_chr_ram = nes_detect_chr_ram(hal);
    uint8_t flags = nes_detect_mirroring_flags(hal);
    if (is_chr_ram) {
        flags |= JES_CART_FLAG_CHR_RAM;
        chr_size = 0u;
    }

    /* 1. Probe MMC3 (Mapper 4): select PRG R6=0 vs R6=1 and check $8000 change */
    mmc3_select_prg(hal, 0u);
    read_prg_slice(hal, 0x8000u, sig_b0, 64);
    mmc3_select_prg(hal, 1u);
    read_prg_slice(hal, 0x8000u, sig_b1, 64);
    if (!buf_equal(sig_b0, sig_b1, 64)) {
        /* Confirm MMC3 vs MMC1: MMC3 changes $8000 in 2 writes without 5-bit shift */
        mapper = 4u;
        /* Measure PRG size (64 KB .. 512 KB) by finding first bank mirroring bank 0 */
        prg_size = 524288u;
        for (uint32_t banks8k = 8u; banks8k <= 64u; banks8k <<= 1) {
            mmc3_select_prg(hal, (uint8_t)banks8k);
            read_prg_slice(hal, 0x8000u, tmp, 64);
            if (buf_equal(tmp, sig_b0, 64)) {
                prg_size = banks8k * 8192u;
                break;
            }
        }
        mmc3_select_prg(hal, 0u);
        if (!is_chr_ram) {
            uint8_t c0[64];
            mmc3_select_chr1k(hal, 0u);
            read_chr_slice(hal, 0x1000u, c0, 64);
            chr_size = 262144u;
            for (uint32_t banks1k = 8u; banks1k <= 256u; banks1k <<= 1) {
                if (banks1k == 256u) { chr_size = 262144u; break; }
                mmc3_select_chr1k(hal, (uint8_t)banks1k);
                read_chr_slice(hal, 0x1000u, tmp, 64);
                if (buf_equal(tmp, c0, 64)) {
                    chr_size = banks1k * 1024u;
                    break;
                }
            }
            mmc3_select_chr1k(hal, 0u);
        }
    } else {
        /* 2. Probe MMC1 (Mapper 1): reset shift reg, set PRG mode 3 ($8000 switchable), test bank 0 vs 1 */
        mmc1_reset(hal);
        mmc1_write_reg(hal, 0x8000u, 0x0Cu); /* 16KB switch at $8000, fixed last at $C000 */
        mmc1_write_reg(hal, 0xE000u, 0x00u);
        read_prg_slice(hal, 0x8000u, sig_b0, 64);
        mmc1_write_reg(hal, 0xE000u, 0x01u);
        read_prg_slice(hal, 0x8000u, sig_b1, 64);
        if (!buf_equal(sig_b0, sig_b1, 64)) {
            mapper = 1u;
            prg_size = 262144u;
            for (uint32_t banks16k = 2u; banks16k <= 16u; banks16k <<= 1) {
                if (banks16k == 16u) { prg_size = 262144u; break; }
                mmc1_write_reg(hal, 0xE000u, (uint8_t)banks16k);
                read_prg_slice(hal, 0x8000u, tmp, 64);
                if (buf_equal(tmp, sig_b0, 64)) {
                    prg_size = banks16k * 16384u;
                    break;
                }
            }
            mmc1_write_reg(hal, 0xE000u, 0x00u);
            if (!is_chr_ram) {
                uint8_t c0[64];
                mmc1_write_reg(hal, 0xA000u, 0x00u);
                read_chr_slice(hal, 0x0000u, c0, 64);
                chr_size = 131072u;
                for (uint32_t banks4k = 2u; banks4k <= 32u; banks4k <<= 1) {
                    if (banks4k == 32u) { chr_size = 131072u; break; }
                    mmc1_write_reg(hal, 0xA000u, (uint8_t)banks4k);
                    read_chr_slice(hal, 0x0000u, tmp, 64);
                    if (buf_equal(tmp, c0, 64)) {
                        chr_size = banks4k * 4096u;
                        break;
                    }
                }
                mmc1_write_reg(hal, 0xA000u, 0x00u);
            }
        } else {
            /* 3. Probe UxROM (Mapper 2) / AxROM (Mapper 7) via discrete write */
            discrete_mapper_write(hal, 0u);
            read_prg_slice(hal, 0x8000u, sig_b0, 64);
            read_prg_slice(hal, 0xC000u, sig_hi, 64);
            discrete_mapper_write(hal, 1u);
            read_prg_slice(hal, 0x8000u, sig_b1, 64);
            read_prg_slice(hal, 0xC000u, tmp, 64);
            if (!buf_equal(sig_b0, sig_b1, 64)) {
                if (!buf_equal(sig_hi, tmp, 64)) {
                    /* Both $8000 and $C000 switched -> 32KB AxROM (Mapper 7) */
                    mapper = 7u;
                    prg_size = 262144u;
                    for (uint32_t banks32k = 2u; banks32k <= 8u; banks32k <<= 1) {
                        discrete_mapper_write(hal, (uint8_t)banks32k);
                        read_prg_slice(hal, 0x8000u, tmp, 64);
                        if (buf_equal(tmp, sig_b0, 64)) {
                            prg_size = banks32k * 32768u;
                            break;
                        }
                    }
                } else {
                    /* Only $8000 switched -> 16KB UxROM (Mapper 2) */
                    mapper = 2u;
                    prg_size = 262144u;
                    for (uint32_t banks16k = 2u; banks16k <= 16u; banks16k <<= 1) {
                        discrete_mapper_write(hal, (uint8_t)banks16k);
                        read_prg_slice(hal, 0x8000u, tmp, 64);
                        if (buf_equal(tmp, sig_b0, 64)) {
                            prg_size = banks16k * 16384u;
                            break;
                        }
                    }
                }
                discrete_mapper_write(hal, 0u);
            } else {
                /* 4. NROM-128 vs NROM-256 vs CNROM (Mapper 3) */
                prg_size = buf_equal(sig_b0, sig_hi, 64) ? 16384u : 32768u;
                if (!is_chr_ram) {
                    uint8_t c0[64], c1[64];
                    discrete_mapper_write(hal, 0u);
                    read_chr_slice(hal, 0x0000u, c0, 64);
                    discrete_mapper_write(hal, 1u);
                    read_chr_slice(hal, 0x0000u, c1, 64);
                    if (!buf_equal(c0, c1, 64)) {
                        mapper = 3u;
                        chr_size = 32768u;
                        for (uint32_t banks8k = 2u; banks8k <= 4u; banks8k <<= 1) {
                            discrete_mapper_write(hal, (uint8_t)banks8k);
                            read_chr_slice(hal, 0x0000u, tmp, 64);
                            if (buf_equal(tmp, c0, 64)) {
                                chr_size = banks8k * 8192u;
                                break;
                            }
                        }
                    }
                    discrete_mapper_write(hal, 0u);
                }
            }
        }
    }

    if (nes_detect_wram(hal, mapper)) {
        flags |= JES_CART_FLAG_HAS_SRAM;
        out->sram_size = 8192u;
    }

    /* Quick CRC-32 fingerprint over first 4 KB of PRG bank 0 */
    uint32_t crc = 0u;
    uint8_t chunk[256];
    for (uint32_t off = 0; off < 4096u; off += 256u) {
        if (jes_nes_read_prg(hal, mapper, off, chunk, 256u) == JES_DOCK_OK) {
            crc = jes_dock_crc32_update(crc, chunk, 256u);
        }
    }

    out->mapper_id    = mapper;
    out->flags        = flags;
    out->prg_size     = prg_size;
    out->chr_size     = chr_size;
    out->header_crc32 = crc;

    /* Build authentic 16-byte iNES header */
    out->ines_header[0] = 'N';
    out->ines_header[1] = 'E';
    out->ines_header[2] = 'S';
    out->ines_header[3] = 0x1Au;
    out->ines_header[4] = (uint8_t)(prg_size / 16384u);
    out->ines_header[5] = (uint8_t)(chr_size / 8192u);
    uint8_t f6 = (uint8_t)((mapper & 0x0Fu) << 4);
    if (flags & JES_CART_FLAG_VERT_MIRROR) f6 |= 0x01u;
    if (flags & JES_CART_FLAG_HAS_SRAM)    f6 |= 0x02u;
    if (flags & JES_CART_FLAG_FOUR_SCREEN) f6 |= 0x08u;
    out->ines_header[6] = f6;
    out->ines_header[7] = (uint8_t)(mapper & 0xF0u);
    return JES_DOCK_OK;
}

jes_dock_err_t jes_nes_read_prg(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, uint8_t *dst, uint16_t len) {
    if (!hal || !dst || len == 0u) return JES_DOCK_ERR_BAD_ARG;
    if (!hal->is_powered()) return JES_DOCK_ERR_NO_POWER;

    uint32_t cur_bank = 0xFFFFFFFFu;
    for (uint16_t i = 0; i < len; i++) {
        uint32_t pos = offset + i;
        uint16_t cpu_addr;
        if (mapper == 0u || mapper == 3u) {
            cpu_addr = (uint16_t)(0x8000u + (pos & 0x7FFFu));
        } else if (mapper == 1u) {
            uint32_t bank16k = pos >> 14;
            if (bank16k != cur_bank) {
                mmc1_reset(hal);
                mmc1_write_reg(hal, 0x8000u, 0x0Cu);
                mmc1_write_reg(hal, 0xE000u, (uint8_t)(bank16k & 0x0Fu));
                cur_bank = bank16k;
            }
            cpu_addr = (uint16_t)(0x8000u + (pos & 0x3FFFu));
        } else if (mapper == 2u) {
            uint32_t bank16k = pos >> 14;
            if (bank16k != cur_bank) {
                discrete_mapper_write(hal, (uint8_t)bank16k);
                cur_bank = bank16k;
            }
            cpu_addr = (uint16_t)(0x8000u + (pos & 0x3FFFu));
        } else if (mapper == 4u) {
            uint32_t bank8k = pos >> 13;
            if (bank8k != cur_bank) {
                mmc3_select_prg(hal, (uint8_t)(bank8k & 0x3Fu));
                cur_bank = bank8k;
            }
            cpu_addr = (uint16_t)(0x8000u + (pos & 0x1FFFu));
        } else if (mapper == 7u) {
            uint32_t bank32k = pos >> 15;
            if (bank32k != cur_bank) {
                discrete_mapper_write(hal, (uint8_t)(bank32k & 0x07u));
                cur_bank = bank32k;
            }
            cpu_addr = (uint16_t)(0x8000u + (pos & 0x7FFFu));
        } else {
            return JES_DOCK_ERR_UNSUPPORTED;
        }
        dst[i] = hal->nes_prg_read(cpu_addr);
    }
    return JES_DOCK_OK;
}

jes_dock_err_t jes_nes_read_chr(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, uint8_t *dst, uint16_t len) {
    if (!hal || !dst || len == 0u) return JES_DOCK_ERR_BAD_ARG;
    if (!hal->is_powered()) return JES_DOCK_ERR_NO_POWER;

    uint32_t cur_bank = 0xFFFFFFFFu;
    for (uint16_t i = 0; i < len; i++) {
        uint32_t pos = offset + i;
        uint16_t ppu_addr;
        if (mapper == 0u || mapper == 2u || mapper == 7u) {
            ppu_addr = (uint16_t)(pos & 0x1FFFu);
        } else if (mapper == 1u) {
            uint32_t bank4k = pos >> 12;
            if (bank4k != cur_bank) {
                mmc1_reset(hal);
                mmc1_write_reg(hal, 0x8000u, 0x1Cu); /* 4KB CHR banking mode */
                mmc1_write_reg(hal, 0xA000u, (uint8_t)(bank4k & 0x1Fu));
                cur_bank = bank4k;
            }
            ppu_addr = (uint16_t)(pos & 0x0FFFu);
        } else if (mapper == 3u) {
            uint32_t bank8k = pos >> 13;
            if (bank8k != cur_bank) {
                discrete_mapper_write(hal, (uint8_t)(bank8k & 0x03u));
                cur_bank = bank8k;
            }
            ppu_addr = (uint16_t)(pos & 0x1FFFu);
        } else if (mapper == 4u) {
            uint32_t bank1k = pos >> 10;
            if (bank1k != cur_bank) {
                mmc3_select_chr1k(hal, (uint8_t)(bank1k & 0xFFu));
                cur_bank = bank1k;
            }
            ppu_addr = (uint16_t)(0x1000u + (pos & 0x03FFu));
        } else {
            return JES_DOCK_ERR_UNSUPPORTED;
        }
        dst[i] = hal->nes_chr_read(ppu_addr);
    }
    return JES_DOCK_OK;
}

jes_dock_err_t jes_nes_read_sram(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, uint8_t *dst, uint16_t len) {
    if (!hal || !dst || offset + len > 8192u) return JES_DOCK_ERR_BAD_ARG;
    if (!hal->is_powered()) return JES_DOCK_ERR_NO_POWER;

    nes_enable_wram(hal, mapper, false);
    for (uint16_t i = 0; i < len; i++) {
        dst[i] = hal->nes_prg_read((uint16_t)(0x6000u + offset + i));
    }
    nes_disable_wram(hal, mapper);
    return JES_DOCK_OK;
}

jes_dock_err_t jes_nes_write_sram(const jes_dock_hal_t *hal, uint8_t mapper, uint32_t offset, const uint8_t *src, uint16_t len) {
    if (!hal || !src || offset + len > 8192u) return JES_DOCK_ERR_BAD_ARG;
    if (!hal->is_powered()) return JES_DOCK_ERR_NO_POWER;

    nes_enable_wram(hal, mapper, true);
    for (uint16_t i = 0; i < len; i++) {
        hal->nes_prg_write((uint16_t)(0x6000u + offset + i), src[i]);
    }
    nes_disable_wram(hal, mapper);
    return JES_DOCK_OK;
}
