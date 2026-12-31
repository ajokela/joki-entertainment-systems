#include "jes_esp_ipc.h"
#include <string.h>

static size_t encode_rsp(uint8_t *buf, uint8_t cmd, uint8_t seq, uint8_t status,
                         const uint8_t *pl, uint16_t plen) {
    buf[0] = JES_IPC_MAGIC0;
    buf[1] = JES_IPC_MAGIC1;
    buf[2] = (uint8_t)(0x80u | cmd);
    buf[3] = seq;
    buf[4] = status;
    buf[5] = 0u;
    buf[6] = (uint8_t)(plen & 0xFFu);
    buf[7] = (uint8_t)(plen >> 8);
    if (plen > 0u && pl) {
        memcpy(buf + 8u, pl, plen);
    }
    uint16_t crc = jes_ipc_crc16(buf + 2u, 6u + plen);
    buf[8u + plen] = (uint8_t)(crc & 0xFFu);
    buf[9u + plen] = (uint8_t)(crc >> 8);
    return 10u + plen;
}

static uint32_t get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void jes_esp_slave_init(jes_esp_slave_t *s, jes_esp_backend_t backend) {
    memset(s, 0, sizeof(*s));
    s->backend = backend;
}

size_t jes_esp_slave_prepare_tx(const jes_esp_slave_t *s, uint8_t *tx_buf, size_t tx_cap) {
    if (s->has_pending_rsp && s->pending_rsp_len <= tx_cap) {
        memcpy(tx_buf, s->pending_rsp, s->pending_rsp_len);
        return s->pending_rsp_len;
    }
    /* Default idle TX buffer: live 1-shot POLL_PADS response (22 bytes) */
    if (tx_cap < 10u + sizeof(jes_ipc_pad_state_t)) return 0u;
    return encode_rsp(tx_buf, JES_IPC_CMD_POLL_PADS, 0u, JES_IPC_STAT_OK,
                      (const uint8_t *)&s->pads, (uint16_t)sizeof(s->pads));
}

void jes_esp_slave_handle_rx(jes_esp_slave_t *s, const uint8_t *rx_buf, size_t rx_len) {
    if (rx_len < 12u) return;
    if (rx_buf[0] != JES_IPC_MAGIC0 || rx_buf[1] != JES_IPC_MAGIC1) return;

    uint8_t  cmd   = rx_buf[2];
    uint8_t  seq   = rx_buf[3];
    uint32_t arg32 = get_u32(rx_buf + 4u);
    uint16_t plen  = (uint16_t)rx_buf[8] | ((uint16_t)rx_buf[9] << 8);

    /* Nothing in a damaged frame can be trusted, not even cmd and seq. Without an answer the console sends it again. */
    if (plen > JES_IPC_MAX_CHUNK || (size_t)(12u + plen) > rx_len) return;

    uint16_t got_crc  = (uint16_t)rx_buf[10u + plen] | ((uint16_t)rx_buf[11u + plen] << 8);
    uint16_t calc_crc = jes_ipc_crc16(rx_buf + 2u, 8u + plen);
    if (got_crc != calc_crc) return;

    const uint8_t *req_pl = rx_buf + 10u;

    /* 1-shot POLL_PADS or NOP_FETCH: response was just clocked out on MISO! Clear pending. */
    if (cmd == JES_IPC_CMD_NOP_FETCH || cmd == JES_IPC_CMD_POLL_PADS) {
        if (cmd == JES_IPC_CMD_POLL_PADS && !s->has_pending_rsp) {
            /* RP2350B just clocked out our staged kbd_bytes[] batch -> clear for next batch */
            s->pads.kbd_count = 0u;
        }
        s->has_pending_rsp = false;
        if (cmd == JES_IPC_CMD_POLL_PADS) s->last_valid = false; /* The console is done with the last command */
        return;
    }

    bool again = (cmd & JES_IPC_CMD_AGAIN) != 0u;
    cmd &= (uint8_t)~JES_IPC_CMD_AGAIN;
    if (again && s->last_valid && s->last_cmd == cmd && s->last_seq == seq && s->last_arg == arg32 && s->last_len == plen) {
        s->has_pending_rsp = true; /* Done already, only the answer got lost */
        return;
    }

    uint8_t *out_pl = s->pending_rsp + 8u;
    uint16_t out_len = 0u;
    uint8_t  status  = JES_IPC_STAT_OK;

    switch ((jes_ipc_cmd_t)cmd) {
        case JES_IPC_CMD_SCAN_SD: {
            uint8_t cnt = 0u;
            bool ok = false;
            if (s->backend.scan_sd && s->backend.scan_sd(s->backend.ctx, &cnt, &ok)) {
                s->pads.rom_count = cnt;
                if (ok) s->pads.sys_flags |= JES_IPC_SYS_SD_PRESENT;
                else    s->pads.sys_flags &= (uint8_t)~JES_IPC_SYS_SD_PRESENT;
                out_pl[0] = cnt;
                out_pl[1] = ok ? 1u : 0u;
                out_len = 2u;
            } else {
                status = JES_IPC_STAT_NO_SD;
            }
            break;
        }
        case JES_IPC_CMD_GET_DIR_ENTRY: {
            jes_dir_entry_t de;
            memset(&de, 0, sizeof(de));
            if (s->backend.get_dir_entry && s->backend.get_dir_entry(s->backend.ctx, (uint8_t)arg32, &de)) {
                memcpy(out_pl, &de, sizeof(de));
                out_len = (uint16_t)sizeof(de);
            } else {
                status = JES_IPC_STAT_NOT_FOUND;
            }
            break;
        }
        case JES_IPC_CMD_OPEN_ROM: {
            uint32_t sz = 0u;
            uint8_t flags = 0u;
            if (s->backend.open_rom && s->backend.open_rom(s->backend.ctx, (uint8_t)arg32, &sz, &flags)) {
                out_pl[0] = (uint8_t)(sz & 0xFFu);
                out_pl[1] = (uint8_t)((sz >> 8) & 0xFFu);
                out_pl[2] = (uint8_t)((sz >> 16) & 0xFFu);
                out_pl[3] = (uint8_t)((sz >> 24) & 0xFFu);
                out_pl[4] = flags;
                out_len = 5u;
            } else {
                status = JES_IPC_STAT_NOT_FOUND;
            }
            break;
        }
        case JES_IPC_CMD_READ_ROM: {
            uint16_t want = (plen >= 2u) ? (uint16_t)(req_pl[0] | ((uint16_t)req_pl[1] << 8)) : 0u;
            if (want == 0u || want > JES_IPC_MAX_CHUNK || !s->backend.read_rom) {
                status = JES_IPC_STAT_IO_ERR;
            } else {
                out_len = s->backend.read_rom(s->backend.ctx, arg32, out_pl, want);
                if (out_len == 0u) status = JES_IPC_STAT_IO_ERR;
            }
            break;
        }
        case JES_IPC_CMD_LOAD_SAV: {
            uint8_t  rom_idx = (uint8_t)(arg32 >> 16);
            uint16_t off     = (uint16_t)(arg32 & 0xFFFFu);
            uint16_t want    = (plen >= 2u) ? (uint16_t)(req_pl[0] | ((uint16_t)req_pl[1] << 8)) : 0u;
            if (want == 0u || want > JES_IPC_MAX_CHUNK || !s->backend.load_sav) {
                status = JES_IPC_STAT_NOT_FOUND;
            } else {
                int32_t got = s->backend.load_sav(s->backend.ctx, rom_idx, off, out_pl, want);
                if (got > 0)       out_len = (uint16_t)got;
                else if (got == 0) status = JES_IPC_STAT_NOT_FOUND;
                else               status = JES_IPC_STAT_IO_ERR;
            }
            break;
        }
        case JES_IPC_CMD_WRITE_SAV: {
            uint8_t  rom_idx = (uint8_t)(arg32 >> 16);
            uint16_t off     = (uint16_t)(arg32 & 0xFFFFu);
            if (plen == 0u || !s->backend.write_sav) {
                status = JES_IPC_STAT_IO_ERR;
            } else {
                uint16_t wr = s->backend.write_sav(s->backend.ctx, rom_idx, off, req_pl, plen);
                out_pl[0] = (uint8_t)(wr & 0xFFu);
                out_pl[1] = (uint8_t)(wr >> 8);
                out_len = 2u;
                if (wr != plen) status = JES_IPC_STAT_IO_ERR;
            }
            break;
        }
        case JES_IPC_CMD_FINISH_SAV: {
            if (plen != 8u || !s->backend.finish_sav ||
                !s->backend.finish_sav(s->backend.ctx, (uint8_t)(arg32 >> 16), get_u32(req_pl), get_u32(req_pl + 4u))) {
                status = JES_IPC_STAT_IO_ERR;
            }
            break;
        }
        case JES_IPC_CMD_WRITE_DISK: {
            if (!s->backend.write_disk || !s->backend.write_disk(s->backend.ctx, arg32, req_pl, plen)) {
                status = JES_IPC_STAT_IO_ERR;
            }
            break;
        }
        case JES_IPC_CMD_BT_PAIR: {
            bool pairing = false;
            if (s->backend.set_bt_pair && s->backend.set_bt_pair(s->backend.ctx, (uint8_t)arg32, &pairing)) {
                out_pl[0] = pairing ? 1u : 0u;
                out_len = 1u;
                if (pairing) s->pads.sys_flags |= JES_IPC_SYS_BT_PAIRING;
                else         s->pads.sys_flags &= (uint8_t)~JES_IPC_SYS_BT_PAIRING;
            } else {
                status = JES_IPC_STAT_IO_ERR;
            }
            break;
        }
        default:
            status = JES_IPC_STAT_NOT_FOUND;
            break;
    }

    s->pending_rsp_len = encode_rsp(s->pending_rsp, cmd, seq, status,
                                    (out_len > 0u) ? out_pl : NULL, out_len);
    s->has_pending_rsp = true;
    s->last_valid = true;
    s->last_cmd   = cmd;
    s->last_seq   = seq;
    s->last_arg   = arg32;
    s->last_len   = plen;
}
