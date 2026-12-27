#ifndef JACC_CART_BRIDGE_H
#define JACC_CART_BRIDGE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "jes_chipset.h"
#include "jes_dock_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Abstract byte-stream transport (backed by PIO-USB CDC Host on RP2350B, or in-memory pipe in tests) */
typedef struct {
    size_t (*write_bytes)(const uint8_t *data, size_t len, void *ctx);
    size_t (*read_bytes)(uint8_t *dst, size_t len, uint32_t timeout_ms, void *ctx);
    void  *ctx;
} jacc_transport_t;

typedef struct {
    jacc_transport_t txrx;
    uint8_t          seq;
    bool             dock_present;
    bool             staged;       /* The staging buffer has new data, so the program that ran from it is gone */
    jes_dock_ident_t ident;
    jes_cart_info_t  cart_info;
} jacc_cart_client_t;

void jacc_client_init(jacc_cart_client_t *c, jacc_transport_t txrx);

/*
 * Probe a plugged-in JES NES/SMS USB-C Cartridge Dock on J_ACC, power up +5V_CART safely,
 * stream the complete ROM (and battery-backed SRAM if present) into `rom_staging_buf`,
 * load it directly into `sys` via jes_load_rom_image() or jes_load_sms_rom(), and power
 * down the cartridge cleanly so the cart is safe while playing from JES PSRAM!
 */
bool jacc_load_inserted_cartridge(jacc_cart_client_t *c,
                                  jes_system_t *sys,
                                  uint8_t *rom_staging_buf,
                                  size_t rom_staging_cap);

/* Flush modified battery-backed WRAM (.sav) back to the physical cartridge in the dock */
bool jacc_sync_sram_to_cartridge(jacc_cart_client_t *c, const jes_system_t *sys);

#ifdef __cplusplus
}
#endif

#endif /* JACC_CART_BRIDGE_H */
