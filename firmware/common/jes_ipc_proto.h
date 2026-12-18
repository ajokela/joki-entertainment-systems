#ifndef JES_IPC_PROTO_H
#define JES_IPC_PROTO_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * JES Phase 0 Inter-Processor SPI Protocol (RP2350B Master <-> ESP32-WROOM-32E Slave)
 * Bus: SPI1 (RP2350B GPIO26/27/28/29 <-> ESP32 IO18/23/19/5), Mode 0, up to 16 MHz.
 *
 * Transaction format (fixed-header SPI frame with CRC-16/CCITT-FALSE):
 *   Request  (RP2350B -> ESP32): [magic0=0x4A, magic1=0x53, cmd, seq, arg0..3 (u32), len (u16), payload..., crc16]
 *   Response (ESP32 -> RP2350B): [magic0=0x4A, magic1=0x53, 0x80|cmd, seq, status, rsv, len (u16), payload..., crc16]
 */

#define JES_IPC_MAGIC0       0x4Au /* 'J' */
#define JES_IPC_MAGIC1       0x53u /* 'S' */
#define JES_IPC_HDR_LEN      10u
#define JES_IPC_MAX_CHUNK    4096u

typedef enum {
    JES_IPC_CMD_POLL_PADS     = 0x01, /* -> jes_ipc_pad_state_t */
    JES_IPC_CMD_SCAN_SD       = 0x02, /* rescan /roms/ -> [count:u8, sd_ok:u8] */
    JES_IPC_CMD_GET_DIR_ENTRY = 0x03, /* arg=index -> 64-byte jes_dir_entry_t */
    JES_IPC_CMD_OPEN_ROM      = 0x04, /* arg=index -> [file_size:u32, flags:u8] */
    JES_IPC_CMD_READ_ROM      = 0x05, /* arg=offset, len=chunk -> bytes */
    JES_IPC_CMD_LOAD_SAV      = 0x06, /* arg=offset, len=chunk -> bytes */
    JES_IPC_CMD_WRITE_SAV     = 0x07, /* arg=offset, len=chunk + data -> [written:u16] */
    JES_IPC_CMD_BT_PAIR       = 0x08, /* arg=1 enable / 0 disable BT inquiry */
} jes_ipc_cmd_t;

#define JES_IPC_STAT_OK          0x00u
#define JES_IPC_STAT_NO_SD       0x01u
#define JES_IPC_STAT_NOT_FOUND   0x02u
#define JES_IPC_STAT_BAD_CRC     0x03u
#define JES_IPC_STAT_IO_ERR      0x04u

/* System flags reported in jes_ipc_pad_state_t.sys_flags */
#define JES_IPC_SYS_SD_PRESENT   (1u << 0)
#define JES_IPC_SYS_BT_PAIRING   (1u << 1)
#define JES_IPC_SYS_HOME_COMBO   (1u << 2) /* Controller Home/Guide pressed -> Quick Menu */
#define JES_IPC_SYS_RESET_COMBO  (1u << 3) /* Select+Start held 0.75s -> Hardware Reset */

typedef struct __attribute__((packed)) {
    uint16_t pad_buttons[4];  /* JES_BTN_* bitmasks for 4 wireless BT controllers */
    uint8_t  bt_connected;    /* Count of active Bluepad32 controllers (0..4) */
    uint8_t  sys_flags;       /* JES_IPC_SYS_* */
    uint8_t  rom_count;       /* Cached ROM count in /roms/ */
    uint8_t  reserved;
} jes_ipc_pad_state_t;

static inline uint16_t jes_ipc_crc16(const uint8_t *buf, size_t len) {
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)buf[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

#ifdef __cplusplus
}
#endif

#endif /* JES_IPC_PROTO_H */
