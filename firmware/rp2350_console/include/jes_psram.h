#ifndef JES_PSRAM_H
#define JES_PSRAM_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * JES Phase 0 Rev 0.7 — AP Memory APS6404L-3SQR-SN (8 MB QSPI PSRAM) Driver
 * Connected to RP2350B QMI CS1n (GPIO8) -> XIP M1 window:
 *   0x11000000..0x117FFFFF (cached XIP)
 *   0x15000000..0x157FFFFF (uncached XIP)
 *
 * JES 8 MB PSRAM Arena Map:
 *   0x11000000 (2.0 MB): PRG-ROM arena
 *   0x11200000 (0.5 MB): CHR-ROM / CHR-RAM arena
 *   0x11280000 (3.0 MB): ROM streaming staging buffer (microSD / J_ACC Cart Dock)
 *   0x11580000 (1.25 MB): Memory of the Micronix computer and its network card
 *   0x116C0000 (1.25 MB): Sectors of its disk that were read already
 */

#define JES_PSRAM_CACHED_BASE   0x11000000u
#define JES_PSRAM_UNCACHED_BASE 0x15000000u
#define JES_PSRAM_SIZE          (8u * 1024u * 1024u)

#define JES_PSRAM_PRG_ADDR      (JES_PSRAM_CACHED_BASE + 0x000000u)
#define JES_PSRAM_CHR_ADDR      (JES_PSRAM_CACHED_BASE + 0x200000u)
#define JES_PSRAM_STAGE_ADDR    (JES_PSRAM_CACHED_BASE + 0x280000u)
#define JES_PSRAM_STAGE_SIZE    (3u * 1024u * 1024u)
#define JES_PSRAM_MNX_ADDR      (JES_PSRAM_CACHED_BASE + 0x580000u)
#define JES_PSRAM_DISK_ADDR     (JES_PSRAM_CACHED_BASE + 0x6C0000u)
#define JES_PSRAM_DISK_SIZE     (JES_PSRAM_SIZE - 0x6C0000u)

typedef struct {
    bool    present;
    bool    memtest_ok;
    uint8_t mfid;        /* Expected 0x0D (AP Memory) */
    uint8_t kgd;         /* Expected 0x5D (Known Good Die) */
    uint32_t size_bytes; /* 8 MB when detected */
} jes_psram_info_t;

/* Initialize GPIO8 as XIP_CS1, probe APS6404L ID, enter QPI mode, configure QMI M1 */
bool jes_psram_init(uint32_t clk_sys_hz, jes_psram_info_t *out_info);

/* Non-destructive walking-pattern memory test across the 8 MB uncached window */
bool jes_psram_selftest(void);

#ifdef __cplusplus
}
#endif

#endif /* JES_PSRAM_H */
