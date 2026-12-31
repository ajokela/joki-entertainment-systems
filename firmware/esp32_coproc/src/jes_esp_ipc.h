#ifndef JES_ESP_IPC_H
#define JES_ESP_IPC_H

#include "jes_ipc_proto.h"
#include "jes_chipset.h"
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * JES Phase 0 Rev 0.7 — ESP32 SPI2 Slave IPC Protocol Engine
 *
 * Designed so the core framing/dispatch engine (jes_esp_slave_t) is 100% portable
 * C11 and unit-tested directly against firmware/rp2350_console/src/esp32_ipc_client.c
 * on the host, while main_esp32.c binds it to ESP-IDF SPI2 DMA & FATFS microSD.
 */

typedef struct {
    bool (*scan_sd)(void *ctx, uint8_t *out_count, bool *out_sd_ok);
    bool (*get_dir_entry)(void *ctx, uint8_t idx, jes_dir_entry_t *out_entry);
    bool (*open_rom)(void *ctx, uint8_t idx, uint32_t *out_size, uint8_t *out_flags);
    uint16_t (*read_rom)(void *ctx, uint32_t offset, uint8_t *dst, uint16_t len);
    int32_t (*load_sav)(void *ctx, uint8_t rom_idx, uint16_t offset, uint8_t *dst, uint16_t len); /* 0 = no more, -1 = error */
    uint16_t (*write_sav)(void *ctx, uint8_t rom_idx, uint16_t offset, const uint8_t *src, uint16_t len);
    bool (*finish_sav)(void *ctx, uint8_t rom_idx, uint32_t size, uint32_t crc);
    bool (*write_disk)(void *ctx, uint32_t offset, const uint8_t *src, uint16_t len);
    bool (*set_bt_pair)(void *ctx, uint8_t mode, bool *out_pairing);
    void *ctx;
} jes_esp_backend_t;

typedef struct {
    jes_esp_backend_t   backend;
    jes_ipc_pad_state_t pads;
    bool                has_pending_rsp;
    uint8_t             pending_rsp[JES_IPC_HDR_LEN + JES_IPC_MAX_CHUNK + 4u];
    size_t              pending_rsp_len;
    bool                last_valid;   /* pending_rsp is still the answer to this command: */
    uint8_t             last_cmd, last_seq;
    uint32_t            last_arg;
    uint16_t            last_len;
} jes_esp_slave_t;

void   jes_esp_slave_init(jes_esp_slave_t *s, jes_esp_backend_t backend);

/* Build the next SPI TX buffer (either a pending 2-phase response or a live 1-shot POLL_PADS frame) */
size_t jes_esp_slave_prepare_tx(const jes_esp_slave_t *s, uint8_t *tx_buf, size_t tx_cap);

/* Consume a completed SPI RX frame from RP2350B and stage any 2-phase response */
void   jes_esp_slave_handle_rx(jes_esp_slave_t *s, const uint8_t *rx_buf, size_t rx_len);

/* Bluepad32 platform hooks (implemented in jes_bluepad_platform.c on ESP32) */
void    jes_bt_request_pairing(uint8_t mode); /* 0=off, 1=on, 2=forget keys */
bool    jes_bt_is_pairing(void);
void    jes_bt_get_pad_snapshot(jes_ipc_pad_state_t *out_pads);
uint8_t jes_bt_pop_kbd_bytes(uint8_t *dst, uint8_t max_len);

#ifdef __cplusplus
}
#endif

#endif /* JES_ESP_IPC_H */
