#ifndef JES_OSD_H
#define JES_OSD_H

#include "jes_chipset.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * JES Phase 0 — Shared Portable Hardware Quick-Menu OSD
 *
 * Used identically by both:
 *   - Desktop SDL2 Simulator (sim/jes_sim_sdl.c)
 *   - RP2350B Console Hardware (firmware/rp2350_console/src/main_console.c)
 */

#define JES_OSD_MAX_ITEMS 7

typedef enum {
    JES_OSD_ACT_NONE = 0,
    JES_OSD_ACT_RESUME,
    JES_OSD_ACT_RETURN_OR_RESCAN,
    JES_OSD_ACT_LOAD_CART,
    JES_OSD_ACT_SOFT_RESET,
    JES_OSD_ACT_SAVE_WRAM,
    JES_OSD_ACT_TOGGLE_ASPECT,
    JES_OSD_ACT_BT_PAIR_OR_QUIT,
} jes_osd_action_t;

typedef struct {
    bool    open;
    int     cursor;
    bool    wide_4_3;
    bool    is_hardware;    /* false = SDL simulator, true = RP2350B hardware */
    bool    dock_present;   /* true if NES/SMS Cart Dock detected on J_ACC */
    bool    bt_pairing;     /* true if ESP32 BT pairing inquiry is active */
    uint8_t bt_connected;   /* Number of paired BT controllers (0..4) */
    int     active_rom_idx; /* -1 when running Boot BIOS */
    uint16_t prev_buttons;  /* Edge detector for gamepad OSD navigation */
    const char *status;     /* Hardware only: self-test result, up to 37 characters (NULL = none) */
    const char *notice;     /* Hardware only: a problem that the player has to know about, up to 37 characters (NULL = none) */
    bool     save_failed;   /* Hardware only: the game could not be saved, so leaving it now loses what is new */
    uint32_t frame_us;      /* Hardware only: time that one game frame takes, in microseconds (0 = not known) */
    uint32_t cpu_percent;   /* Hardware only: share of the processor cycles that fit into it */
} jes_osd_state_t;

void jes_osd_init(jes_osd_state_t *osd, bool is_hardware);
int  jes_osd_item_count(const jes_osd_state_t *osd);

/* Handle one frame of gamepad navigation (JES_BTN_* bitmask); returns action if triggered */
jes_osd_action_t jes_osd_handle_buttons(jes_osd_state_t *osd, uint16_t buttons);

/* Map cursor index to action (also usable from keyboard handlers in SDL2 sim) */
jes_osd_action_t jes_osd_select_current(const jes_osd_state_t *osd);

/* Draw full-screen clean Hardware System Menu into 256x240 ARGB8888 or RGB565 buffer */
void jes_osd_render_argb(const jes_osd_state_t *osd, const jes_system_t *sys, uint32_t *fb_256x240);
void jes_osd_render_rgb565(const jes_osd_state_t *osd, const jes_system_t *sys, uint16_t *fb_256x240);

#ifdef __cplusplus
}
#endif

#endif /* JES_OSD_H */
