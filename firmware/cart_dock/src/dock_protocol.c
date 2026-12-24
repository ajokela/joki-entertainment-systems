#include "dock_hw.h"
#include <string.h>

void jes_dock_proto_init(jes_dock_proto_t *p, const jes_dock_hal_t *hal) {
    memset(p, 0, sizeof(*p));
    p->hal = hal;
}

static size_t build_response(uint8_t *out, size_t cap, uint8_t status_byte, uint8_t seq,
                             const uint8_t *payload, uint16_t payload_len) {
    size_t total = JES_DOCK_HEADER_LEN + payload_len + JES_DOCK_CRC_LEN;
    if (total > cap) return 0;
    out[0] = JES_DOCK_MAGIC0;
    out[1] = JES_DOCK_MAGIC1;
    out[2] = JES_DOCK_MAGIC2;
    out[3] = JES_DOCK_MAGIC3;
    out[4] = status_byte;
    out[5] = seq;
    out[6] = (uint8_t)(payload_len & 0xFFu);
    out[7] = (uint8_t)((payload_len >> 8) & 0xFFu);
    if (payload && payload_len > 0) {
        memcpy(out + 8, payload, payload_len);
    }
    uint16_t crc = jes_dock_crc16(out + 4, 4u + payload_len);
    out[8 + payload_len] = (uint8_t)(crc & 0xFFu);
    out[9 + payload_len] = (uint8_t)((crc >> 8) & 0xFFu);
    return total;
}

static size_t build_error(uint8_t *out, size_t cap, uint8_t seq, jes_dock_err_t err) {
    uint8_t e = (uint8_t)err;
    return build_response(out, cap, 0xFFu, seq, &e, 1u);
}

static size_t finish_frame_idle(const jes_dock_hal_t *hal, size_t rlen) {
    if (hal && hal->on_bus_idle && hal->is_powered()) {
        hal->on_bus_idle();
    }
    return rlen;
}

size_t jes_dock_proto_handle_frame(jes_dock_proto_t *p,
                                   const uint8_t *req, size_t req_len,
                                   uint8_t *resp, size_t resp_cap) {
    if (!p || !p->hal || !req || !resp) return 0;
    if (req_len < JES_DOCK_HEADER_LEN + JES_DOCK_CRC_LEN) return 0;
    if (req[0] != JES_DOCK_MAGIC0 || req[1] != JES_DOCK_MAGIC1 ||
        req[2] != JES_DOCK_MAGIC2 || req[3] != JES_DOCK_MAGIC3) {
        return 0;
    }

    uint8_t  cmd = req[4];
    uint8_t  seq = req[5];
    uint16_t plen = (uint16_t)req[6] | ((uint16_t)req[7] << 8);
    if (plen > JES_DOCK_MAX_PAYLOAD || req_len < JES_DOCK_HEADER_LEN + plen + JES_DOCK_CRC_LEN) {
        return finish_frame_idle(p->hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_ARG));
    }

    uint16_t rx_crc = (uint16_t)req[8 + plen] | ((uint16_t)req[9 + plen] << 8);
    uint16_t calc_crc = jes_dock_crc16(req + 4, 4u + plen);
    if (rx_crc != calc_crc) {
        return finish_frame_idle(p->hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_CRC));
    }

    const uint8_t *pl = req + 8;
    const jes_dock_hal_t *hal = p->hal;
    jes_dock_type_t dtype = hal->get_dock_type();
    uint8_t ok_code = (uint8_t)(0x80u | cmd);

    switch ((jes_dock_cmd_t)cmd) {
        case JES_DOCK_CMD_IDENTIFY: {
            jes_dock_ident_t id;
            memset(&id, 0, sizeof(id));
            id.dock_type = (uint8_t)dtype;
            id.hw_rev    = (dtype == JES_DOCK_TYPE_NES_72PIN) ? 0x03u : 0x04u; /* NES Rev 0.3, SMS Rev 0.4 */
            id.proto_ver = JES_DOCK_PROTO_VER;
            if (hal->is_powered())     id.flags |= JES_DOCK_FLAG_POWERED;
            if (hal->is_fault())       id.flags |= JES_DOCK_FLAG_FAULT;
            if (hal->button_pressed()) id.flags |= JES_DOCK_FLAG_BTN_PRESSED;
            const char *nm = (dtype == JES_DOCK_TYPE_NES_72PIN)
                ? "JES NES 72-PIN DOCK" : "JES SMS 50-PIN DOCK";
            strncpy(id.name, nm, sizeof(id.name) - 1);
            return finish_frame_idle(hal, build_response(resp, resp_cap, ok_code, seq, (const uint8_t *)&id, sizeof(id)));
        }

        case JES_DOCK_CMD_POWER: {
            if (plen < 1u) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_ARG));
            bool en = pl[0] != 0u;
            bool ok = hal->power_set(en);
            /* power_set() fails only on an overload, and by the time it returns the supply is off and
             * the fault flag has cleared again */
            bool fault = !ok || hal->is_fault();
            hal->set_leds(ok && en, fault);
            if (!ok) {
                return build_error(resp, resp_cap, seq, JES_DOCK_ERR_OVERCURRENT);
            }
            uint8_t out_pl[2] = { (uint8_t)(hal->is_powered() ? 1u : 0u), (uint8_t)(fault ? 1u : 0u) };
            return finish_frame_idle(hal, build_response(resp, resp_cap, ok_code, seq, out_pl, 2u));
        }

        case JES_DOCK_CMD_PROBE_CART: {
            jes_cart_info_t info;
            jes_dock_err_t err = (dtype == JES_DOCK_TYPE_NES_72PIN)
                ? jes_nes_probe(hal, &info)
                : jes_sms_probe(hal, &info);
            if (err != JES_DOCK_OK) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, err));
            return finish_frame_idle(hal, build_response(resp, resp_cap, ok_code, seq, (const uint8_t *)&info, sizeof(info)));
        }

        case JES_DOCK_CMD_READ_PRG: {
            if (plen < sizeof(jes_cart_rw_req_t)) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_ARG));
            jes_cart_rw_req_t rw;
            memcpy(&rw, pl, sizeof(rw));
            if (rw.length == 0u || rw.length > JES_DOCK_MAX_PAYLOAD ||
                resp_cap < JES_DOCK_HEADER_LEN + rw.length + JES_DOCK_CRC_LEN) {
                return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_ARG));
            }
            jes_dock_err_t err = (dtype == JES_DOCK_TYPE_NES_72PIN)
                ? jes_nes_read_prg(hal, rw.mapper_id, rw.offset, resp + 8, rw.length)
                : jes_sms_read_rom(hal, rw.mapper_id, rw.offset, resp + 8, rw.length);
            if (err != JES_DOCK_OK) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, err));
            return finish_frame_idle(hal, build_response(resp, resp_cap, ok_code, seq, NULL, rw.length));
        }

        case JES_DOCK_CMD_READ_CHR: {
            if (dtype != JES_DOCK_TYPE_NES_72PIN) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_UNSUPPORTED));
            if (plen < sizeof(jes_cart_rw_req_t)) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_ARG));
            jes_cart_rw_req_t rw;
            memcpy(&rw, pl, sizeof(rw));
            if (rw.length == 0u || rw.length > JES_DOCK_MAX_PAYLOAD ||
                resp_cap < JES_DOCK_HEADER_LEN + rw.length + JES_DOCK_CRC_LEN) {
                return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_ARG));
            }
            jes_dock_err_t err = jes_nes_read_chr(hal, rw.mapper_id, rw.offset, resp + 8, rw.length);
            if (err != JES_DOCK_OK) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, err));
            return finish_frame_idle(hal, build_response(resp, resp_cap, ok_code, seq, NULL, rw.length));
        }

        case JES_DOCK_CMD_READ_SRAM: {
            if (plen < sizeof(jes_cart_rw_req_t)) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_ARG));
            jes_cart_rw_req_t rw;
            memcpy(&rw, pl, sizeof(rw));
            if (rw.length == 0u || rw.length > JES_DOCK_MAX_PAYLOAD ||
                resp_cap < JES_DOCK_HEADER_LEN + rw.length + JES_DOCK_CRC_LEN) {
                return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_ARG));
            }
            jes_dock_err_t err = (dtype == JES_DOCK_TYPE_NES_72PIN)
                ? jes_nes_read_sram(hal, rw.mapper_id, rw.offset, resp + 8, rw.length)
                : jes_sms_read_sram(hal, rw.mapper_id, rw.offset, resp + 8, rw.length);
            if (err != JES_DOCK_OK) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, err));
            return finish_frame_idle(hal, build_response(resp, resp_cap, ok_code, seq, NULL, rw.length));
        }

        case JES_DOCK_CMD_WRITE_SRAM: {
            if (plen < sizeof(jes_cart_rw_req_t)) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_ARG));
            jes_cart_rw_req_t rw;
            memcpy(&rw, pl, sizeof(rw));
            if (rw.length == 0u || plen < sizeof(jes_cart_rw_req_t) + rw.length) {
                return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_ARG));
            }
            const uint8_t *wdata = pl + sizeof(jes_cart_rw_req_t);
            jes_dock_err_t err = (dtype == JES_DOCK_TYPE_NES_72PIN)
                ? jes_nes_write_sram(hal, rw.mapper_id, rw.offset, wdata, rw.length)
                : jes_sms_write_sram(hal, rw.mapper_id, rw.offset, wdata, rw.length);
            if (err != JES_DOCK_OK) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, err));
            uint8_t wr_pl[2] = { (uint8_t)(rw.length & 0xFFu), (uint8_t)(rw.length >> 8) };
            return finish_frame_idle(hal, build_response(resp, resp_cap, ok_code, seq, wr_pl, 2u));
        }

        case JES_DOCK_CMD_RAW_BUS: {
            if (plen < 5u) return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_ARG));
            if (!hal->is_powered()) return build_error(resp, resp_cap, seq, JES_DOCK_ERR_NO_POWER);
            uint8_t  bus  = pl[0]; /* 0=PRG/SMS, 1=CHR */
            uint8_t  rw   = pl[1]; /* 0=Read, 1=Write */
            uint16_t addr = (uint16_t)pl[2] | ((uint16_t)pl[3] << 8);
            uint8_t  val  = pl[4];
            uint8_t  out_pl[2] = { 0u, 0u };
            if (dtype == JES_DOCK_TYPE_NES_72PIN) {
                if (bus == 0u) {
                    if (rw) hal->nes_prg_write(addr, val);
                    else    out_pl[0] = hal->nes_prg_read(addr);
                } else {
                    if (rw) hal->nes_chr_write(addr, val);
                    else    out_pl[0] = hal->nes_chr_read(addr);
                }
                out_pl[1] = hal->nes_sense_pins(addr);
            } else {
                if (rw) hal->sms_mem_write(addr, val);
                else    out_pl[0] = hal->sms_mem_read(addr);
                out_pl[1] = hal->sms_sense_pins();
            }
            return finish_frame_idle(hal, build_response(resp, resp_cap, ok_code, seq, out_pl, 2u));
        }

        default:
            return finish_frame_idle(hal, build_error(resp, resp_cap, seq, JES_DOCK_ERR_BAD_CMD));
    }
}
