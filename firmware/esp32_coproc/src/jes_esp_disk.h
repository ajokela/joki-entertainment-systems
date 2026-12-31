#ifndef JES_ESP_DISK_H
#define JES_ESP_DISK_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The hard disk of Micronix: a .mnx file that stays open while it runs, and is read and written in place.
 *
 * The file never gets longer or shorter, so a write only changes its own 512 bytes on the card and nothing in the file system.
 * It is on the card when jes_disk_write() returns. The card may go away at any moment. Then everything fails until the file is
 * opened again, so nothing can get onto another card.
 */
#define JES_DISK_START  8192u /* Before that is the header with the ROMs. It is never written. */
#define JES_DISK_SECTOR 512u

/* Is this the start of a .mnx file, and is the file long enough for its disk? */
static inline bool jes_disk_header_ok(const uint8_t hdr[16], uint32_t file_size) {
    static const uint8_t k_magic[8] = { 'J', 'E', 'S', 'M', 'N', 'X', 0x1A, 0x01 };
    for (int i = 0; i < 8; i++) if (hdr[i] != k_magic[i]) return false;
    const uint64_t sectors = (uint64_t)(hdr[8] | (uint32_t)hdr[9] << 8) * hdr[10] * hdr[11];
    return sectors != 0u && JES_DISK_START + sectors * JES_DISK_SECTOR <= file_size;
}

bool    jes_disk_open(const char *path, uint32_t *size); /* Closes the one before */
void    jes_disk_close(void);
bool    jes_disk_is_open(void);
int32_t jes_disk_read(uint32_t off, uint8_t *dst, uint16_t len);        /* Bytes, 0 at the end, -1 = error */
bool    jes_disk_write(uint32_t off, const uint8_t *src, uint16_t len); /* Whole sectors only */

#ifdef __cplusplus
}
#endif

#endif /* JES_ESP_DISK_H */
