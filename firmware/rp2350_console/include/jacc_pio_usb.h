#ifndef JACC_PIO_USB_H
#define JACC_PIO_USB_H

#include "jacc_cart_bridge.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * JES Phase 0 Rev 0.5 — J_ACC Dedicated USB-C Host Bus (PIO-USB on GPIO20/21)
 *
 * Uses PIO1 + TinyUSB Host (RHPort 1) to support:
 *   1. JES NES (72-pin) & SMS (50-pin) Modular Cartridge Reader Docks (CDC ACM)
 *   2. Wired USB-C HID gamepads (fallback / additional players merged into pad_buttons[])
 */

void     jacc_pio_usb_init(void);
void     jacc_pio_usb_task(void);

bool     jacc_pio_usb_dock_connected(void);
uint16_t jacc_pio_usb_hid_buttons(void);

/* Wired USB-C HID Keyboard on J_ACC (shared USB HID->ASCII queue) */
bool     jacc_pio_usb_kbd_connected(void);
uint8_t  jacc_pio_usb_kbd_mods(void);
bool     jacc_pio_usb_pop_key(uint8_t *out_ch);
void     jacc_pio_usb_take_hotkeys(bool *out_home, bool *out_reset, bool *out_theme);

/* Build a jacc_transport_t backed by the connected TinyUSB CDC Cartridge Dock */
jacc_transport_t jacc_pio_usb_cdc_transport(void);

#ifdef __cplusplus
}
#endif

#endif /* JACC_PIO_USB_H */
