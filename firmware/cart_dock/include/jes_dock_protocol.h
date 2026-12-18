#ifndef JES_DOCK_PROTOCOL_H
#define JES_DOCK_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * JES USB-C Cartridge Bridge Protocol (v1.0)
 * Shared by:
 *   - JES NES 72-Pin USB-C Dock (RP2350B)
 *   - JES SMS 50-Pin USB-C Dock (RP2350B)
 *   - JES Phase 0 Console J_ACC PIO-USB Host (RP2350B)
 *   - tools/jes_cart_tool.py (macOS / Linux / Windows CDC host utility)
 *
 * Frame layout (little-endian):
 *   [0..3]   Magic: 'J','E','C','D' (0x4A, 0x45, 0x43, 0x44)
 *   [4]      Opcode (request) or Status (response: 0x80 | req_opcode, or 0xFF error)
 *   [5]      Sequence number (echoed by dock)
 *   [6..7]   Payload length N (0..4096 bytes)
 *   [8..8+N-1] Payload bytes
 *   [8+N..9+N] CRC-16/CCITT-FALSE over bytes [4 .. 8+N-1]
 */

#define JES_DOCK_MAGIC0         0x4Au /* 'J' */
#define JES_DOCK_MAGIC1         0x45u /* 'E' */
#define JES_DOCK_MAGIC2         0x43u /* 'C' */
#define JES_DOCK_MAGIC3         0x44u /* 'D' */
#define JES_DOCK_HEADER_LEN     8u
#define JES_DOCK_CRC_LEN        2u
#define JES_DOCK_MAX_PAYLOAD    4096u
#define JES_DOCK_PROTO_VER      0x0100u

/* USB VID/PID (Open-Hardware Prototype PIDs; matches TinyUSB descriptors) */
#define JES_DOCK_USB_VID        0x1209u /* pid.codes open-hardware VID */
#define JES_DOCK_USB_PID_NES    0x4A4Eu /* "JN" — JES NES 72-Pin Dock */
#define JES_DOCK_USB_PID_SMS    0x4A53u /* "JS" — JES SMS 50-Pin Dock */

typedef enum {
    JES_DOCK_TYPE_UNKNOWN   = 0,
    JES_DOCK_TYPE_NES_72PIN = 1,
    JES_DOCK_TYPE_SMS_50PIN = 2,
} jes_dock_type_t;

typedef enum {
    JES_DOCK_CMD_IDENTIFY   = 0x01, /* -> jes_dock_ident_t */
    JES_DOCK_CMD_POWER      = 0x02, /* req: [enable:1] -> [powered:1, fault:1] */
    JES_DOCK_CMD_PROBE_CART = 0x03, /* -> jes_cart_info_t */
    JES_DOCK_CMD_READ_PRG   = 0x04, /* req: [offset:u32, len:u16, mapper:u8, flags:u8] -> bytes */
    JES_DOCK_CMD_READ_CHR   = 0x05, /* req: [offset:u32, len:u16, mapper:u8, flags:u8] -> bytes */
    JES_DOCK_CMD_READ_SRAM  = 0x06, /* req: [offset:u32, len:u16, mapper:u8, flags:u8] -> bytes */
    JES_DOCK_CMD_WRITE_SRAM = 0x07, /* req: [offset:u32, len:u16, mapper:u8, flags:u8, data...] -> [written:u16] */
    JES_DOCK_CMD_RAW_BUS    = 0x08, /* req: [bus:u8, rw:u8, addr:u16, val:u8] -> [val:u8, status:u8] */
} jes_dock_cmd_t;

typedef enum {
    JES_DOCK_OK             = 0x00,
    JES_DOCK_ERR_BAD_CRC    = 0x01,
    JES_DOCK_ERR_BAD_CMD    = 0x02,
    JES_DOCK_ERR_BAD_ARG    = 0x03,
    JES_DOCK_ERR_NO_POWER   = 0x04,
    JES_DOCK_ERR_OVERCURRENT = 0x05,
    JES_DOCK_ERR_NO_CART    = 0x06,
    JES_DOCK_ERR_UNSUPPORTED = 0x07,
} jes_dock_err_t;

/* Dock capability/status flags */
#define JES_DOCK_FLAG_POWERED     (1u << 0)
#define JES_DOCK_FLAG_FAULT       (1u << 1)
#define JES_DOCK_FLAG_CART_SENSE  (1u << 2)
#define JES_DOCK_FLAG_BTN_PRESSED (1u << 3)

/* Cart info flags */
#define JES_CART_FLAG_HAS_SRAM    (1u << 0)
#define JES_CART_FLAG_CHR_RAM     (1u << 1)
#define JES_CART_FLAG_FOUR_SCREEN (1u << 2)
#define JES_CART_FLAG_VERT_MIRROR (1u << 3)
#define JES_CART_FLAG_TMR_SEGA    (1u << 4)
#define JES_CART_FLAG_CODEMASTERS (1u << 5)

typedef struct __attribute__((packed)) {
    uint8_t  dock_type;     /* jes_dock_type_t */
    uint8_t  hw_rev;        /* 0x01 = Rev 0.1 */
    uint16_t proto_ver;     /* 0x0100 */
    uint8_t  flags;         /* JES_DOCK_FLAG_* */
    uint8_t  reserved[3];
    char     name[24];      /* e.g. "JES NES 72-PIN DOCK" */
} jes_dock_ident_t;

typedef struct __attribute__((packed)) {
    uint8_t  dock_type;     /* 1 = NES, 2 = SMS */
    uint8_t  mapper_id;     /* NES iNES mapper (0,1,2,3,4,7) or SMS mapper (0=Sega,1=Codemasters) */
    uint8_t  flags;         /* JES_CART_FLAG_* */
    uint8_t  sms_region;    /* SMS header region nibble (4=Export, 3=Japan, etc.) */
    uint32_t prg_size;      /* PRG ROM bytes (NES) or total ROM bytes (SMS) */
    uint32_t chr_size;      /* CHR ROM bytes (NES; 0 if CHR-RAM or SMS) */
    uint32_t sram_size;     /* Battery SRAM bytes (0, 8192, 16384, 32768) */
    uint32_t header_crc32;  /* Quick CRC-32 fingerprint of first 16 KB for save matching */
    uint8_t  ines_header[16]; /* Ready-to-prepend 16-byte iNES header (NES) or TMR SEGA header (SMS) */
} jes_cart_info_t;

typedef struct __attribute__((packed)) {
    uint32_t offset;
    uint16_t length;
    uint8_t  mapper_id;
    uint8_t  flags;
} jes_cart_rw_req_t;

/* CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF) */
static inline uint16_t jes_dock_crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

/* Standard IEEE 802.3 CRC-32 for cartridge fingerprinting */
static inline uint32_t jes_dock_crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return ~crc;
}

#ifdef __cplusplus
}
#endif

#endif /* JES_DOCK_PROTOCOL_H */
