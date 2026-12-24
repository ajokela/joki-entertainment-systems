/*
 * JES Phase 0 Rev 0.7 — Bluepad32 Custom Platform for ESP32-WROOM-32E
 *
 * Supports up to 4 simultaneous Bluetooth Classic (BR/EDR) and BLE controllers
 * (8BitDo SN30 Pro, 8BitDo M30, DualSense, DualShock 4, Switch Pro, Xbox Series).
 *
 * Ergonomic Nintendo/JES Face-Button Mapping (matches physical legends on 8BitDo SN30 Pro):
 *   East  (Bluepad32 BUTTON_B) -> JES_BTN_A  (NES A / Confirm)
 *   South (Bluepad32 BUTTON_A) -> JES_BTN_B  (NES B / Cancel)
 *   North (Bluepad32 BUTTON_Y) -> JES_BTN_X
 *   West  (Bluepad32 BUTTON_X) -> JES_BTN_Y
 *   Home  (MISC_BUTTON_SYSTEM / OOB System) -> JES_IPC_SYS_HOME_COMBO (Hardware OSD)
 *   Select + Start held >= 750ms            -> JES_IPC_SYS_RESET_COMBO (Hard Reset)
 */

#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "esp_timer.h"
#include <uni.h>
#include <parser/uni_hid_parser_keyboard.h>

#include "jes_esp_ipc.h"
#include "jes_hid_kbd.h"

#define JES_BT_MAX_PADS     4
#define JES_BT_KBD_RING_SZ  128u
#define JES_AXIS_DEADZONE   220 /* Bluepad32 normalized range: -512..+511 */
#define JES_RESET_HOLD_US   750000ll
#define JES_HOME_PULSE_US   200000ll

typedef struct {
    int8_t player_idx; /* 0..3 or -1 if unassigned / keyboard */
    bool   is_keyboard;
} jes_bp_instance_t;

static portMUX_TYPE        g_pad_mux = portMUX_INITIALIZER_UNLOCKED;
static uint16_t            g_pad_masks[JES_BT_MAX_PADS];
static uni_hid_device_t   *g_pad_devs[JES_BT_MAX_PADS];
static uni_hid_device_t   *g_kbd_dev = NULL;
static jes_hid_kbd_state_t g_kbd_state;
static uint8_t             g_kbd_ring[JES_BT_KBD_RING_SZ];
static uint8_t             g_kbd_head = 0u;
static uint8_t             g_kbd_tail = 0u;
static uint8_t             g_kbd_mods = 0u;
static uint16_t            g_kbd_nav_buttons = 0u;
static volatile bool       g_bt_pairing = true; /* Open for pairing on first boot */
static volatile int64_t    g_home_until_us = 0;
static volatile int64_t    g_theme_until_us = 0;
static volatile int64_t    g_kbd_reset_until_us = 0;
static int64_t             g_reset_start_us = 0;
static volatile bool       g_reset_combo = false;

static jes_bp_instance_t *get_jes_instance(uni_hid_device_t *d) {
    return (jes_bp_instance_t *)&d->platform_data[0];
}

static uint16_t map_gamepad_to_jes_mask(const uni_gamepad_t *gp) {
    uint16_t m = JES_BTN_CONNECTED;

    /* D-Pad + Left Analog Stick */
    if ((gp->dpad & DPAD_UP)    || (gp->axis_y < -JES_AXIS_DEADZONE)) m |= JES_BTN_UP;
    if ((gp->dpad & DPAD_DOWN)  || (gp->axis_y >  JES_AXIS_DEADZONE)) m |= JES_BTN_DOWN;
    if ((gp->dpad & DPAD_LEFT)  || (gp->axis_x < -JES_AXIS_DEADZONE)) m |= JES_BTN_LEFT;
    if ((gp->dpad & DPAD_RIGHT) || (gp->axis_x >  JES_AXIS_DEADZONE)) m |= JES_BTN_RIGHT;

    /* Nintendo / 8BitDo SN30 Pro positional mapping (East=A, South=B, North=X, West=Y) */
    if (gp->buttons & BUTTON_B)          m |= JES_BTN_A;
    if (gp->buttons & BUTTON_A)          m |= JES_BTN_B;
    if (gp->buttons & BUTTON_Y)          m |= JES_BTN_X;
    if (gp->buttons & BUTTON_X)          m |= JES_BTN_Y;

    if (gp->buttons & BUTTON_SHOULDER_L) m |= JES_BTN_L1;
    if (gp->buttons & BUTTON_SHOULDER_R) m |= JES_BTN_R1;
    if (gp->buttons & BUTTON_TRIGGER_L)  m |= JES_BTN_L2;
    if (gp->buttons & BUTTON_TRIGGER_R)  m |= JES_BTN_R2;
    if (gp->buttons & BUTTON_THUMB_L)    m |= JES_BTN_THUMBL;

    if (gp->misc_buttons & MISC_BUTTON_SELECT) m |= JES_BTN_SELECT;
    if (gp->misc_buttons & MISC_BUTTON_START)  m |= JES_BTN_START;

    return m;
}

void jes_bt_request_pairing(uint8_t mode) {
    if (mode == 2u) {
        /* Forget all stored Bluetooth link keys and re-open pairing */
        uni_bt_del_keys_safe();
        uni_bt_start_scanning_and_autoconnect_safe();
        uni_bt_allow_incoming_connections(true);
        g_bt_pairing = true;
    } else if (mode == 1u) {
        uni_bt_start_scanning_and_autoconnect_safe();
        uni_bt_allow_incoming_connections(true);
        g_bt_pairing = true;
    } else {
        uni_bt_stop_scanning_safe();
        uni_bt_allow_incoming_connections(false);
        g_bt_pairing = false;
    }
}

bool jes_bt_is_pairing(void) {
    return g_bt_pairing;
}

static inline void kbd_ring_push_locked(uint8_t ch) {
    uint8_t next = (uint8_t)((g_kbd_head + 1u) & (JES_BT_KBD_RING_SZ - 1u));
    if (next != g_kbd_tail) {
        g_kbd_ring[g_kbd_head] = ch;
        g_kbd_head = next;
    }
}

uint8_t jes_bt_pop_kbd_bytes(uint8_t *dst, uint8_t max_len) {
    uint8_t n = 0u;
    portENTER_CRITICAL(&g_pad_mux);
    while (n < max_len && g_kbd_head != g_kbd_tail) {
        dst[n++] = g_kbd_ring[g_kbd_tail];
        g_kbd_tail = (uint8_t)((g_kbd_tail + 1u) & (JES_BT_KBD_RING_SZ - 1u));
    }
    portEXIT_CRITICAL(&g_pad_mux);
    return n;
}

void jes_bt_get_pad_snapshot(jes_ipc_pad_state_t *out_pads) {
    int64_t now = esp_timer_get_time();
    uint32_t now_ms = (uint32_t)(now / 1000ll);
    uint8_t connected = 0u;

    portENTER_CRITICAL(&g_pad_mux);
    if (g_kbd_dev != NULL) {
        uint8_t rep = jes_hid_kbd_poll_repeat(&g_kbd_state, now_ms);
        if (rep != 0u) kbd_ring_push_locked(rep);
    }
    for (int i = 0; i < JES_BT_MAX_PADS; i++) {
        out_pads->pad_buttons[i] = g_pad_masks[i];
        if (g_pad_devs[i] != NULL) connected++;
    }
    /* Allow paired Bluetooth keyboard Arrow/Enter/Esc keys to drive BIOS & OSD menus */
    if (g_kbd_dev != NULL && g_kbd_nav_buttons != 0u) {
        out_pads->pad_buttons[0] |= g_kbd_nav_buttons;
    }
    out_pads->kbd_mods = g_kbd_mods;
    bool kbd_present  = (g_kbd_dev != NULL);
    bool home_active  = (now < g_home_until_us);
    bool reset_active = g_reset_combo || (now < g_kbd_reset_until_us);
    bool theme_active = (now < g_theme_until_us);
    portEXIT_CRITICAL(&g_pad_mux);

    out_pads->bt_connected = connected;
    if (g_bt_pairing) out_pads->sys_flags |= JES_IPC_SYS_BT_PAIRING;
    else              out_pads->sys_flags &= (uint8_t)~JES_IPC_SYS_BT_PAIRING;

    if (home_active)  out_pads->sys_flags |= JES_IPC_SYS_HOME_COMBO;
    else              out_pads->sys_flags &= (uint8_t)~JES_IPC_SYS_HOME_COMBO;

    if (reset_active) out_pads->sys_flags |= JES_IPC_SYS_RESET_COMBO;
    else              out_pads->sys_flags &= (uint8_t)~JES_IPC_SYS_RESET_COMBO;

    if (kbd_present)  out_pads->sys_flags |= JES_IPC_SYS_KBD_PRESENT;
    else              out_pads->sys_flags &= (uint8_t)~JES_IPC_SYS_KBD_PRESENT;

    if (theme_active) out_pads->sys_flags |= JES_IPC_SYS_THEME_COMBO;
    else              out_pads->sys_flags &= (uint8_t)~JES_IPC_SYS_THEME_COMBO;
}

/* ============================================================================
 * Bluepad32 uni_platform Callbacks
 * ============================================================================ */

static void jes_bp_init(int argc, const char **argv) {
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    memset(g_pad_masks, 0, sizeof(g_pad_masks));
    memset(g_pad_devs, 0, sizeof(g_pad_devs));
    g_kbd_dev = NULL;
    g_kbd_head = g_kbd_tail = 0u;
    g_kbd_mods = 0u;
    g_kbd_nav_buttons = 0u;
    jes_hid_kbd_init(&g_kbd_state);
    logi("JES Bluepad32 platform initialized (Gamepads + BT HID Keyboards)\n");
}

static void jes_bp_on_init_complete(void) {
    /* Allow previously paired controllers to auto-reconnect & new controllers to pair */
    uni_bt_start_scanning_and_autoconnect_unsafe();
    uni_bt_allow_incoming_connections(true);
    g_bt_pairing = true;
    logi("JES Bluepad32 ready: BT Classic + BLE scanning active\n");
}

static uni_error_t jes_bp_on_device_discovered(bd_addr_t addr, const char *name, uint16_t cod, uint8_t rssi) {
    ARG_UNUSED(addr);
    ARG_UNUSED(name);
    ARG_UNUSED(cod);
    ARG_UNUSED(rssi);
    return UNI_ERROR_SUCCESS;
}

static void jes_bp_on_device_connected(uni_hid_device_t *d) {
    jes_bp_instance_t *ins = get_jes_instance(d);
    ins->player_idx = -1;
    ins->is_keyboard = false;
}

static void jes_bp_on_device_disconnected(uni_hid_device_t *d) {
    jes_bp_instance_t *ins = get_jes_instance(d);
    portENTER_CRITICAL(&g_pad_mux);
    if (ins->is_keyboard && g_kbd_dev == d) {
        g_kbd_dev = NULL;
        g_kbd_mods = 0u;
        g_kbd_nav_buttons = 0u;
        jes_hid_kbd_init(&g_kbd_state);
    }
    if (ins->player_idx >= 0 && ins->player_idx < JES_BT_MAX_PADS) {
        g_pad_devs[ins->player_idx] = NULL;
        g_pad_masks[ins->player_idx] = 0u;
    }
    portEXIT_CRITICAL(&g_pad_mux);
    ins->player_idx = -1;
    ins->is_keyboard = false;
    logi("JES BT HID device disconnected\n");
}

static uni_error_t jes_bp_on_device_ready(uni_hid_device_t *d) {
    jes_bp_instance_t *ins = get_jes_instance(d);

    /* Dedicated Bluetooth Classic/BLE HID Keyboard slot (never consumes Player 1..4 gamepad slots!) */
    if (uni_hid_device_is_keyboard(d)) {
        portENTER_CRITICAL(&g_pad_mux);
        g_kbd_dev = d;
        g_kbd_mods = 0u;
        g_kbd_nav_buttons = 0u;
        jes_hid_kbd_init(&g_kbd_state);
        portEXIT_CRITICAL(&g_pad_mux);
        ins->player_idx = -1;
        ins->is_keyboard = true;
        logi("JES BT HID Keyboard ready!\n");
        return UNI_ERROR_SUCCESS;
    }

    /* Reject non-gamepad/non-keyboard HID devices (e.g. BT mice) so they never steal Player 1..4 slots */
    if (!uni_hid_device_is_gamepad(d)) {
        logi("JES BT ignoring non-gamepad/non-keyboard HID device\n");
        return UNI_ERROR_INVALID_CONTROLLER;
    }

    int8_t slot = -1;

    portENTER_CRITICAL(&g_pad_mux);
    for (int i = 0; i < JES_BT_MAX_PADS; i++) {
        if (g_pad_devs[i] == NULL) {
            g_pad_devs[i] = d;
            g_pad_masks[i] = JES_BTN_CONNECTED;
            slot = (int8_t)i;
            break;
        }
    }
    portEXIT_CRITICAL(&g_pad_mux);

    if (slot < 0) {
        return UNI_ERROR_NO_SLOTS;
    }
    ins->player_idx = slot;

    /* Set player LED (1..4) and give a quick tactile rumble confirmation */
    if (d->report_parser.set_player_leds != NULL) {
        d->report_parser.set_player_leds(d, (uint8_t)(1u << slot));
    }
    if (d->report_parser.play_dual_rumble != NULL) {
        d->report_parser.play_dual_rumble(d, 0, 120, 120, 60);
    }

    logi("JES BT Player %d ready!\n", slot + 1);
    return UNI_ERROR_SUCCESS;
}

static void jes_bp_on_controller_data(uni_hid_device_t *d, uni_controller_t *ctl) {
    if (ctl->klass == UNI_CONTROLLER_CLASS_KEYBOARD) {
        int64_t now = esp_timer_get_time();
        uint32_t now_ms = (uint32_t)(now / 1000ll);
        jes_hid_kbd_events_t ev;

        portENTER_CRITICAL(&g_pad_mux);
        if (g_kbd_dev == NULL) g_kbd_dev = d;
        jes_hid_kbd_process_report(&g_kbd_state,
                                   ctl->keyboard.modifiers,
                                   ctl->keyboard.pressed_keys,
                                   UNI_KEYBOARD_PRESSED_KEYS_MAX,
                                   now_ms,
                                   &ev);
        for (uint8_t i = 0; i < ev.ascii_count; i++) {
            kbd_ring_push_locked(ev.ascii[i]);
        }
        g_kbd_mods = ev.mods;
        g_kbd_nav_buttons = ev.nav_buttons;
        if (ev.home_trigger)  g_home_until_us      = now + JES_HOME_PULSE_US;
        if (ev.reset_trigger) g_kbd_reset_until_us = now + JES_HOME_PULSE_US;
        if (ev.theme_trigger) g_theme_until_us     = now + JES_HOME_PULSE_US;
        portEXIT_CRITICAL(&g_pad_mux);

        if (ev.caps_led_changed) {
            uni_hid_parser_keyboard_set_leds(d, ev.led_mask);
        }
        return;
    }

    if (ctl->klass != UNI_CONTROLLER_CLASS_GAMEPAD) return;
    jes_bp_instance_t *ins = get_jes_instance(d);
    if (ins->player_idx < 0 || ins->player_idx >= JES_BT_MAX_PADS) return;

    const uni_gamepad_t *gp = &ctl->gamepad;
    uint16_t mask = map_gamepad_to_jes_mask(gp);
    int64_t now = esp_timer_get_time();

    portENTER_CRITICAL(&g_pad_mux);
    g_pad_masks[ins->player_idx] = mask;
    if (gp->misc_buttons & MISC_BUTTON_SYSTEM) {
        g_home_until_us = now + JES_HOME_PULSE_US;
    }
    if (ins->player_idx == 0) {
        const uint16_t sel_start = JES_BTN_SELECT | JES_BTN_START;
        if ((mask & sel_start) == sel_start) {
            if (g_reset_start_us == 0) g_reset_start_us = now;
            if ((now - g_reset_start_us) >= JES_RESET_HOLD_US) {
                g_reset_combo = true;
            }
        } else {
            g_reset_start_us = 0;
            g_reset_combo = false;
        }
    }
    portEXIT_CRITICAL(&g_pad_mux);
}

static const uni_property_t *jes_bp_get_property(uni_property_idx_t idx) {
    ARG_UNUSED(idx);
    return NULL;
}

static void jes_bp_on_oob_event(uni_platform_oob_event_t event, void *data) {
    ARG_UNUSED(data);
    if (event == UNI_PLATFORM_OOB_GAMEPAD_SYSTEM_BUTTON) {
        int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&g_pad_mux);
        g_home_until_us = now + JES_HOME_PULSE_US;
        portEXIT_CRITICAL(&g_pad_mux);
    }
}

struct uni_platform *jes_get_bluepad32_platform(void) {
    static struct uni_platform plat = {
        .name                 = "jes_console",
        .init                 = jes_bp_init,
        .on_init_complete     = jes_bp_on_init_complete,
        .on_device_discovered = jes_bp_on_device_discovered,
        .on_device_connected  = jes_bp_on_device_connected,
        .on_device_disconnected = jes_bp_on_device_disconnected,
        .on_device_ready      = jes_bp_on_device_ready,
        .on_oob_event         = jes_bp_on_oob_event,
        .on_controller_data   = jes_bp_on_controller_data,
        .get_property         = jes_bp_get_property,
    };
    return &plat;
}
