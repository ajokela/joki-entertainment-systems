#include "esp32_ipc_client.h"
#include "jes_micronix.h"
#include <string.h>

#define ESP_IPC_POLL_FRAME_LEN 32u
#define ESP_IPC_MAX_XFER       (JES_IPC_HDR_LEN + JES_IPC_MAX_CHUNK + 6u) /* A multiple of 4, the DMA of the ESP32 needs that */
#define ESP_IPC_WAIT_MS        600u  /* How long to wait for an ESP32 that never answered: it may not be there at all */
#define ESP_IPC_WAIT_ONLINE_MS 3000u /* It is there, so the card is slow: a list of 128 games, or a write that takes long */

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

typedef enum {
    CMD_OK,
    CMD_NOT_FOUND, /* The ESP32 says that there is no such thing */
    CMD_FAILED     /* It says that something went wrong, or it does not answer */
} cmd_result_t;

/* Send a command and get its answer. A frame can get lost in both directions (jes_ipc_proto.h), so this repeats the command
 * until the answer is there or the time is over. */
static cmd_result_t esp_ipc_cmd(esp_ipc_client_t *c, uint8_t cmd, uint32_t arg32,
                                const uint8_t *req_pl, uint16_t req_len,
                                uint8_t *rsp_pl, size_t rsp_cap, uint16_t *out_len) {
    if (req_len > JES_IPC_MAX_CHUNK) return CMD_FAILED;
    if (rsp_cap > JES_IPC_MAX_CHUNK) rsp_cap = JES_IPC_MAX_CHUNK;

    c->seq++;
    const uint8_t  seq     = c->seq;
    const uint32_t wait_ms = c->esp_online ? ESP_IPC_WAIT_ONLINE_MS : ESP_IPC_WAIT_MS;
    size_t fetch_len = (10u + rsp_cap + 3u) & ~(size_t)3u;
    if (fetch_len < ESP_IPC_POLL_FRAME_LEN) fetch_len = ESP_IPC_POLL_FRAME_LEN;

    uint32_t waited = 0u, gap_us = JES_IPC_GAP_US;
    for (uint8_t again = 0u; waited < wait_ms; again = JES_IPC_CMD_AGAIN) {
        /* Phase 1: Send command frame. The pause before it grows: with a fixed one, an ESP32 that needs a little longer would
         * miss it every time. */
        if (c->io.delay_us) c->io.delay_us(gap_us, c->io.ctx);
        if (gap_us < 8000u) gap_us *= 2u;
        memset(g_ipc_tx, 0, ESP_IPC_POLL_FRAME_LEN);
        size_t frame_len = build_req_frame(g_ipc_tx, (uint8_t)(cmd | again), seq, arg32, req_pl, req_len);
        while ((frame_len & 3u) != 0u) g_ipc_tx[frame_len++] = 0u;
        if (frame_len < ESP_IPC_POLL_FRAME_LEN) frame_len = ESP_IPC_POLL_FRAME_LEN;
        c->io.spi_xfer(g_ipc_tx, g_ipc_rx, frame_len, c->io.ctx);

        /* Phase 2: Poll with NOP_FETCH until ESP32 delivers sequence-matched response */
        for (uint32_t delay = JES_IPC_GAP_US; waited < wait_ms; delay = 1000u, waited++) {
            if (c->io.delay_us) c->io.delay_us(delay, c->io.ctx);
            memset(g_ipc_tx, 0, fetch_len);
            (void)build_req_frame(g_ipc_tx, JES_IPC_CMD_NOP_FETCH, seq, 0u, NULL, 0u);
            memset(g_ipc_rx, 0, fetch_len);
            c->io.spi_xfer(g_ipc_tx, g_ipc_rx, fetch_len, c->io.ctx);

            uint8_t status = 0xFFu;
            uint16_t rlen = 0;
            if (parse_rsp_frame(g_ipc_rx, fetch_len, cmd, true, seq, &status, rsp_pl, rsp_cap, &rlen)) {
                c->esp_online = true;
                if (status == JES_IPC_STAT_BUSY) continue;
                if (status == JES_IPC_STAT_NOT_FOUND) return CMD_NOT_FOUND;
                if (status != JES_IPC_STAT_OK) return CMD_FAILED;
                if (out_len) *out_len = rlen;
                return CMD_OK;
            }
            if (parse_rsp_frame(g_ipc_rx, fetch_len, JES_IPC_CMD_POLL_PADS, false, 0u, NULL, NULL, 0u, NULL)) {
                waited++;
                break; /* The ESP32 is ready and has no answer: the command or the answer got lost */
            }
        }
    }
    c->esp_online = false; /* Until it answers again */
    return CMD_FAILED;
}

static bool get_dir_entry(esp_ipc_client_t *c, uint8_t idx, jes_dir_entry_t *entry) {
    uint16_t rlen = 0u;
    memset(entry, 0, sizeof(*entry));
    return esp_ipc_cmd(c, JES_IPC_CMD_GET_DIR_ENTRY, idx, NULL, 0u, (uint8_t *)entry, sizeof(*entry), &rlen) == CMD_OK &&
           rlen == sizeof(*entry);
}

/* Let the ESP32 read the card again. False when there is no card. */
static bool scan_card(esp_ipc_client_t *c, uint8_t *count) {
    uint8_t rsp[4] = {0};
    uint16_t rlen = 0u;
    if (esp_ipc_cmd(c, JES_IPC_CMD_SCAN_SD, 0u, NULL, 0u, rsp, sizeof(rsp), &rlen) != CMD_OK || rlen < 2u) return false;
    *count = (rsp[0] > JES_MAX_ROMS) ? JES_MAX_ROMS : rsp[0];
    return rsp[1] != 0u;
}

bool esp_ipc_scan_and_load_dir(esp_ipc_client_t *c, jes_system_t *sys) {
    uint8_t count = 0u;
    sys->bios_rom_count = 0u;
    if (!scan_card(c, &count)) return false;
    for (uint8_t i = 0; i < count; i++) {
        jes_dir_entry_t de;
        if (!get_dir_entry(c, i, &de)) return false; /* The list is too short: try again later */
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
    if (esp_ipc_cmd(c, JES_IPC_CMD_OPEN_ROM, rom_idx, NULL, 0u,
                    open_rsp, sizeof(open_rsp), &rlen) != CMD_OK) {
        return false;
    }
    if (rlen < 5u) return false;

    uint32_t rom_size = (uint32_t)open_rsp[0] |
                        ((uint32_t)open_rsp[1] << 8) |
                        ((uint32_t)open_rsp[2] << 16) |
                        ((uint32_t)open_rsp[3] << 24);
    uint8_t rom_flags = open_rsp[4];
    const uint32_t file_size = rom_size;
    if (rom_flags & JES_DIR_MICRONIX) rom_size = JES_MNX_HEADER_SIZE;
    if (rom_size < 16u || rom_size > stage_cap || rom_size > file_size) return false;

    uint32_t off = 0u;
    while (off < rom_size) {
        uint16_t want = (uint16_t)((rom_size - off) > 2048u ? 2048u : (rom_size - off));
        uint8_t req[2] = { (uint8_t)(want & 0xFFu), (uint8_t)(want >> 8) };
        rlen = 0;
        if (esp_ipc_cmd(c, JES_IPC_CMD_READ_ROM, off, req, 2u,
                        stage_buf + off, want, &rlen) != CMD_OK) {
            return false;
        }
        if (rlen == 0u || rlen > want) return false;
        off += rlen;
    }

    if (rom_flags & JES_DIR_MICRONIX) {
        return jes_load_micronix(sys, stage_buf, rom_size, file_size);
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

bool esp_ipc_read_disk(esp_ipc_client_t *c, uint32_t offset, uint8_t *dst, uint16_t len) {
    const uint8_t req[2] = { (uint8_t)(len & 0xFFu), (uint8_t)(len >> 8) };
    uint16_t rlen = 0u;
    return esp_ipc_cmd(c, JES_IPC_CMD_READ_ROM, offset, req, 2u, dst, len, &rlen) == CMD_OK && rlen == len;
}

bool esp_ipc_write_disk(esp_ipc_client_t *c, uint32_t offset, const uint8_t *src, uint16_t len) {
    return esp_ipc_cmd(c, JES_IPC_CMD_WRITE_DISK, offset, src, len, NULL, 0u, NULL) == CMD_OK;
}

esp_ipc_sav_t esp_ipc_load_sav(esp_ipc_client_t *c, uint8_t rom_idx, uint8_t *wram_dst, size_t max_bytes) {
    if (!wram_dst || max_bytes == 0u) return ESP_IPC_SAV_FAILED;
    if (max_bytes > 32768u) max_bytes = 32768u;

    uint32_t off = 0u;
    while (off < (uint32_t)max_bytes) {
        uint16_t want = (uint16_t)(((uint32_t)max_bytes - off) > 2048u ? 2048u : ((uint32_t)max_bytes - off));
        uint8_t req[2] = { (uint8_t)(want & 0xFFu), (uint8_t)(want >> 8) };
        uint16_t rlen = 0;
        cmd_result_t r = esp_ipc_cmd(c, JES_IPC_CMD_LOAD_SAV, ((uint32_t)rom_idx << 16) | off, req, 2u,
                                     wram_dst + off, want, &rlen);
        if (r == CMD_FAILED) return ESP_IPC_SAV_FAILED;
        if (r == CMD_NOT_FOUND) break; /* The end: an 8 or 16 KB save in the 32 KB of a Master System game, or no save */
        off += rlen;
        if (rlen < want) break;
    }
    return (off != 0u) ? ESP_IPC_SAV_LOADED : ESP_IPC_SAV_NONE;
}

bool esp_ipc_find_rom(esp_ipc_client_t *c, const jes_dir_entry_t *game, uint8_t *rom_idx) {
    jes_dir_entry_t de;
    uint8_t count = 0u;
    if (get_dir_entry(c, *rom_idx, &de) && memcmp(&de, game, sizeof(de)) == 0) return true;
    /* The card was taken out since the game was loaded. It may be back at another place in the list. */
    if (!scan_card(c, &count)) return false;
    for (uint8_t i = 0; i < count; i++) {
        if (!get_dir_entry(c, i, &de)) return false;
        if (memcmp(&de, game, sizeof(de)) == 0) {
            *rom_idx = i;
            return true;
        }
    }
    return false;
}

bool esp_ipc_write_sav(esp_ipc_client_t *c, uint8_t rom_idx, const uint8_t *wram_src, size_t sav_bytes) {
    if (!wram_src || sav_bytes == 0u || sav_bytes > 32768u) return false;

    uint32_t off = 0u;
    while (off < (uint32_t)sav_bytes) {
        uint16_t chunk = (uint16_t)(((uint32_t)sav_bytes - off) > 2048u ? 2048u : ((uint32_t)sav_bytes - off));
        uint8_t rsp[4] = {0};
        uint16_t rlen = 0;
        if (esp_ipc_cmd(c, JES_IPC_CMD_WRITE_SAV, ((uint32_t)rom_idx << 16) | off, wram_src + off, chunk,
                        rsp, sizeof(rsp), &rlen) != CMD_OK) {
            return false;
        }
        if (rlen < 2u) return false;
        uint16_t written = (uint16_t)rsp[0] | ((uint16_t)rsp[1] << 8);
        if (written != chunk) return false;
        off += chunk;
    }

    /* Until now the old save is still there. This makes the ESP32 check the new one and put it in its place. */
    const uint32_t crc = jes_ipc_crc32(0u, wram_src, sav_bytes);
    uint8_t req[8];
    for (uint32_t i = 0u; i < 4u; i++) {
        req[i]      = (uint8_t)((uint32_t)sav_bytes >> (8u * i));
        req[4u + i] = (uint8_t)(crc >> (8u * i));
    }
    return esp_ipc_cmd(c, JES_IPC_CMD_FINISH_SAV, (uint32_t)rom_idx << 16, req, sizeof(req), NULL, 0u, NULL) == CMD_OK;
}

bool esp_ipc_set_bt_pair(esp_ipc_client_t *c, uint8_t mode, bool *out_pairing) {
    uint8_t rsp[4] = {0};
    uint16_t rlen = 0;
    if (esp_ipc_cmd(c, JES_IPC_CMD_BT_PAIR, mode, NULL, 0u, rsp, sizeof(rsp), &rlen) != CMD_OK) {
        return false;
    }
    if (out_pairing && rlen >= 1u) *out_pairing = (rsp[0] != 0u);
    return true;
}
