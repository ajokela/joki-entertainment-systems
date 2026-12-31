#ifndef ESP32_IPC_CLIENT_H
#define ESP32_IPC_CLIENT_H

#include "jes_ipc_proto.h"
#include "jes_chipset.h"
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Portable RP2350B SPI1 Master Client for U3 (ESP32-WROOM-32E Slave)
 *
 * Transport-abstracted so the exact same code runs on RP2350B SPI1 (protected
 * by a mutex_t) and inside host C unit tests against a simulated ESP32 SPI slave.
 */

typedef struct {
    void (*spi_xfer)(const uint8_t *tx, uint8_t *rx, size_t len, void *ctx);
    void (*delay_us)(uint32_t us, void *ctx);
    void *ctx;
} esp_ipc_transport_t;

typedef struct {
    esp_ipc_transport_t io;
    uint8_t             seq;
    jes_ipc_pad_state_t last_pads;
    bool                esp_online;
} esp_ipc_client_t;

void esp_ipc_init(esp_ipc_client_t *c, esp_ipc_transport_t io);

/* Fast 1-transaction CRC-16 poll of live Bluetooth controller state */
bool esp_ipc_poll_pads(esp_ipc_client_t *c, jes_ipc_pad_state_t *out_pads);

/* Scan /sdcard/roms and populate sys->rom_dir[0..bios_rom_count-1]. False when there is no card or the list is not complete. */
bool esp_ipc_scan_and_load_dir(esp_ipc_client_t *c, jes_system_t *sys);

/* Stream ROM `rom_idx` from ESP32 microSD into `stage_buf`, load into `sys`. Of a .mnx file only the header is loaded. It stays
 * open on the ESP32 as the disk of Micronix. */
bool esp_ipc_load_rom(esp_ipc_client_t *c,
                      jes_system_t *sys,
                      uint8_t rom_idx,
                      uint8_t *stage_buf,
                      size_t stage_cap);

/* Parts of the open .mnx file. False: it did not work, and after a write nobody knows what is there now. */
bool esp_ipc_read_disk(esp_ipc_client_t *c, uint32_t offset, uint8_t *dst, uint16_t len);
bool esp_ipc_write_disk(esp_ipc_client_t *c, uint32_t offset, const uint8_t *src, uint16_t len);

/* Load/save 8 KB / 16 KB / 32 KB battery-backed WRAM (.sav) for `rom_idx`.
 * NONE and FAILED are not the same: after FAILED there may be a good save on the card, so the game must not write over it. */
typedef enum { ESP_IPC_SAV_NONE, ESP_IPC_SAV_LOADED, ESP_IPC_SAV_FAILED } esp_ipc_sav_t;
esp_ipc_sav_t esp_ipc_load_sav(esp_ipc_client_t *c, uint8_t rom_idx, uint8_t *wram_dst, size_t max_bytes);

/* Is `game` still number *rom_idx in the list of the ESP32? When the card was out, look for it and correct *rom_idx. */
bool esp_ipc_find_rom(esp_ipc_client_t *c, const jes_dir_entry_t *game, uint8_t *rom_idx);

/* True only when the whole save is on the card and was read back right. Otherwise the old one is still there. */
bool esp_ipc_write_sav(esp_ipc_client_t *c, uint8_t rom_idx, const uint8_t *wram_src, size_t sav_bytes);

/* Control ESP32 Bluepad32 pairing inquiry (mode: 0=off, 1=on, 2=forget keys) */
bool esp_ipc_set_bt_pair(esp_ipc_client_t *c, uint8_t mode, bool *out_pairing);

#ifdef __cplusplus
}
#endif

#endif /* ESP32_IPC_CLIENT_H */
