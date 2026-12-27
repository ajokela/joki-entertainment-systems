#include "jacc_cart_bridge.h"
#include <string.h>

void jacc_client_init(jacc_cart_client_t *c, jacc_transport_t txrx) {
    memset(c, 0, sizeof(*c));
    c->txrx = txrx;
}

static bool jacc_xfer(jacc_cart_client_t *c, uint8_t cmd,
                      const uint8_t *pl, uint16_t plen,
                      uint8_t *rsp_pl, size_t rsp_cap, uint16_t *out_len) {
    uint8_t hdr[8];
    uint8_t tail[2];
    c->seq++;
    hdr[0] = JES_DOCK_MAGIC0;
    hdr[1] = JES_DOCK_MAGIC1;
    hdr[2] = JES_DOCK_MAGIC2;
    hdr[3] = JES_DOCK_MAGIC3;
    hdr[4] = cmd;
    hdr[5] = c->seq;
    hdr[6] = (uint8_t)(plen & 0xFFu);
    hdr[7] = (uint8_t)(plen >> 8);

    uint16_t crc = 0xFFFFu;
    /* Incremental CRC-16 over [hdr[4..7] + pl] */
    for (int i = 4; i < 8; i++) {
        crc ^= (uint16_t)hdr[i] << 8;
        for (int b = 0; b < 8; b++) crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    for (uint16_t i = 0; i < plen; i++) {
        crc ^= (uint16_t)pl[i] << 8;
        for (int b = 0; b < 8; b++) crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    tail[0] = (uint8_t)(crc & 0xFFu);
    tail[1] = (uint8_t)(crc >> 8);

    if (c->txrx.write_bytes(hdr, 8u, c->txrx.ctx) != 8u) return false;
    if (plen > 0 && c->txrx.write_bytes(pl, plen, c->txrx.ctx) != plen) return false;
    if (c->txrx.write_bytes(tail, 2u, c->txrx.ctx) != 2u) return false;

    uint8_t rhdr[8], rcrc_bytes[2];
    if (c->txrx.read_bytes(rhdr, 8u, 1000u, c->txrx.ctx) != 8u) return false;
    if (rhdr[0] != JES_DOCK_MAGIC0 || rhdr[1] != JES_DOCK_MAGIC1 ||
        rhdr[2] != JES_DOCK_MAGIC2 || rhdr[3] != JES_DOCK_MAGIC3) return false;
    if (rhdr[5] != c->seq) return false;

    uint16_t rlen = (uint16_t)rhdr[6] | ((uint16_t)rhdr[7] << 8);
    if (rlen > rsp_cap) return false;
    if (rlen > 0 && c->txrx.read_bytes(rsp_pl, rlen, 1000u, c->txrx.ctx) != rlen) return false;
    if (c->txrx.read_bytes(rcrc_bytes, 2u, 1000u, c->txrx.ctx) != 2u) return false;

    uint16_t rcrc = (uint16_t)rcrc_bytes[0] | ((uint16_t)rcrc_bytes[1] << 8);
    uint16_t calc = 0xFFFFu;
    for (int i = 4; i < 8; i++) {
        calc ^= (uint16_t)rhdr[i] << 8;
        for (int b = 0; b < 8; b++) calc = (calc & 0x8000u) ? (uint16_t)((calc << 1) ^ 0x1021u) : (uint16_t)(calc << 1);
    }
    for (uint16_t i = 0; i < rlen; i++) {
        calc ^= (uint16_t)rsp_pl[i] << 8;
        for (int b = 0; b < 8; b++) calc = (calc & 0x8000u) ? (uint16_t)((calc << 1) ^ 0x1021u) : (uint16_t)(calc << 1);
    }
    if (rcrc != calc) return false;
    if (rhdr[4] != (uint8_t)(0x80u | cmd)) return false;
    if (out_len) *out_len = rlen;
    return true;
}

static bool jacc_read_stream(jacc_cart_client_t *c, uint8_t cmd, uint8_t mapper,
                             uint8_t *dst, uint32_t total_len) {
    uint32_t off = 0;
    while (off < total_len) {
        uint16_t chunk = (uint16_t)((total_len - off) > 2048u ? 2048u : (total_len - off));
        jes_cart_rw_req_t rq = { off, chunk, mapper, 0 };
        uint16_t got = 0;
        if (!jacc_xfer(c, cmd, (const uint8_t *)&rq, sizeof(rq), dst + off, chunk, &got)) {
            return false;
        }
        if (got != chunk) return false;
        off += chunk;
    }
    return true;
}

bool jacc_load_inserted_cartridge(jacc_cart_client_t *c,
                                  jes_system_t *sys,
                                  uint8_t *rom_buf,
                                  size_t rom_cap) {
    uint16_t rlen = 0;
    uint8_t tmp[64];

    if (!jacc_xfer(c, JES_DOCK_CMD_IDENTIFY, NULL, 0, (uint8_t *)&c->ident, sizeof(c->ident), &rlen)) {
        return false;
    }
    c->dock_present = true;

    uint8_t pwr_on = 1u, pwr_off = 0u;
    if (!jacc_xfer(c, JES_DOCK_CMD_POWER, &pwr_on, 1u, tmp, sizeof(tmp), &rlen)) {
        return false;
    }

    bool ok = false;
    if (jacc_xfer(c, JES_DOCK_CMD_PROBE_CART, NULL, 0, (uint8_t *)&c->cart_info, sizeof(c->cart_info), &rlen)) {
        const jes_cart_info_t *ci = &c->cart_info;
        if (ci->dock_type == JES_DOCK_TYPE_NES_72PIN) {
            size_t total = 16u + ci->prg_size + ci->chr_size;
            if (total <= rom_cap) {
                c->staged = true;
                memcpy(rom_buf, ci->ines_header, 16u);
                if (jacc_read_stream(c, JES_DOCK_CMD_READ_PRG, ci->mapper_id, rom_buf + 16u, ci->prg_size)) {
                    bool chr_ok = (ci->chr_size == 0u) ||
                        jacc_read_stream(c, JES_DOCK_CMD_READ_CHR, ci->mapper_id, rom_buf + 16u + ci->prg_size, ci->chr_size);
                    if (chr_ok && jes_load_rom_image(sys, rom_buf, total)) {
                        ok = true;
                        if (ci->sram_size > 0u && ci->sram_size <= sizeof(sys->wram)) {
                            /* Without its save the game would start blank, and write that into the cartridge later */
                            ok = jacc_read_stream(c, JES_DOCK_CMD_READ_SRAM, ci->mapper_id, sys->wram, ci->sram_size);
                        }
                    }
                }
            }
        } else if (ci->dock_type == JES_DOCK_TYPE_SMS_50PIN) {
            if (ci->prg_size <= rom_cap) {
                c->staged = true;
                if (jacc_read_stream(c, JES_DOCK_CMD_READ_PRG, ci->mapper_id, rom_buf, ci->prg_size)) {
                    if (jes_load_sms_rom(sys, rom_buf, ci->prg_size)) {
                        jes_sms_set_mapper(sys, ci->mapper_id);
                        ok = true;
                        if (ci->sram_size > 0u && ci->sram_size <= sizeof(sys->wram)) {
                            /* Without its save the game would start blank, and write that into the cartridge later */
                            ok = jacc_read_stream(c, JES_DOCK_CMD_READ_SRAM, ci->mapper_id, sys->wram, ci->sram_size);
                        }
                    }
                }
            }
        }
    }

    /* Always gracefully power down the cartridge slot after staging into JES PSRAM! */
    (void)jacc_xfer(c, JES_DOCK_CMD_POWER, &pwr_off, 1u, tmp, sizeof(tmp), &rlen);
    return ok;
}

bool jacc_sync_sram_to_cartridge(jacc_cart_client_t *c, const jes_system_t *sys) {
    if (!c->dock_present || c->cart_info.sram_size == 0u) return false;
    uint8_t pwr_on = 1u, pwr_off = 0u, tmp[16];
    uint16_t rlen = 0;
    if (!jacc_xfer(c, JES_DOCK_CMD_POWER, &pwr_on, 1u, tmp, sizeof(tmp), &rlen)) return false;

    /* Re-probe inserted physical cartridge and verify header_crc32 matches before writing SRAM!
     * Prevents blindly overwriting a hot-swapped cartridge's battery-backed save data. */
    jes_cart_info_t probe;
    memset(&probe, 0, sizeof(probe));
    if (!jacc_xfer(c, JES_DOCK_CMD_PROBE_CART, NULL, 0u,
                   (uint8_t *)&probe, sizeof(probe), &rlen) ||
        rlen != sizeof(probe) ||
        probe.dock_type != c->cart_info.dock_type ||
        probe.mapper_id != c->cart_info.mapper_id ||
        probe.header_crc32 != c->cart_info.header_crc32) {
        (void)jacc_xfer(c, JES_DOCK_CMD_POWER, &pwr_off, 1u, tmp, sizeof(tmp), &rlen);
        return false;
    }

    bool ok = true;
    uint32_t total = c->cart_info.sram_size;
    if (total > sizeof(sys->wram)) total = sizeof(sys->wram);
    /* Static buffer avoids 1,032 B stack frame against ARMv8-M MSPLIM */
    static uint8_t s_wbuf[sizeof(jes_cart_rw_req_t) + 1024u];

    for (uint32_t off = 0; off < total; off += 1024u) {
        uint16_t chunk = (uint16_t)((total - off) > 1024u ? 1024u : (total - off));
        jes_cart_rw_req_t rq = { off, chunk, c->cart_info.mapper_id, 0 };
        memcpy(s_wbuf, &rq, sizeof(rq));
        memcpy(s_wbuf + sizeof(rq), sys->wram + off, chunk);
        if (!jacc_xfer(c, JES_DOCK_CMD_WRITE_SRAM, s_wbuf, (uint16_t)(sizeof(rq) + chunk), tmp, sizeof(tmp), &rlen)) {
            ok = false;
            break;
        }
    }

    (void)jacc_xfer(c, JES_DOCK_CMD_POWER, &pwr_off, 1u, tmp, sizeof(tmp), &rlen);
    return ok;
}
