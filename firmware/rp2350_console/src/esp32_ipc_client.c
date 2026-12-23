#include "esp32_ipc_client.h"
#include <string.h>

#define ESP_IPC_POLL_FRAME_LEN 32u
#define ESP_IPC_MAX_XFER       (JES_IPC_HDR_LEN + JES_IPC_MAX_CHUNK + 4u)
#define ESP_IPC_FETCH_RETRIES  600u /* ~600 ms ceiling for FAT32 LFN scan & 32KB .sav wear-leveling */

static uint8_t g_ipc_tx[ESP_IPC_MAX_XFER];
static uint8_t g_ipc_rx[ESP_IPC_MAX_XFER];

void esp_ipc_init(esp_ipc_client_t *c, esp_ipc_transport_t io) {
    memset(c, 0, sizeof(*c));
    c->io = io;
}

static size_t build_req_frame(uint8_t *buf, uint8_t cmd, uint8_t seq,
                              uint32_t arg32, const uint8_t *pl, uint16_t plen) {
    buf[0] = JES_IPC_MAGIC0;
    buf[1] = JES_IPC_MAGIC1;
    buf[2] = cmd;
    buf[3] = seq;
    buf[4] = (uint8_t)(arg32 & 0xFFu);
    buf[5] = (uint8_t)((arg32 >> 8) & 0xFFu);
    buf[6] = (uint8_t)((arg32 >> 16) & 0xFFu);
    buf[7] = (uint8_t)((arg32 >> 24) & 0xFFu);
    buf[8] = (uint8_t)(plen & 0xFFu);
    buf[9] = (uint8_t)(plen >> 8);
    if (plen > 0 && pl) {
        memcpy(buf + 10u, pl, plen);
    }
    uint16_t crc = jes_ipc_crc16(buf + 2u, 8u + plen);
    buf[10u + plen] = (uint8_t)(crc & 0xFFu);
    buf[11u + plen] = (uint8_t)(crc >> 8);
    return 12u + plen;
}

static bool parse_rsp_frame(const uint8_t *rx, size_t rx_len,
                            uint8_t expect_cmd, bool check_seq, uint8_t expect_seq,
                            uint8_t *out_status, uint8_t *out_pl, size_t out_cap, uint16_t *out_len) {
    if (rx_len < 10u) return false;
    if (rx[0] != JES_IPC_MAGIC0 || rx[1] != JES_IPC_MAGIC1) return false;
    if (rx[2] != (uint8_t)(0x80u | expect_cmd)) return false;
    if (check_seq && rx[3] != expect_seq) return false;

    uint16_t plen = (uint16_t)rx[6] | ((uint16_t)rx[7] << 8);
    if ((size_t)(10u + plen) > rx_len) return false;

    uint16_t got_crc  = (uint16_t)rx[8u + plen] | ((uint16_t)rx[9u + plen] << 8);
    uint16_t calc_crc = jes_ipc_crc16(rx + 2u, 6u + plen);
    if (got_crc != calc_crc) return false;

    if (out_status) *out_status = rx[4];
    if (out_len) *out_len = plen;
    if (out_pl && plen > 0) {
        if (plen > out_cap) return false;
        memcpy(out_pl, rx + 8u, plen);
    }
    return true;
}

bool esp_ipc_poll_pads(esp_ipc_client_t *c, jes_ipc_pad_state_t *out_pads) {
    uint8_t tx[ESP_IPC_POLL_FRAME_LEN];
    uint8_t rx[ESP_IPC_POLL_FRAME_LEN];
    memset(tx, 0, sizeof(tx));
    memset(rx, 0, sizeof(rx));

    c->seq++;
    (void)build_req_frame(tx, JES_IPC_CMD_POLL_PADS, c->seq, 0u, NULL, 0u);
    c->io.spi_xfer(tx, rx, sizeof(tx), c->io.ctx);

    uint8_t status = 0xFFu;
    uint16_t plen = 0;
    jes_ipc_pad_state_t pads;
    if (!parse_rsp_frame(rx, sizeof(rx), JES_IPC_CMD_POLL_PADS, false, 0u,
                         &status, (uint8_t *)&pads, sizeof(pads), &plen)) {
        return false;
    }
    if (status != JES_IPC_STAT_OK || plen != sizeof(pads)) return false;

    c->last_pads = pads;
    c->esp_online = true;
    if (out_pads) *out_pads = pads;
    return true;
}

static bool esp_ipc_cmd(esp_ipc_client_t *c, uint8_t cmd, uint32_t arg32,
                        const uint8_t *req_pl, uint16_t req_len,
                        uint8_t *rsp_pl, size_t rsp_cap, uint16_t *out_len) {
    if (req_len > JES_IPC_MAX_CHUNK) return false;
    if (rsp_cap > JES_IPC_MAX_CHUNK) rsp_cap = JES_IPC_MAX_CHUNK;

    c->seq++;
    uint8_t seq = c->seq;

    /* Phase 1: Send command frame */
    size_t req_frame_len = build_req_frame(g_ipc_tx, cmd, seq, arg32, req_pl, req_len);
    size_t xfer1 = (req_frame_len < 32u) ? 32u : req_frame_len;
    if (xfer1 > req_frame_len) memset(g_ipc_tx + req_frame_len, 0, xfer1 - req_frame_len);
    memset(g_ipc_rx, 0, xfer1);
    c->io.spi_xfer(g_ipc_tx, g_ipc_rx, xfer1, c->io.ctx);

    /* Phase 2: Poll with NOP_FETCH until ESP32 delivers sequence-matched response */
    size_t fetch_len = 10u + rsp_cap;
    if (fetch_len < 32u) fetch_len = 32u;
    if (fetch_len > sizeof(g_ipc_tx)) fetch_len = sizeof(g_ipc_tx);

    for (uint32_t attempt = 0; attempt < ESP_IPC_FETCH_RETRIES; attempt++) {
        if (c->io.delay_us) {
            c->io.delay_us(attempt == 0 ? 250u : 1000u, c->io.ctx);
        }
        memset(g_ipc_tx, 0, fetch_len);
        (void)build_req_frame(g_ipc_tx, JES_IPC_CMD_NOP_FETCH, seq, 0u, NULL, 0u);
        memset(g_ipc_rx, 0, fetch_len);
        c->io.spi_xfer(g_ipc_tx, g_ipc_rx, fetch_len, c->io.ctx);

        uint8_t status = 0xFFu;
        uint16_t rlen = 0;
        if (parse_rsp_frame(g_ipc_rx, fetch_len, cmd, true, seq,
                            &status, rsp_pl, rsp_cap, &rlen)) {
            if (status == JES_IPC_STAT_BUSY) continue;
            if (status != JES_IPC_STAT_OK) return false;
            c->esp_online = true;
            if (out_len) *out_len = rlen;
            return true;
        }
    }
    return false;
}

bool esp_ipc_scan_and_load_dir(esp_ipc_client_t *c, jes_system_t *sys) {
    uint8_t scan_rsp[4] = {0};
    uint16_t rlen = 0;
    if (!esp_ipc_cmd(c, JES_IPC_CMD_SCAN_SD, 0u, NULL, 0u, scan_rsp, sizeof(scan_rsp), &rlen)) {
        return false;
    }
    if (rlen < 2u || scan_rsp[1] == 0u) {
        sys->bios_rom_count = 0u;
        return false;
    }

    uint8_t count = scan_rsp[0];
    if (count > JES_MAX_ROMS) count = JES_MAX_ROMS;
    sys->bios_rom_count = 0u;

    for (uint8_t i = 0; i < count; i++) {
        jes_dir_entry_t de;
        memset(&de, 0, sizeof(de));
        rlen = 0;
        if (!esp_ipc_cmd(c, JES_IPC_CMD_GET_DIR_ENTRY, i, NULL, 0u,
                         (uint8_t *)&de, sizeof(de), &rlen)) {
            break;
        }
        if (rlen != sizeof(de)) break;
        sys->rom_dir[sys->bios_rom_count++] = de;
    }
    return true;
}

bool esp_ipc_load_rom(esp_ipc_client_t *c,
                      jes_system_t *sys,
                      uint8_t rom_idx,
                      uint8_t *stage_buf,
                      size_t stage_cap) {
    uint8_t open_rsp[8] = {0};
    uint16_t rlen = 0;
    if (!esp_ipc_cmd(c, JES_IPC_CMD_OPEN_ROM, rom_idx, NULL, 0u,
                     open_rsp, sizeof(open_rsp), &rlen)) {
        return false;
    }
    if (rlen < 5u) return false;

    uint32_t rom_size = (uint32_t)open_rsp[0] |
                        ((uint32_t)open_rsp[1] << 8) |
                        ((uint32_t)open_rsp[2] << 16) |
                        ((uint32_t)open_rsp[3] << 24);
    uint8_t rom_flags = open_rsp[4];
    if (rom_size < 16u || rom_size > stage_cap) return false;

    uint32_t off = 0u;
    while (off < rom_size) {
        uint16_t want = (uint16_t)((rom_size - off) > 2048u ? 2048u : (rom_size - off));
        uint8_t req[2] = { (uint8_t)(want & 0xFFu), (uint8_t)(want >> 8) };
        rlen = 0;
        if (!esp_ipc_cmd(c, JES_IPC_CMD_READ_ROM, off, req, 2u,
                         stage_buf + off, want, &rlen)) {
            return false;
        }
        if (rlen == 0u || rlen > want) return false;
        off += rlen;
    }

    if (rom_flags & JES_DIR_TI85) {
        return jes_load_ti85_rom(sys, stage_buf, rom_size);
    }
    if (rom_flags & JES_DIR_Z80_SBC) {
        return jes_load_z80_sbc_rom(sys, stage_buf, rom_size);
    }
    if (rom_flags & JES_DIR_SMS) {
        return jes_load_sms_rom(sys, stage_buf, rom_size);
    }
    return jes_load_rom_image(sys, stage_buf, rom_size);
}

bool esp_ipc_load_sav(esp_ipc_client_t *c, uint8_t rom_idx, uint8_t *wram_dst, size_t max_bytes) {
    if (!wram_dst || max_bytes == 0u) return false;
    if (max_bytes > 32768u) max_bytes = 32768u;

    uint32_t off = 0u;
    while (off < (uint32_t)max_bytes) {
        uint16_t want = (uint16_t)(((uint32_t)max_bytes - off) > 2048u ? 2048u : ((uint32_t)max_bytes - off));
        uint8_t req[2] = { (uint8_t)(want & 0xFFu), (uint8_t)(want >> 8) };
        uint32_t arg = ((uint32_t)rom_idx << 16) | (off & 0xFFFFu);
        uint16_t rlen = 0;
        if (!esp_ipc_cmd(c, JES_IPC_CMD_LOAD_SAV, arg, req, 2u,
                         wram_dst + off, want, &rlen)) {
            /* Clean EOF after reading a valid 8 KB or 16 KB .sav into a larger 32 KB SMS WRAM buffer */
            return (off >= 8192u);
        }
        off += rlen;
        if (rlen < want) {
            return (off >= 8192u);
        }
    }
    return true;
}

bool esp_ipc_write_sav(esp_ipc_client_t *c, uint8_t rom_idx, const uint8_t *wram_src, size_t sav_bytes) {
    if (!wram_src || sav_bytes == 0u || sav_bytes > 32768u) return false;

    uint32_t off = 0u;
    while (off < (uint32_t)sav_bytes) {
        uint16_t chunk = (uint16_t)(((uint32_t)sav_bytes - off) > 2048u ? 2048u : ((uint32_t)sav_bytes - off));
        uint32_t arg = ((uint32_t)rom_idx << 16) | (off & 0xFFFFu);
        uint8_t rsp[4] = {0};
        uint16_t rlen = 0;
        if (!esp_ipc_cmd(c, JES_IPC_CMD_WRITE_SAV, arg, wram_src + off, chunk,
                         rsp, sizeof(rsp), &rlen)) {
            return false;
        }
        if (rlen < 2u) return false;
        uint16_t written = (uint16_t)rsp[0] | ((uint16_t)rsp[1] << 8);
        if (written != chunk) return false;
        off += chunk;
    }
    return true;
}

bool esp_ipc_set_bt_pair(esp_ipc_client_t *c, uint8_t mode, bool *out_pairing) {
    uint8_t rsp[4] = {0};
    uint16_t rlen = 0;
    if (!esp_ipc_cmd(c, JES_IPC_CMD_BT_PAIR, mode, NULL, 0u, rsp, sizeof(rsp), &rlen)) {
        return false;
    }
    if (out_pairing && rlen >= 1u) *out_pairing = (rsp[0] != 0u);
    return true;
}
