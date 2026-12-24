/*
 * JES Modular USB-C Cartridge Reader Dock — RP2350B Main Entrypoint
 * Exposes a TinyUSB CDC ACM port (for Mac/PC tools/jes_cart_tool.py AND JES J_ACC PIO-USB Host)
 * running the framed CRC-16 JES Cart Bridge protocol ("JECD").
 */

#include "dock_hw.h"
#include "pico/stdlib.h"
#include "tusb.h"
#include <string.h>

static jes_dock_proto_t g_proto;
static uint8_t g_resp_buf[JES_DOCK_HEADER_LEN + JES_DOCK_MAX_PAYLOAD + JES_DOCK_CRC_LEN];

static void cdc_write_all(const uint8_t *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        tud_task();
        uint32_t avail = tud_cdc_write_available();
        if (avail > 0) {
            uint32_t chunk = (uint32_t)((len - sent) < avail ? (len - sent) : avail);
            sent += tud_cdc_write(buf + sent, chunk);
            tud_cdc_write_flush();
        }
    }
}

static void feed_rx_byte(uint8_t b) {
    /* Sync to 4-byte magic 'J','E','C','D' */
    if (g_proto.rx_pos == 0 && b != JES_DOCK_MAGIC0) return;
    if (g_proto.rx_pos == 1 && b != JES_DOCK_MAGIC1) { g_proto.rx_pos = (b == JES_DOCK_MAGIC0) ? 1 : 0; return; }
    if (g_proto.rx_pos == 2 && b != JES_DOCK_MAGIC2) { g_proto.rx_pos = (b == JES_DOCK_MAGIC0) ? 1 : 0; return; }
    if (g_proto.rx_pos == 3 && b != JES_DOCK_MAGIC3) { g_proto.rx_pos = (b == JES_DOCK_MAGIC0) ? 1 : 0; return; }

    g_proto.rx_buf[g_proto.rx_pos++] = b;

    if (g_proto.rx_pos == JES_DOCK_HEADER_LEN) {
        uint16_t plen = (uint16_t)g_proto.rx_buf[6] | ((uint16_t)g_proto.rx_buf[7] << 8);
        if (plen > JES_DOCK_MAX_PAYLOAD) {
            g_proto.rx_pos = 0;
            return;
        }
        g_proto.expected_len = (uint16_t)(JES_DOCK_HEADER_LEN + plen + JES_DOCK_CRC_LEN);
    }

    if (g_proto.rx_pos >= JES_DOCK_HEADER_LEN && g_proto.rx_pos == g_proto.expected_len) {
        size_t rlen = jes_dock_proto_handle_frame(
            &g_proto, g_proto.rx_buf, g_proto.rx_pos, g_resp_buf, sizeof(g_resp_buf));
        g_proto.rx_pos = 0;
        g_proto.expected_len = 0;
        if (rlen > 0) {
            cdc_write_all(g_resp_buf, rlen);
        }
    }
}

int main(void) {
    const jes_dock_hal_t *hal = jes_dock_rp2350_hal();
    hal->init();
    jes_dock_proto_init(&g_proto, hal);
    tusb_init();

    bool prev_btn = false;
    uint32_t btn_time = time_us_32();
    while (true) {
        tud_task();

        /* Continuous hardware overcurrent fault monitor (AP2171WG-7 ~FLG) */
        if (hal->is_powered() && hal->is_fault()) {
            hal->power_set(false);
            hal->set_leds(false, true);
        }

        /* Front READ/EJECT button safely powers down cartridge for hot-swap removal. Changes within
         * 30 ms of the last one are contact bounce, not a second press. */
        bool btn = hal->button_pressed();
        if (btn != prev_btn && time_us_32() - btn_time < 30000u) btn = prev_btn;
        bool btn_change = btn != prev_btn;
        if (btn && !prev_btn) {
            if (hal->is_powered()) {
                hal->power_set(false);
                hal->set_leds(false, false);
            } else {
                bool ok = hal->power_set(true);
                hal->set_leds(ok, !ok);
            }
        }
        prev_btn = btn;
        if (btn_change) btn_time = time_us_32();

        /* Stream incoming framed JECD packets from JES J_ACC or Mac/PC */
        if (tud_cdc_available()) {
            uint8_t tmp[64];
            uint32_t n = tud_cdc_read(tmp, sizeof(tmp));
            for (uint32_t i = 0; i < n; i++) {
                feed_rx_byte(tmp[i]);
            }
        }
    }
    return 0;
}
