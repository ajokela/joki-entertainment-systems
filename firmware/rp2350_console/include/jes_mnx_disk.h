#ifndef JES_MNX_DISK_H
#define JES_MNX_DISK_H

#include "esp32_ipc_client.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The hard disk of Micronix on the console: a .mnx file on the microSD card, behind the ESP32.
 *
 * A read brings 2 KB, because the next sectors are usually wanted too. They stay in the PSRAM. A write goes to the card at once
 * and is done when the card has it, so switching off loses only what Micronix itself has not written yet.
 */
#define JES_MNX_CLUSTER 4u /* Sectors that are read together */

typedef struct {
    esp_ipc_client_t *ipc;
    uint8_t  *data;        /* `slots` clusters */
    uint32_t *tag;         /* Which cluster a slot holds */
    uint32_t  slots;
    uint32_t  sectors;     /* On the disk. 0: no disk. */
    uint32_t  count_hits, count_loads;
} jes_mnx_disk_t;

/* `mem` starts at an address that is a multiple of 4 */
void jes_mnx_disk_init(jes_mnx_disk_t *d, esp_ipc_client_t *ipc, void *mem, uint32_t size);

/* The ESP32 has opened a .mnx file with this many sectors. Forgets the one before. */
void jes_mnx_disk_start(jes_mnx_disk_t *d, uint32_t sectors);

/* One sector. False: it did not work. */
bool jes_mnx_disk_access(jes_mnx_disk_t *d, bool write, uint32_t sector, uint8_t *buf);

#ifdef __cplusplus
}
#endif

#endif /* JES_MNX_DISK_H */
