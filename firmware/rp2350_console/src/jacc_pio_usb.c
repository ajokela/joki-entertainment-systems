/*
 * JES Phase 0 Rev 0.7 — J_ACC USB-C Host Driver (Pico-PIO-USB + TinyUSB Host)
 *
 * Hardware pins (Rev 0.7 PCB):
 *   GPIO20 = USB_HOST_DP (D+ with 15k pull-down R57)
 *   GPIO21 = USB_HOST_DM (D- with 15k pull-down R56)
 *   5V VBUS supplied via U11 AP2171WG-7 (1A current-limited, controlled by U10 MCP23S17 GPA3)
 */

#include "jacc_pio_usb.h"
#include "jes_board_rev04.h"
#include "jes_chipset.h"
#include "jes_hid_kbd.h"

#include "pico/stdlib.h"
#include "hardware/dma.h"
#include "pio_usb.h"
#include "tusb.h"

#include <stdio.h>
#include <string.h>

#define JACC_KBD_RING_SZ 64u

static volatile bool       g_dock_mounted = false;
static volatile uint8_t    g_dock_cdc_idx = 0xFFu;
static volatile uint16_t   g_hid_buttons  = 0u;
static volatile bool       g_hid_mounted  = false;

static volatile bool       g_kbd_mounted  = false;
static volatile uint8_t    g_kbd_dev_addr = 0u;
static volatile uint8_t    g_kbd_instance = 0u;
static jes_hid_kbd_state_t g_kbd_state;
static volatile uint8_t    g_kbd_ring[JACC_KBD_RING_SZ];
static volatile uint8_t    g_kbd_head     = 0u;
static volatile uint8_t    g_kbd_tail     = 0u;
static volatile uint8_t    g_kbd_mods     = 0u;
static volatile uint16_t   g_kbd_nav_btns = 0u;
static volatile bool       g_kbd_home_req = false;
static volatile bool       g_kbd_rst_req  = false;
static volatile bool       g_kbd_thm_req  = false;
static uint8_t             g_kbd_led_buf  = 0u;

void jacc_pio_usb_init(void) {
    pio_usb_configuration_t pio_cfg = PIO_USB_DEFAULT_CONFIG;
    pio_cfg.pin_dp     = JES_PIN_USB_HOST_DP; /* GPIO20 = D+, GPIO21 = D- */
    pio_cfg.pinout     = PIO_USB_PINOUT_DPDM;
    /* Place PIO-USB on PIO1 so PIO0 remains completely free for CPU bus experiments */
    pio_cfg.pio_tx_num = 1;
    pio_cfg.pio_rx_num = 1;
    pio_cfg.sm_tx      = 0;
    pio_cfg.sm_rx      = 1;
    pio_cfg.sm_eop     = 2;
    /* Probe an unused DMA channel index (after HSTX claimed its 2 ping-pong channels), then
     * unclaim immediately: Pico-PIO-USB's pio_usb_bus_init() calls dma_claim_mask(1 << tx_ch)
     * inside tuh_init() and panics if the channel bit is already claimed! */
    int free_dma_ch = dma_claim_unused_channel(true);
    dma_channel_unclaim((uint)free_dma_ch);
    pio_cfg.tx_ch      = (uint8_t)free_dma_ch;

    tuh_configure(BOARD_TUH_RHPORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &pio_cfg);
    tuh_init(BOARD_TUH_RHPORT);
}

static inline void jacc_kbd_push(uint8_t ch) {
    uint8_t next = (uint8_t)((g_kbd_head + 1u) & (JACC_KBD_RING_SZ - 1u));
    if (next != g_kbd_tail) {
        g_kbd_ring[g_kbd_head] = ch;
        g_kbd_head = next;
    }
}

void jacc_pio_usb_task(void) {
    tuh_task();
    if (g_kbd_mounted) {
        uint8_t rep = jes_hid_kbd_poll_repeat(&g_kbd_state, to_ms_since_boot(get_absolute_time()));
        if (rep != 0u) jacc_kbd_push(rep);
    }
}

bool jacc_pio_usb_dock_connected(void) {
    return g_dock_mounted && (g_dock_cdc_idx != 0xFFu);
}

uint16_t jacc_pio_usb_hid_buttons(void) {
    uint16_t m = g_hid_mounted ? g_hid_buttons : 0u;
    if (g_kbd_mounted) m |= g_kbd_nav_btns;
    return m;
}

bool jacc_pio_usb_kbd_connected(void) {
    return g_kbd_mounted;
}

uint8_t jacc_pio_usb_kbd_mods(void) {
    return g_kbd_mods;
}

bool jacc_pio_usb_pop_key(uint8_t *out_ch) {
    if (g_kbd_head == g_kbd_tail) return false;
    *out_ch = g_kbd_ring[g_kbd_tail];
    g_kbd_tail = (uint8_t)((g_kbd_tail + 1u) & (JACC_KBD_RING_SZ - 1u));
    return true;
}

void jacc_pio_usb_take_hotkeys(bool *out_home, bool *out_reset, bool *out_theme) {
    if (out_home)  { *out_home  = g_kbd_home_req; g_kbd_home_req = false; }
    if (out_reset) { *out_reset = g_kbd_rst_req;  g_kbd_rst_req  = false; }
    if (out_theme) { *out_theme = g_kbd_thm_req;  g_kbd_thm_req  = false; }
}

/* --- TinyUSB Host CDC Callbacks (NES / SMS Cartridge Reader Docks) --- */

void tuh_cdc_mount_cb(uint8_t idx) {
    g_dock_cdc_idx = idx;
    g_dock_mounted = true;
    printf("[J_ACC] USB CDC Cartridge Dock mounted (idx=%u)\n", idx);
}

void tuh_cdc_umount_cb(uint8_t idx) {
    if (g_dock_cdc_idx == idx) {
        g_dock_mounted = false;
        g_dock_cdc_idx = 0xFFu;
        printf("[J_ACC] USB CDC Cartridge Dock disconnected\n");
    }
}

void tuh_cdc_rx_cb(uint8_t idx) {
    (void)idx;
}

/* --- TinyUSB Host HID Callbacks (Wired USB-C Gamepads & Keyboards on J_ACC) --- */

void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance, uint8_t const *desc_report, uint16_t desc_len) {
    (void)desc_report;
    (void)desc_len;
    uint8_t proto = tuh_hid_interface_protocol(dev_addr, instance);
    if (proto == HID_ITF_PROTOCOL_MOUSE) {
        /* Ignore mouse sub-interfaces on combo wireless/wired keyboards so they never steal Player 1 */
        return;
    }
    if (proto == HID_ITF_PROTOCOL_KEYBOARD) {
        g_kbd_mounted  = true;
        g_kbd_dev_addr = dev_addr;
        g_kbd_instance = instance;
        g_kbd_mods     = 0u;
        g_kbd_nav_btns = 0u;
        jes_hid_kbd_init(&g_kbd_state);
        printf("[J_ACC] Wired USB HID Keyboard mounted (addr=%u)\n", dev_addr);
    } else {
        g_hid_mounted = true;
        g_hid_buttons = JES_BTN_CONNECTED;
    }
    (void)tuh_hid_receive_report(dev_addr, instance);
}

void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance) {
    if (g_kbd_mounted && g_kbd_dev_addr == dev_addr && g_kbd_instance == instance) {
        g_kbd_mounted  = false;
        g_kbd_mods     = 0u;
        g_kbd_nav_btns = 0u;
        jes_hid_kbd_init(&g_kbd_state);
        printf("[J_ACC] Wired USB HID Keyboard disconnected\n");
    } else {
        g_hid_mounted = false;
        g_hid_buttons = 0u;
    }
}

void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance, uint8_t const *report, uint16_t len) {
    if (tuh_hid_interface_protocol(dev_addr, instance) == HID_ITF_PROTOCOL_KEYBOARD) {
        if (len >= 8u) {
            jes_hid_kbd_events_t ev;
            uint32_t now_ms = to_ms_since_boot(get_absolute_time());
            jes_hid_kbd_process_report(&g_kbd_state, report[0], report + 2, 6u, now_ms, &ev);
            for (uint8_t i = 0; i < ev.ascii_count; i++) {
                jacc_kbd_push(ev.ascii[i]);
            }
            g_kbd_mods     = ev.mods;
            g_kbd_nav_btns = ev.nav_buttons;
            if (ev.home_trigger)  g_kbd_home_req = true;
            if (ev.reset_trigger) g_kbd_rst_req  = true;
            if (ev.theme_trigger) g_kbd_thm_req  = true;
            if (ev.caps_led_changed) {
                g_kbd_led_buf = ev.led_mask;
                (void)tuh_hid_set_report(dev_addr, instance, 0u, HID_REPORT_TYPE_OUTPUT, &g_kbd_led_buf, 1u);
            }
        }
        (void)tuh_hid_receive_report(dev_addr, instance);
        return;
    }

    /* Generic 8-byte USB HID gamepad report mapping (NES/SNES/8BitDo wired D-Input layout):
     *   report[0] = X axis (0x00=left, 0x7F=center, 0xFF=right)
     *   report[1] = Y axis (0x00=up,   0x7F=center, 0xFF=down)
     *   report[5] = face buttons, report[6] = shoulders / select / start */
    if (len >= 7u) {
        uint16_t m = JES_BTN_CONNECTED;
        if (report[0] < 0x40u) m |= JES_BTN_LEFT;
        if (report[0] > 0xC0u) m |= JES_BTN_RIGHT;
        if (report[1] < 0x40u) m |= JES_BTN_UP;
        if (report[1] > 0xC0u) m |= JES_BTN_DOWN;
        if (report[5] & 0x20u) m |= JES_BTN_A;
        if (report[5] & 0x40u) m |= JES_BTN_B;
        if (report[5] & 0x10u) m |= JES_BTN_X;
        if (report[5] & 0x80u) m |= JES_BTN_Y;
        if (report[6] & 0x01u) m |= JES_BTN_L1;
        if (report[6] & 0x02u) m |= JES_BTN_R1;
        if (report[6] & 0x10u) m |= JES_BTN_SELECT;
        if (report[6] & 0x20u) m |= JES_BTN_START;
        g_hid_buttons = m;
    }
    (void)tuh_hid_receive_report(dev_addr, instance);
}

/* --- Blocking JECD Transport Wrapper Over TinyUSB Host CDC --- */

static size_t cdc_host_write_bytes(const uint8_t *buf, size_t len, void *ctx) {
    (void)ctx;
    if (!jacc_pio_usb_dock_connected()) return 0u;
    uint8_t idx = g_dock_cdc_idx;
    size_t sent = 0u;
    absolute_time_t deadline = make_timeout_time_ms(1000);
    while (sent < len && !time_reached(deadline)) {
        tuh_task();
        if (!jacc_pio_usb_dock_connected()) return sent;
        uint32_t avail = tuh_cdc_write_available(idx);
        if (avail > 0u) {
            uint32_t chunk = (uint32_t)((len - sent) < avail ? (len - sent) : avail);
            sent += tuh_cdc_write(idx, buf + sent, chunk);
            tuh_cdc_write_flush(idx);
        }
    }
    return sent;
}

static size_t cdc_host_read_bytes(uint8_t *buf, size_t len, uint32_t timeout_ms, void *ctx) {
    (void)ctx;
    if (!jacc_pio_usb_dock_connected()) return 0u;
    uint8_t idx = g_dock_cdc_idx;
    size_t got = 0u;
    absolute_time_t deadline = make_timeout_time_ms(timeout_ms);
    while (got < len && !time_reached(deadline)) {
        tuh_task();
        if (!jacc_pio_usb_dock_connected()) return got;
        uint32_t avail = tuh_cdc_read_available(idx);
        if (avail > 0u) {
            uint32_t chunk = (uint32_t)((len - got) < avail ? (len - got) : avail);
            got += tuh_cdc_read(idx, buf + got, chunk);
        }
    }
    return got;
}

jacc_transport_t jacc_pio_usb_cdc_transport(void) {
    jacc_transport_t t = {
        .write_bytes = cdc_host_write_bytes,
        .read_bytes  = cdc_host_read_bytes,
        .ctx         = NULL,
    };
    return t;
}
