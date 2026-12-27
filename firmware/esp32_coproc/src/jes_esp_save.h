#ifndef JES_ESP_SAVE_H
#define JES_ESP_SAVE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Save files that survive a lost command, a full card and a power cut.
 *
 * `base` is the path without its ending. The parts of a new save go to <base>.tmp. When all of them are there and right, 12
 * bytes with size and checksum make that file complete. Only then is it copied over <base>.sav, and removed after that.
 * So at every moment one of the two files is good: the old .sav while the .tmp is not complete, and the .tmp from then on. A
 * complete .tmp that is still there was interrupted, and the next access finishes the copy.
 *
 * Renaming the .tmp would be less work. But FatFs writes the new directory entry before it removes the old one, and a power
 * cut between the two leaves two files that share their data.
 *
 * Only stdio is used, so the same code runs in `make test`.
 */
#define JES_SAVE_MAX 32768u

/* Bytes of the save from `off` on. 0: no save, or its end. -1: there is one, but the card cannot read it. */
int32_t jes_save_read(const char *base, uint32_t off, uint8_t *dst, uint16_t len);

/* One part of a new save. The part at 0 comes first and starts it, the others must follow without a gap. */
bool jes_save_write(const char *base, uint32_t off, const uint8_t *src, uint16_t len);

/* All parts are written. True when the new save is on the card and reads back right. May be called twice. */
bool jes_save_finish(const char *base, uint32_t size, uint32_t crc);

#ifdef __cplusplus
}
#endif

#endif /* JES_ESP_SAVE_H */
