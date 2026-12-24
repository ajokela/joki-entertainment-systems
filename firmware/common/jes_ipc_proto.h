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
 * Bus: SPI1 (RP2350B GPIO26/27/28/29 <-> ESP32 SPI3_HOST VSPI IOMUX IO18/23/19/5), Mode 3 (CPOL=1, CPHA=1), 7.5 MHz.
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
    JES_IPC_CMD_NOP_FETCH     = 0x00, /* fetch pending 2-phase response without issuing a new cmd */
    JES_IPC_CMD_POLL_PADS     = 0x01, /* -> jes_ipc_pad_state_t (1-shot pre-armed) */
    JES_IPC_CMD_SCAN_SD       = 0x02, /* rescan /roms/ -> [count:u8, sd_ok:u8] */
    JES_IPC_CMD_GET_DIR_ENTRY = 0x03, /* arg=index -> 64-byte jes_dir_entry_t */
    JES_IPC_CMD_OPEN_ROM      = 0x04, /* arg=index -> [file_size:u32, flags:u8] */
    JES_IPC_CMD_READ_ROM      = 0x05, /* arg=offset, len=chunk -> bytes */
    JES_IPC_CMD_LOAD_SAV      = 0x06, /* arg=(rom_idx<<16)|off, len=chunk -> bytes */
    JES_IPC_CMD_WRITE_SAV     = 0x07, /* arg=(rom_idx<<16)|off, payload=bytes -> [written:u16] */
    JES_IPC_CMD_BT_PAIR       = 0x08, /* arg=1 enable / 0 disable / 2 forget keys -> [pairing:u8] */
} jes_ipc_cmd_t;

#define JES_IPC_STAT_OK          0x00u
#define JES_IPC_STAT_NO_SD       0x01u
#define JES_IPC_STAT_NOT_FOUND   0x02u
#define JES_IPC_STAT_BAD_CRC     0x03u
#define JES_IPC_STAT_IO_ERR      0x04u
#define JES_IPC_STAT_BUSY        0x05u

/* System flags reported in jes_ipc_pad_state_t.sys_flags */
#define JES_IPC_SYS_SD_PRESENT   (1u << 0)
#define JES_IPC_SYS_BT_PAIRING   (1u << 1)
#define JES_IPC_SYS_HOME_COMBO   (1u << 2) /* Controller Home/Guide or F11 -> Quick Menu */
#define JES_IPC_SYS_RESET_COMBO  (1u << 3) /* Select+Start 0.75s or F12 -> Hardware Reset */
#define JES_IPC_SYS_KBD_PRESENT  (1u << 4) /* >= 1 Bluetooth HID keyboard paired */
#define JES_IPC_SYS_THEME_COMBO  (1u << 5) /* F9 -> Cycle Z80 SBC CRT phosphor theme */

#define JES_IPC_KBD_MAX_BYTES    8u

typedef struct __attribute__((packed)) {
    uint16_t pad_buttons[4];              /*  0..7 : JES_BTN_* bitmasks for 4 BT controllers */
    uint8_t  bt_connected;                /*  8    : Count of active Bluepad32 gamepads (0..4) */
    uint8_t  sys_flags;                   /*  9    : JES_IPC_SYS_* */
    uint8_t  rom_count;                   /* 10    : Cached ROM count in /roms/ */
    uint8_t  kbd_seq;                     /* 11    : Increments only when new kbd_bytes[] staged */
    uint8_t  kbd_mods;                    /* 12    : Active Bluetooth keyboard HID modifiers */
    uint8_t  kbd_count;                   /* 13    : Valid bytes in kbd_bytes[0..7] (0..8) */
    uint8_t  kbd_bytes[JES_IPC_KBD_MAX_BYTES]; /* 14..21: Queued ASCII / control bytes */
} jes_ipc_pad_state_t;                    /* Exact 22 bytes (+10 hdr/CRC = 32B POLL_PADS frame) */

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
