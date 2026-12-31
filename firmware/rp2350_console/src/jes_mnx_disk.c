#include "jes_mnx_disk.h"
#include "jes_micronix.h"
#include <string.h>

#define EMPTY 0xFFFFFFFFu

void jes_mnx_disk_init(jes_mnx_disk_t *d, esp_ipc_client_t *ipc, void *mem, uint32_t size) {
    memset(d, 0, sizeof(*d));
    d->ipc   = ipc;
    d->slots = size / (JES_MNX_CLUSTER * JES_MNX_SECTOR + sizeof(d->tag[0]));
    d->data  = mem;
    d->tag   = (uint32_t *)(void *)(d->data + d->slots * JES_MNX_CLUSTER * JES_MNX_SECTOR);
}

void jes_mnx_disk_start(jes_mnx_disk_t *d, uint32_t sectors) {
    d->sectors    = sectors;
    d->count_hits = d->count_loads = 0u;
    for (uint32_t i = 0; i < d->slots; i++) d->tag[i] = EMPTY;
}

bool jes_mnx_disk_access(jes_mnx_disk_t *d, bool write, uint32_t sector, uint8_t *buf) {
    if (sector >= d->sectors) return false;
    const uint32_t cluster = sector / JES_MNX_CLUSTER, slot = cluster % d->slots;
    uint8_t *const all = d->data + slot * JES_MNX_CLUSTER * JES_MNX_SECTOR;
    uint8_t *const one = all + sector % JES_MNX_CLUSTER * JES_MNX_SECTOR;

    if (write) {
        const bool ok = esp_ipc_write_disk(d->ipc, JES_MNX_HEADER_SIZE + sector * JES_MNX_SECTOR, buf, JES_MNX_SECTOR);
        if (d->tag[slot] == cluster) {
            if (ok) memcpy(one, buf, JES_MNX_SECTOR);
            else    d->tag[slot] = EMPTY; /* Nobody knows what is on the card now */
        }
        return ok;
    }
    if (d->tag[slot] == cluster) {
        d->count_hits++;
    } else {
        const uint32_t first = cluster * JES_MNX_CLUSTER;
        const uint32_t n     = (d->sectors - first < JES_MNX_CLUSTER) ? d->sectors - first : JES_MNX_CLUSTER;
        d->tag[slot] = EMPTY;
        if (!esp_ipc_read_disk(d->ipc, JES_MNX_HEADER_SIZE + first * JES_MNX_SECTOR, all, (uint16_t)(n * JES_MNX_SECTOR))) return false;
        d->tag[slot] = cluster;
        d->count_loads++;
    }
    memcpy(buf, one, JES_MNX_SECTOR);
    return true;
}
