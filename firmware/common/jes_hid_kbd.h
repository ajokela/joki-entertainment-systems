#ifndef JES_HID_KBD_H
#define JES_HID_KBD_H

/*
 * JES Phase 0 — Shared USB HID Keyboard (Usage Page 0x07) -> ASCII Translator
 *
 * Used identically by:
 *   - U3 ESP32-WROOM-32E Bluepad32 BT Classic/BLE keyboards (uni_keyboard_t)
 *   - U2 RP2350B J_ACC PIO-USB Host wired USB-C keyboards (hid_keyboard_report_t)
 *   - Host C11 unit tests (firmware/rp2350_console/tests/test_console_fw.c)
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define JES_HID_KBD_MAX_KEYS      10u
#define JES_HID_MOD_LCTRL         (1u << 0)
#define JES_HID_MOD_LSHIFT        (1u << 1)
#define JES_HID_MOD_LALT          (1u << 2)
#define JES_HID_MOD_LGUI          (1u << 3)
#define JES_HID_MOD_RCTRL         (1u << 4)
#define JES_HID_MOD_RSHIFT        (1u << 5)
#define JES_HID_MOD_RALT          (1u << 6)
#define JES_HID_MOD_RGUI          (1u << 7)

#define JES_HID_LED_CAPS_LOCK     (1u << 1)

/* Key repeat timing (ms) */
#define JES_HID_REPEAT_DELAY_MS   450u
#define JES_HID_REPEAT_RATE_MS    50u

/* Navigation button bits mirrored from jes_chipset.h (avoiding header coupling) */
#define JES_KBD_NAV_A             (1u << 0)
#define JES_KBD_NAV_B             (1u << 1)
#define JES_KBD_NAV_UP            (1u << 4)
#define JES_KBD_NAV_DOWN          (1u << 5)
#define JES_KBD_NAV_LEFT          (1u << 6)
#define JES_KBD_NAV_RIGHT         (1u << 7)

typedef struct {
    uint8_t  prev_keys[JES_HID_KBD_MAX_KEYS];
    uint8_t  prev_count;
    uint8_t  last_mods;
    uint8_t  repeat_usage;
    uint32_t repeat_next_ms;
    bool     caps_lock;
} jes_hid_kbd_state_t;

typedef struct {
    uint8_t  ascii[JES_HID_KBD_MAX_KEYS];
    uint8_t  ascii_count;
    uint8_t  mods;
    uint16_t nav_buttons;      /* Live held Arrow/Enter/Esc mask for BIOS/OSD navigation */
    bool     home_trigger;     /* F11 -> Hardware OSD Menu */
    bool     reset_trigger;    /* F12 or Ctrl+Alt+Del -> Hard Reset to Boot BIOS */
    bool     theme_trigger;    /* F9 -> Cycle CRT Phosphor Theme (Amber/Green/Navy) */
    bool     caps_led_changed; /* True when physical Caps Lock LED should be updated */
    uint8_t  led_mask;         /* USB HID LED output report byte */
} jes_hid_kbd_events_t;

static inline void jes_hid_kbd_init(jes_hid_kbd_state_t *st) {
    memset(st, 0, sizeof(*st));
}

static inline uint8_t jes_hid_usage_to_ascii(uint8_t usage, uint8_t mods, bool caps_lock) {
    bool shift = (mods & (JES_HID_MOD_LSHIFT | JES_HID_MOD_RSHIFT)) != 0u;
    bool ctrl  = (mods & (JES_HID_MOD_LCTRL  | JES_HID_MOD_RCTRL))  != 0u;

    /* Letters A..Z (0x04..0x1D) */
    if (usage >= 0x04u && usage <= 0x1Du) {
        uint8_t idx = (uint8_t)(usage - 0x04u);
        if (ctrl) return (uint8_t)(idx + 1u); /* Ctrl+A..Z -> 0x01..0x1A (Ctrl+C = 0x03!) */
        bool upper = (shift != caps_lock);
        return (uint8_t)((upper ? 'A' : 'a') + idx);
    }

    /* Number row 1..0 (0x1E..0x27) */
    if (usage >= 0x1Eu && usage <= 0x27u) {
        static const char k_num_lo[11] = "1234567890";
        static const char k_num_hi[11] = "!@#$%^&*()";
        return (uint8_t)(shift ? k_num_hi[usage - 0x1Eu] : k_num_lo[usage - 0x1Eu]);
    }

    /* Standard control & punctuation keys (0x28..0x38) */
    switch (usage) {
        case 0x28u: return '\r';                    /* Enter -> CR (0x0D) */
        case 0x29u: return 0x1Bu;                   /* Escape */
        case 0x2Au: return '\b';                    /* Backspace (0x08) */
        case 0x2Bu: return '\t';                    /* Tab (0x09) */
        case 0x2Cu: return ' ';                     /* Space */
        case 0x2Du: return shift ? '_' : '-';
        case 0x2Eu: return shift ? '+' : '=';
        case 0x2Fu: return ctrl ? 0x1Bu : (shift ? '{' : '[');
        case 0x30u: return ctrl ? 0x1Du : (shift ? '}' : ']');
        case 0x31u: return ctrl ? 0x1Cu : (shift ? '|' : '\\');
        case 0x32u: return shift ? '~' : '#';       /* Non-US #/~ */
        case 0x33u: return shift ? ':' : ';';
        case 0x34u: return shift ? '"' : '\'';
        case 0x35u: return shift ? '~' : '`';
        case 0x36u: return shift ? '<' : ',';
        case 0x37u: return shift ? '>' : '.';
        case 0x38u: return shift ? '?' : '/';
        case 0x4Cu: return 0x7Fu;                   /* Forward Delete -> DEL */
        case 0x54u: return '/';                     /* Keypad / */
        case 0x55u: return '*';                     /* Keypad * */
        case 0x56u: return '-';                     /* Keypad - */
        case 0x57u: return '+';                     /* Keypad + */
        case 0x58u: return '\r';                    /* Keypad Enter */
        case 0x59u: return '1';
        case 0x5Au: return '2';
        case 0x5Bu: return '3';
        case 0x5Cu: return '4';
        case 0x5Du: return '5';
        case 0x5Eu: return '6';
        case 0x5Fu: return '7';
        case 0x60u: return '8';
        case 0x61u: return '9';
        case 0x62u: return '0';
        case 0x63u: return '.';
        case 0x64u: return shift ? '|' : '\\';      /* Non-US \ | */
        default:    return 0x00u;
    }
}

static inline bool jes_hid_key_in_list(uint8_t key, const uint8_t *list, uint8_t count) {
    for (uint8_t i = 0; i < count; i++) {
        if (list[i] == key) return true;
    }
    return false;
}

static inline void jes_hid_kbd_process_report(jes_hid_kbd_state_t *st,
                                              uint8_t mods,
                                              const uint8_t *keys,
                                              uint8_t key_count,
                                              uint32_t now_ms,
                                              jes_hid_kbd_events_t *out) {
    memset(out, 0, sizeof(*out));
    out->mods = mods;
    st->last_mods = mods;

    if (key_count > JES_HID_KBD_MAX_KEYS) key_count = JES_HID_KBD_MAX_KEYS;

    /* Sanitize live pressed keys (ignore 0x00..0x03 error/rollover sentinels) */
    uint8_t cur[JES_HID_KBD_MAX_KEYS];
    uint8_t cur_n = 0u;
    for (uint8_t i = 0; i < key_count; i++) {
        uint8_t u = keys[i];
        if (u >= 0x04u) {
            cur[cur_n++] = u;
        }
    }

    bool ctrl = (mods & (JES_HID_MOD_LCTRL | JES_HID_MOD_RCTRL)) != 0u;
    bool alt  = (mods & (JES_HID_MOD_LALT  | JES_HID_MOD_RALT))  != 0u;

    /* Live held navigation mask (allows operating BIOS Menu / OSD purely from BT/USB keyboard) */
    for (uint8_t i = 0; i < cur_n; i++) {
        switch (cur[i]) {
            case 0x52u: out->nav_buttons |= JES_KBD_NAV_UP;    break;
            case 0x51u: out->nav_buttons |= JES_KBD_NAV_DOWN;  break;
            case 0x50u: out->nav_buttons |= JES_KBD_NAV_LEFT;  break;
            case 0x4Fu: out->nav_buttons |= JES_KBD_NAV_RIGHT; break;
            case 0x28u:
            case 0x58u: out->nav_buttons |= JES_KBD_NAV_A;     break;
            case 0x29u: out->nav_buttons |= JES_KBD_NAV_B;     break;
            default: break;
        }
    }

    /* Edge-detect newly pressed keys */
    for (uint8_t i = 0; i < cur_n; i++) {
        uint8_t u = cur[i];
        if (jes_hid_key_in_list(u, st->prev_keys, st->prev_count)) continue;

        if (u == 0x39u) { /* Caps Lock toggle */
            st->caps_lock = !st->caps_lock;
            out->caps_led_changed = true;
            continue;
        }
        if (u == 0x42u) { /* F9: cycle CRT phosphor theme */
            out->theme_trigger = true;
            continue;
        }
        if (u == 0x44u) { /* F11: Hardware OSD Quick Menu */
            out->home_trigger = true;
            continue;
        }
        if (u == 0x45u || (ctrl && alt && u == 0x4Cu)) { /* F12 or Ctrl+Alt+Del: Hard Reset to BIOS */
            out->reset_trigger = true;
            continue;
        }

        uint8_t ch = jes_hid_usage_to_ascii(u, mods, st->caps_lock);
        if (ch != 0u && out->ascii_count < JES_HID_KBD_MAX_KEYS) {
            out->ascii[out->ascii_count++] = ch;
            st->repeat_usage   = u;
            st->repeat_next_ms = now_ms + JES_HID_REPEAT_DELAY_MS;
        }
    }

    /* Cancel repeat if the tracked key was released */
    if (st->repeat_usage != 0u && !jes_hid_key_in_list(st->repeat_usage, cur, cur_n)) {
        st->repeat_usage = 0u;
    }

    memcpy(st->prev_keys, cur, cur_n);
    st->prev_count = cur_n;
    out->led_mask  = st->caps_lock ? JES_HID_LED_CAPS_LOCK : 0u;
}

/* Periodic tick for typematic repeat while a key remains held without fresh HID reports */
static inline uint8_t jes_hid_kbd_poll_repeat(jes_hid_kbd_state_t *st, uint32_t now_ms) {
    if (st->repeat_usage == 0u) return 0u;
    if ((int32_t)(now_ms - st->repeat_next_ms) < 0) return 0u;
    st->repeat_next_ms = now_ms + JES_HID_REPEAT_RATE_MS;
    return jes_hid_usage_to_ascii(st->repeat_usage, st->last_mods, st->caps_lock);
}

#ifdef __cplusplus
}
#endif

#endif /* JES_HID_KBD_H */
