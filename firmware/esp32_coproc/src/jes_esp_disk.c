#include "jes_esp_disk.h"

#include <fcntl.h>
#include <unistd.h>

/* Not stdio: its buffer would hold a sector back, and a power cut would lose it. */
static int      g_fd = -1;
static uint32_t g_size;

void jes_disk_close(void) {
    if (g_fd >= 0) (void)close(g_fd);
    g_fd = -1;
}

bool jes_disk_is_open(void) { return g_fd >= 0; }

bool jes_disk_open(const char *path, uint32_t *size) {
    uint8_t hdr[16];
    jes_disk_close();
    g_fd = open(path, O_RDWR);
    if (g_fd < 0) return false;
    const long end = (long)lseek(g_fd, 0, SEEK_END);
    if (end < (long)sizeof(hdr) || lseek(g_fd, 0, SEEK_SET) != 0 || read(g_fd, hdr, sizeof(hdr)) != (int)sizeof(hdr) ||
        !jes_disk_header_ok(hdr, (uint32_t)end)) {
        jes_disk_close();
        return false;
    }
    g_size = *size = (uint32_t)end;
    return true;
}

int32_t jes_disk_read(uint32_t off, uint8_t *dst, uint16_t len) {
    if (g_fd < 0) return -1;
    if (off >= g_size) return 0;
    if (len > g_size - off) len = (uint16_t)(g_size - off);
    if ((long)lseek(g_fd, (off_t)off, SEEK_SET) != (long)off) return -1;
    return (read(g_fd, dst, len) == (int)len) ? (int32_t)len : -1;
}

bool jes_disk_write(uint32_t off, const uint8_t *src, uint16_t len) {
    if (g_fd < 0 || len == 0u || ((off | len) & (JES_DISK_SECTOR - 1u)) != 0u) return false;
    if (off < JES_DISK_START || off >= g_size || len > g_size - off) return false;
    if ((long)lseek(g_fd, (off_t)off, SEEK_SET) != (long)off) return false;
    return write(g_fd, src, len) == (int)len;
}
