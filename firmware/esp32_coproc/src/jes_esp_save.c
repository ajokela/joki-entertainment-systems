#include "jes_esp_save.h"
#include "jes_ipc_proto.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define SAVE_MAGIC    0x5653454Au /* "JESV" */
#define SAVE_TRAILER  12u         /* Magic, size, CRC-32 */

/* Only the IPC task of the ESP32 uses these */
static char    g_path[176];
static uint8_t g_copy[1024];

static const char *path_of(const char *base, const char *ending) {
    int n = snprintf(g_path, sizeof(g_path), "%s%s", base, ending);
    return (n > 0 && (size_t)n < sizeof(g_path)) ? g_path : "";
}

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static long size_of(FILE *f) {
    if (fseek(f, 0, SEEK_END) != 0) return -1;
    return ftell(f);
}

/* Read `size` bytes from the start of `f`, work out their checksum and write them to `to` when it is not NULL */
static bool check_or_copy(FILE *f, uint32_t size, uint32_t want_crc, FILE *to) {
    uint32_t crc = 0u;
    if (fseek(f, 0, SEEK_SET) != 0) return false;
    for (uint32_t done = 0u; done < size;) {
        size_t n = (size - done < sizeof(g_copy)) ? size - done : sizeof(g_copy);
        if (fread(g_copy, 1, n, f) != n) return false;
        crc = jes_ipc_crc32(crc, g_copy, n);
        if (to && fwrite(g_copy, 1, n, to) != n) return false;
        done += (uint32_t)n;
    }
    return crc == want_crc;
}

/* Is <base>`ending` exactly this save? */
static bool file_is(const char *base, const char *ending, uint32_t size, uint32_t crc) {
    FILE *f = fopen(path_of(base, ending), "rb");
    if (!f) return false;
    bool ok = size_of(f) == (long)size && check_or_copy(f, size, crc, NULL);
    fclose(f);
    return ok;
}

typedef enum { TMP_NONE, TMP_COMPLETE, TMP_ERROR } tmp_state_t;

/* Is there a complete <base>.tmp? An error of the card is not the same as "no": it could hide the only good save. */
static tmp_state_t look_at_tmp(const char *base, uint32_t *size, uint32_t *crc) {
    uint8_t end[SAVE_TRAILER];
    errno = 0;
    FILE *f = fopen(path_of(base, ".tmp"), "rb");
    if (!f) return (errno == ENOENT) ? TMP_NONE : TMP_ERROR;
    tmp_state_t state = TMP_NONE;
    long n = size_of(f);
    if (n > (long)SAVE_TRAILER && n <= (long)(JES_SAVE_MAX + SAVE_TRAILER) &&
        fseek(f, n - (long)SAVE_TRAILER, SEEK_SET) == 0 && fread(end, 1, sizeof(end), f) == sizeof(end) &&
        get32(end) == SAVE_MAGIC && get32(end + 4) == (uint32_t)n - SAVE_TRAILER) {
        *size = get32(end + 4);
        *crc  = get32(end + 8);
        if (check_or_copy(f, *size, *crc, NULL)) state = TMP_COMPLETE;
    }
    if (n < 0 || ferror(f)) state = TMP_ERROR;
    fclose(f);
    return state;
}

/* Copy a complete .tmp over the .sav. The .tmp goes away only when the .sav reads back right. */
static bool copy_tmp(const char *base, uint32_t size, uint32_t crc) {
    FILE *from = fopen(path_of(base, ".tmp"), "rb");
    if (!from) return false;
    FILE *to = fopen(path_of(base, ".sav"), "wb");
    bool ok = to != NULL && check_or_copy(from, size, crc, to);
    if (to && fclose(to) != 0) ok = false;
    fclose(from);
    if (!ok || !file_is(base, ".sav", size, crc)) return false;
    (void)remove(path_of(base, ".tmp"));
    return true;
}

int32_t jes_save_read(const char *base, uint32_t off, uint8_t *dst, uint16_t len) {
    uint32_t size = 0u, crc = 0u;
    tmp_state_t tmp = look_at_tmp(base, &size, &crc);
    if (tmp == TMP_ERROR) return -1;
    /* When the copy still fails, on a full card for example, the complete .tmp is the save */
    const bool in_tmp = tmp == TMP_COMPLETE && !copy_tmp(base, size, crc);

    errno = 0;
    FILE *f = fopen(path_of(base, in_tmp ? ".tmp" : ".sav"), "rb");
    if (!f) return (!in_tmp && errno == ENOENT) ? 0 : -1;
    long n = in_tmp ? (long)size : size_of(f);
    int32_t got = -1;
    if (n >= 0 && off >= (uint32_t)n) {
        got = 0;
    } else if (n >= 0 && fseek(f, (long)off, SEEK_SET) == 0) {
        size_t want = ((uint32_t)n - off < len) ? (uint32_t)n - off : len;
        if (fread(dst, 1, want, f) == want) got = (int32_t)want;
    }
    fclose(f);
    return got;
}

bool jes_save_write(const char *base, uint32_t off, const uint8_t *src, uint16_t len) {
    if (len == 0u || off + len > JES_SAVE_MAX) return false;
    if (off == 0u) {
        uint32_t size, crc;
        /* Do not write over a complete .tmp that could not be copied: it is the only good save */
        tmp_state_t tmp = look_at_tmp(base, &size, &crc);
        if (tmp == TMP_ERROR || (tmp == TMP_COMPLETE && !copy_tmp(base, size, crc))) return false;
    }
    FILE *f = fopen(path_of(base, ".tmp"), off == 0u ? "wb" : "r+b");
    if (!f) return false;
    /* A part may come twice, but never after a gap */
    bool ok = off == 0u || (size_of(f) >= (long)off && fseek(f, (long)off, SEEK_SET) == 0);
    ok = ok && fwrite(src, 1, len, f) == len;
    if (fclose(f) != 0) ok = false;
    return ok;
}

bool jes_save_finish(const char *base, uint32_t size, uint32_t crc) {
    if (size == 0u || size > JES_SAVE_MAX) return false;
    uint32_t have_size, have_crc;
    tmp_state_t tmp = look_at_tmp(base, &have_size, &have_crc);
    if (tmp == TMP_ERROR) return false;
    if (tmp == TMP_NONE) {
        /* The answer to the first call may have been lost: then the save is already in its place */
        if (!file_is(base, ".tmp", size, crc)) return file_is(base, ".sav", size, crc);
        uint8_t end[SAVE_TRAILER];
        put32(end, SAVE_MAGIC);
        put32(end + 4, size);
        put32(end + 8, crc);
        FILE *f = fopen(path_of(base, ".tmp"), "ab");
        if (!f) return false;
        bool ok = fwrite(end, 1, sizeof(end), f) == sizeof(end);
        if (fclose(f) != 0) ok = false;
        if (!ok || look_at_tmp(base, &have_size, &have_crc) != TMP_COMPLETE) return false;
    }
    return have_size == size && have_crc == crc && copy_tmp(base, size, crc);
}
