/*
 * Saved games on the microSD card: no save may ever get lost without the player being told.
 *
 * The real code of both chips runs here: esp32_ipc_client.c, jes_esp_ipc.c and jes_esp_save.c. Between the first two is a wire
 * with a clock. It loses what comes before the ESP32 is ready, and damages some of the rest. Under the third is a small file
 * system that behaves like FAT: the size of a file is written when it is closed, and the power can go away at any step.
 *
 * And the hard disk of Micronix, on the same wire: jes_mnx_disk.c and jes_esp_disk.c. A sector is right or the read fails.
 */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "esp32_ipc_client.h"
#include "jes_esp_ipc.h"
#include "jes_micronix.h"
#include "jes_mnx_disk.h"
#include "jes_term80.h"

static uint32_t g_rnd = 1u;
static uint32_t rnd(void) {
    g_rnd ^= g_rnd << 13;
    g_rnd ^= g_rnd >> 17;
    g_rnd ^= g_rnd << 5;
    return g_rnd;
}
static bool chance(uint32_t per_mille) { return rnd() % 1000u < per_mille; }

/* ---------------------------------------------------------------------------------------------------------------------------
 * The card
 * ------------------------------------------------------------------------------------------------------------------------- */
#define FILES     8
#define FILE_CAP  40000
typedef struct { char name[64]; bool used; long size; uint8_t data[FILE_CAP]; } card_file_t;
typedef struct { card_file_t f[FILES]; long space; } card_t;
typedef struct { bool open, wr; card_file_t *f; long pos, size; int err; } handle_t;

static card_t   g_cards[2];
static card_t  *g_card = &g_cards[0];
static bool     g_card_in = true;
static bool     g_card_up = true;                         /* It was started since it came in. Before that it does not answer. */
static handle_t g_handles[4];
static long     g_steps, g_cut_at = -1, g_error_at = -1; /* One step = one change on the card */
static uint32_t g_error_rate;                             /* Per mille of the calls that fail */
static uint32_t g_rot_rate;                               /* Per mille of the sectors that are stored wrong without an error */
static jmp_buf  g_power_cut;

static bool io_error(void) { return !g_card_in || !g_card_up || (g_error_rate != 0u && chance(g_error_rate)); }

/* False: this step fails. When the power is cut here, it does not return. */
static bool step(void) {
    long n = g_steps++;
    if (n == g_cut_at) longjmp(g_power_cut, 1);
    return n != g_error_at && !io_error();
}

static card_file_t *find(const char *name) {
    for (int i = 0; i < FILES; i++) if (g_card->f[i].used && strcmp(g_card->f[i].name, name) == 0) return &g_card->f[i];
    return NULL;
}

static long used_space(void) {
    long n = 0;
    for (int i = 0; i < FILES; i++) if (g_card->f[i].used) n += g_card->f[i].size;
    for (int i = 0; i < 4; i++) if (g_handles[i].open && g_handles[i].size > g_handles[i].f->size) n += g_handles[i].size - g_handles[i].f->size;
    return n;
}

static handle_t *fs_open(const char *name, const char *mode) {
    const bool wr = mode[0] != 'r' || strchr(mode, '+') != NULL;
    if (io_error()) { errno = EIO; return NULL; }
    card_file_t *f = find(name);
    if (!f && mode[0] == 'r') { errno = ENOENT; return NULL; }
    if (!f || mode[0] == 'w') {
        if (!step()) { errno = EIO; return NULL; }
        for (int i = 0; !f && i < FILES; i++) if (!g_card->f[i].used) f = &g_card->f[i];
        assert(f);
        snprintf(f->name, sizeof(f->name), "%s", name);
        f->used = true;
        f->size = 0;
    }
    for (int i = 0; i < 4; i++) {
        if (g_handles[i].open) { assert(g_handles[i].f != f); continue; }
        g_handles[i] = (handle_t){ true, wr, f, (mode[0] == 'a') ? f->size : 0, f->size, 0 };
        return &g_handles[i];
    }
    assert(!"a file was left open");
    return NULL;
}

static size_t fs_read(void *dst, size_t one, size_t n, handle_t *h) {
    assert(h->open && one == 1u);
    if (io_error()) { h->err = 1; return n / 2u; }
    if (h->pos >= h->size) return 0u;
    if ((long)n > h->size - h->pos) n = (size_t)(h->size - h->pos);
    memcpy(dst, h->f->data + h->pos, n);
    h->pos += (long)n;
    return n;
}

static size_t fs_write(const void *src, size_t one, size_t n, handle_t *h) {
    assert(h->open && h->wr && one == 1u && h->pos + (long)n <= FILE_CAP);
    /* In sectors: a power cut or a full card leaves a part of it */
    for (size_t done = 0u; done < n;) {
        size_t k = (n - done < 512u) ? n - done : 512u;
        if (!step()) { h->err = 1; return done; }
        if (h->pos + (long)k > h->size && used_space() + (h->pos + (long)k - h->size) > g_card->space) { h->err = 1; return done; }
        memcpy(h->f->data + h->pos, (const uint8_t *)src + done, k);
        if (g_rot_rate != 0u && chance(g_rot_rate)) h->f->data[h->pos + (long)(rnd() % k)] ^= 0x10u;
        h->pos += (long)k;
        if (h->pos > h->size) h->size = h->pos;
        done += k;
    }
    return n;
}

static int fs_seek(handle_t *h, long off, int from) {
    assert(h->open);
    h->pos = (from == SEEK_END) ? h->size + off : off;
    assert(h->pos >= 0 && h->pos <= h->size);
    return 0;
}
static long fs_tell(handle_t *h) { return h->pos; }
static int fs_error(handle_t *h) { return h->err; }

static int fs_close(handle_t *h) {
    assert(h->open);
    bool ok = !h->wr || step();
    h->open = false;
    if (h->wr && ok) h->f->size = h->size; /* FAT: only now is the new size in the directory */
    return ok ? 0 : EOF;
}

static int fs_remove(const char *name) {
    card_file_t *f = find(name);
    if (!f || !step()) return -1;
    f->used = false;
    return 0;
}

/* jes_esp_save.c on this card */
#define FILE      handle_t
#define fopen     fs_open
#define fread     fs_read
#define fwrite    fs_write
#define fseek     fs_seek
#define ftell     fs_tell
#define ferror    fs_error
#define fclose    fs_close
#define remove    fs_remove
#include "../../esp32_coproc/src/jes_esp_save.c"
#undef FILE
#undef fopen
#undef fread
#undef fwrite
#undef fseek
#undef ftell
#undef ferror
#undef fclose
#undef remove

/* A .mnx file on this card, and jes_esp_disk.c on it. One handle is enough: only one disk can be open. */
#define DISK_CYLINDERS 21u
#define DISK_HEADS     4u
#define DISK_PER_TRACK 17u
#define DISK_SECTORS   (DISK_CYLINDERS * DISK_HEADS * DISK_PER_TRACK)
#define DISK_FILE      (JES_MNX_HEADER_SIZE + DISK_SECTORS * JES_MNX_SECTOR + 100u) /* Not all of it belongs to the disk */
static uint8_t g_disk[DISK_FILE], g_disk_header[JES_MNX_HEADER_SIZE + 16u];
static long    g_disk_pos = -1; /* -1: not open */
static bool    g_disk_dead;     /* The card was out since it was opened */

static int disk_fd_open(const char *path, int flags) {
    assert(flags == O_RDWR && strcmp(path, "disk") == 0 && g_disk_pos < 0);
    if (io_error()) return -1;
    g_disk_pos = 0;
    g_disk_dead = false;
    return 7;
}
static int disk_fd_close(int fd) { assert(fd == 7 && g_disk_pos >= 0); g_disk_pos = -1; return 0; }
static long disk_fd_seek(int fd, long off, int from) {
    assert(fd == 7 && g_disk_pos >= 0);
    g_disk_pos = (from == SEEK_END) ? (long)DISK_FILE + off : off;
    assert(g_disk_pos >= 0 && g_disk_pos <= (long)DISK_FILE);
    return g_disk_pos;
}
static long disk_fd_read(int fd, void *dst, size_t n) {
    assert(fd == 7 && g_disk_pos >= 0);
    if (g_disk_dead || io_error()) return -1;
    if (n > DISK_FILE - (size_t)g_disk_pos) n = DISK_FILE - (size_t)g_disk_pos;
    memcpy(dst, &g_disk[g_disk_pos], n);
    g_disk_pos += (long)n;
    return (long)n;
}
static long disk_fd_write(int fd, const void *src, size_t n) {
    assert(fd == 7 && g_disk_pos >= (long)JES_MNX_HEADER_SIZE && (size_t)g_disk_pos + n <= DISK_FILE && n % 512u == 0u);
    if (g_disk_dead || io_error()) {
        if (!g_disk_dead && chance(500u)) memcpy(&g_disk[g_disk_pos], src, n); /* It is there, only the answer was bad */
        return -1;
    }
    memcpy(&g_disk[g_disk_pos], src, n);
    g_disk_pos += (long)n;
    return (long)n;
}
#define open(p, f)     disk_fd_open(p, f)
#define close(f)       disk_fd_close(f)
#define lseek(f, o, w) disk_fd_seek(f, (long)(o), w)
#define read(f, d, n)  disk_fd_read(f, d, n)
#define write(f, s, n) disk_fd_write(f, s, n)
#include "../../esp32_coproc/src/jes_esp_disk.c"
#undef open
#undef close
#undef lseek
#undef read
#undef write

static void new_card(void) {
    jes_disk_close();
    for (int i = 0; i < FILES; i++) g_cards[0].f[i].used = g_cards[1].f[i].used = false;
    memset(g_handles, 0, sizeof(g_handles));
    g_cards[0].space = g_cards[1].space = 1000000;
    g_card = &g_cards[0];
    g_card_in = g_card_up = true;
    g_steps = 0;
    g_cut_at = g_error_at = -1;
    g_error_rate = g_rot_rate = 0u;
}

static void put_file(const char *name, const uint8_t *data, long size) {
    handle_t *h = fs_open(name, "wb");
    assert(h && fs_write(data, 1u, (size_t)size, h) == (size_t)size && fs_close(h) == 0);
}

/* ---------------------------------------------------------------------------------------------------------------------------
 * 1. The files alone
 * ------------------------------------------------------------------------------------------------------------------------- */
static uint8_t g_old[32768], g_new[32768], g_got[32768];

static bool save_all(const char *base, const uint8_t *data, uint32_t size) {
    for (uint32_t off = 0u; off < size; off += 2048u) {
        if (!jes_save_write(base, off, data + off, 2048u)) return false;
    }
    return jes_save_finish(base, size, jes_ipc_crc32(0u, data, size));
}

/* Size of the save, or -1 when it cannot be read */
static int32_t load_all(const char *base) {
    uint32_t off = 0u;
    memset(g_got, 0, sizeof(g_got));
    while (off < sizeof(g_got)) {
        int32_t n = jes_save_read(base, off, g_got + off, 2048u);
        if (n < 0) return -1;
        off += (uint32_t)n;
        if (n < 2048) break;
    }
    return (int32_t)off;
}
static bool is_old(int32_t n, int32_t old_size) { return n == old_size && memcmp(g_got, g_old, (size_t)n) == 0; }
static bool is_new(int32_t n, int32_t new_size) { return n == new_size && memcmp(g_got, g_new, (size_t)n) == 0; }

static void random_saves(void) {
    for (size_t i = 0; i < sizeof(g_old); i++) { g_old[i] = (uint8_t)(rnd() >> 9); g_new[i] = (uint8_t)(rnd() >> 9); }
}

static void test_files(void) {
    static const int32_t k_sizes[4][2] = { { 0, 8192 }, { 8192, 8192 }, { 32768, 8192 }, { 8192, 32768 } }; /* old, new */
    unsigned cuts = 0u, old_left = 0u, new_there = 0u, errors = 0u;
    random_saves();
    for (int s = 0; s < 4; s++) {
        const int32_t old_size = k_sizes[s][0], new_size = k_sizes[s][1];
        long steps = 0;
        for (long cut = -1; cut < steps || cut < 0; cut++) {
            /* cut2: the power goes away again, while the next start puts the files in order */
            for (long cut2 = -1; cut2 < 100; cut2 += (cut2 < 2) ? 1 : 17) {
                new_card();
                if (old_size) put_file("g.sav", g_old, old_size);
                g_steps = 0;
                g_cut_at = cut;
                if (setjmp(g_power_cut) == 0) {
                    assert(save_all("g", g_new, (uint32_t)new_size) && cut < 0);
                    steps = g_steps;
                }
                memset(g_handles, 0, sizeof(g_handles));
                g_steps = 0;
                g_cut_at = cut2;
                if (setjmp(g_power_cut) == 0) (void)load_all("g");
                memset(g_handles, 0, sizeof(g_handles));
                g_cut_at = -1;
                int32_t n = load_all("g");
                const bool isnew = is_new(n, new_size);
                assert(isnew || is_old(n, old_size));
                assert(cut >= 0 || isnew);
                if (isnew) new_there++; else old_left++;
                cuts++;
                /* And the next save works, whatever was left there */
                assert(save_all("g", g_old, 8192u));
                n = load_all("g");
                assert(is_old(n, 8192));
            }
        }
        /* The same with an error of the card instead of a power cut. "Saved" must be true, and "no save" as well. */
        for (long at = 0; at < steps; at++) {
            new_card();
            if (old_size) put_file("g.sav", g_old, old_size);
            g_steps = 0;
            g_error_at = at;
            const bool saved = save_all("g", g_new, (uint32_t)new_size);
            int32_t n = load_all("g");
            assert(is_new(n, new_size) || (!saved && is_old(n, old_size)));
            errors++;
        }
        for (int i = 0; i < 1000; i++) {
            new_card();
            if (old_size) put_file("g.sav", g_old, old_size);
            g_error_rate = 1u + rnd() % 30u;
            const bool saved = save_all("g", g_new, (uint32_t)new_size);
            int32_t n = load_all("g");
            assert(n == -1 || is_new(n, new_size) || is_old(n, old_size));
            g_error_rate = 0u;
            n = load_all("g");
            assert(is_new(n, new_size) || (!saved && is_old(n, old_size)));
            errors++;
        }
    }
    /* A card that stores something wrong and does not notice: the save is read back before anyone calls it saved */
    unsigned rot = 0u;
    for (int i = 0; i < 400; i++) {
        new_card();
        put_file("g.sav", g_old, 8192);
        g_rot_rate = 1u + rnd() % 60u;
        const bool saved = save_all("g", g_new, 8192u);
        g_rot_rate = 0u;
        int32_t n = load_all("g");
        assert(is_new(n, 8192) || (!saved && is_old(n, 8192)));
        if (!saved) rot++;
    }
    assert(rot > 50u && rot < 350u);
    /* A card with too little space keeps the old save, and says so */
    for (long space = 8192; space < 60000; space += 700) {
        new_card();
        put_file("g.sav", g_old, 8192);
        g_card->space = space;
        const bool saved = save_all("g", g_new, 32768u);
        int32_t n = load_all("g");
        assert(is_new(n, 32768) || (!saved && is_old(n, 8192)));
    }
    /* A part after a gap, or a wrong checksum, never becomes a save. Finishing twice is fine. */
    new_card();
    put_file("g.sav", g_old, 8192);
    assert(jes_save_write("g", 0u, g_new, 2048u) && !jes_save_write("g", 4096u, g_new + 4096, 2048u));
    assert(!jes_save_finish("g", 8192u, jes_ipc_crc32(0u, g_new, 8192u)) && !jes_save_write("g", 32000u, g_new, 2048u));
    for (uint32_t off = 0u; off < 8192u; off += 2048u) assert(jes_save_write("g", off, g_new + off, 2048u));
    assert(!jes_save_finish("g", 8192u, 1u + jes_ipc_crc32(0u, g_new, 8192u)));
    assert(is_old(load_all("g"), 8192));
    assert(save_all("g", g_new, 8192u) && jes_save_finish("g", 8192u, jes_ipc_crc32(0u, g_new, 8192u)));
    assert(is_new(load_all("g"), 8192) && !find("g.tmp"));
    assert(jes_ipc_crc32(0u, (const uint8_t *)"123456789", 9u) == 0xCBF43926u);
    printf("  [PASS] Save files: %u power cuts left the old save %u times and the new one %u times, never a broken one; "
           "%u card errors OK!\n", cuts, old_left, new_there, errors);
}

/* ---------------------------------------------------------------------------------------------------------------------------
 * 2. The whole way from the console to the card
 * ------------------------------------------------------------------------------------------------------------------------- */
static jes_esp_slave_t g_slave;
static uint8_t  g_armed_tx[4128];
static double   g_now, g_armed_at, g_work; /* us */
static double   g_arm_lo, g_arm_hi;        /* How long the ESP32 needs before it is ready again */
static uint32_t g_damage;                  /* Per mille of the frames, each way */
static uint32_t g_lost, g_frames;
static bool     g_esp_dead;
static uint8_t  g_games;                   /* Known to the ESP32. 0 after the card was out, until the next scan */
static uint32_t g_pairings;
static long     g_card_event = -1;         /* Frames until the card is taken out or put in */
static bool     g_swap;                    /* It is the other card that comes in */

static const char *title_of(uint8_t i) { /* The other card has one more game at the start of its list */
    static const char *k_t[4] = { "Aardvark", "Castle", "Dungeon", "Zoo" };
    return k_t[(g_card == &g_cards[1] ? 0 : 1) + i];
}
static bool be_scan(void *ctx, uint8_t *n, bool *ok) {
    (void)ctx;
    g_work = 30000.0;
    g_card_up = g_card_in;
    g_games = g_card_in ? (g_card == &g_cards[1] ? 4u : 3u) : 0u;
    *n = g_games;
    *ok = g_card_in;
    return true;
}
static bool be_dir(void *ctx, uint8_t i, jes_dir_entry_t *e) {
    (void)ctx;
    if (i >= g_games) return false;
    memset(e, 0, sizeof(*e));
    snprintf(e->title, sizeof(e->title), "%s", title_of(i));
    return true;
}
/* As in main_esp32.c: after an error the ESP32 asks the card whether it is still the same */
static bool checked(bool ok) {
    if (!ok && !g_card_up) { g_games = 0u; jes_disk_close(); }
    return ok;
}
static bool be_open(void *ctx, uint8_t i, uint32_t *size, uint8_t *flags) { /* Every game is the disk */
    (void)ctx;
    *flags = JES_DIR_MICRONIX;
    return i < g_games && checked(jes_disk_open("disk", size));
}
static uint16_t be_read(void *ctx, uint32_t o, uint8_t *d, uint16_t n) {
    (void)ctx;
    g_work = 1500.0;
    const int32_t got = jes_disk_read(o, d, n);
    return checked(got > 0) ? (uint16_t)got : 0u;
}
static bool be_write_disk(void *ctx, uint32_t o, const uint8_t *s, uint16_t n) {
    (void)ctx;
    g_work = chance(5u) ? 250000.0 : 2000.0;
    return checked(jes_disk_write(o, s, n));
}
static bool be_base(uint8_t i, char *base) {
    if (!g_card_in || i >= g_games) return false;
    snprintf(base, 32, "%s", title_of(i));
    return true;
}
static int32_t be_load(void *ctx, uint8_t i, uint16_t o, uint8_t *d, uint16_t n) {
    (void)ctx;
    char b[32];
    g_work = 3000.0;
    int32_t got = be_base(i, b) ? jes_save_read(b, o, d, n) : -1;
    return checked(got >= 0) ? got : -1;
}
static uint16_t be_write(void *ctx, uint8_t i, uint16_t o, const uint8_t *s, uint16_t n) {
    (void)ctx;
    char b[32];
    g_work = chance(20u) ? 400000.0 : 8000.0; /* A card takes long now and then */
    return checked(be_base(i, b) && jes_save_write(b, o, s, n)) ? n : 0u;
}
static bool be_finish(void *ctx, uint8_t i, uint32_t size, uint32_t crc) {
    (void)ctx;
    char b[32];
    g_work = 150000.0;
    return checked(be_base(i, b) && jes_save_finish(b, size, crc));
}
static bool be_pair(void *ctx, uint8_t mode, bool *p) { (void)ctx; (void)mode; *p = true; g_pairings++; return true; }

static void arm(void) {
    if (!g_card_in) { g_games = 0u; jes_disk_close(); } /* The loop of main_esp32.c looks at the switch of the slot after each frame */
    memset(g_armed_tx, 0, sizeof(g_armed_tx));
    (void)jes_esp_slave_prepare_tx(&g_slave, g_armed_tx, sizeof(g_armed_tx));
    g_armed_at = g_now + g_work + g_arm_lo + (g_arm_hi - g_arm_lo) * (double)(rnd() % 1000u) / 1000.0;
    g_work = 0.0;
}

static void wire(const uint8_t *tx, uint8_t *rx, size_t n, void *ctx) {
    static uint8_t in[4200];
    (void)ctx;
    assert(n % 4u == 0u && n <= 4128u); /* The DMA of the ESP32 */
    if (g_card_event >= 0 && g_card_event-- == 0) {
        if (!g_card_in && g_swap) g_card = (g_card == &g_cards[0]) ? &g_cards[1] : &g_cards[0];
        g_card_in = !g_card_in;
        g_card_up = false;
        g_disk_dead = true;
        g_card_event = g_card_in ? -1 : (long)(rnd() % 60u);
    }
    g_frames++;
    g_now += 10.0 + (double)(rnd() % 10u);
    const double start = g_now;
    g_now += (double)n * 8.0 / 7.2 + 2.0;
    memset(rx, 0, n);
    if (g_esp_dead) return;
    if (start < g_armed_at) { /* Too early. When it gets ready during the frame, both sides see the rest of it. */
        g_lost++;
        if (g_now <= g_armed_at) return;
        const size_t miss = (size_t)((g_armed_at - start) * 7.2 / 8.0) + 1u;
        if (miss < n) {
            memcpy(rx + miss, g_armed_tx, n - miss);
            memcpy(in, tx + miss, n - miss);
            jes_esp_slave_handle_rx(&g_slave, in, n - miss);
        }
        arm();
        return;
    }
    memcpy(rx, g_armed_tx, n);
    memcpy(in, tx, n);
    if (chance(g_damage)) rx[rnd() % n] ^= (uint8_t)(1u << (rnd() % 8u));
    if (chance(g_damage)) in[rnd() % n] ^= (uint8_t)(1u << (rnd() % 8u));
    jes_esp_slave_handle_rx(&g_slave, in, n);
    arm();
}
static void wait_us(uint32_t us, void *ctx) { (void)ctx; g_now += us; }

static esp_ipc_client_t g_client;
static void start(double arm_lo, double arm_hi, uint32_t damage) {
    jes_esp_backend_t b = { .scan_sd = be_scan, .get_dir_entry = be_dir, .open_rom = be_open, .read_rom = be_read,
                            .load_sav = be_load, .write_sav = be_write, .finish_sav = be_finish, .write_disk = be_write_disk, .set_bt_pair = be_pair, .ctx = NULL };
    new_card();
    jes_esp_slave_init(&g_slave, b);
    g_now = g_work = 0.0;
    g_arm_lo = arm_lo;
    g_arm_hi = arm_hi;
    g_damage = damage;
    g_lost = g_frames = 0u;
    g_card_event = -1;
    g_swap = g_esp_dead = false;
    uint8_t n;
    bool ok;
    (void)be_scan(NULL, &n, &ok);
    g_work = 0.0;
    arm();
    esp_ipc_init(&g_client, (esp_ipc_transport_t){ .spi_xfer = wire, .delay_us = wait_us, .ctx = NULL });
    /* As in main_console.c: core 1 asks for the pads all the time, and commands only come once the ESP32 has answered that */
    for (int i = 0; i < 1000 && !g_client.esp_online; i++) {
        (void)esp_ipc_poll_pads(&g_client, NULL);
        g_now += 4000.0;
    }
    assert(g_client.esp_online);
}

/* What is on the card, read without the wire: the save of `title` */
static int32_t on_card(card_t *card, const char *title) {
    card_t *was = g_card;
    const bool in = g_card_in, up = g_card_up;
    const uint32_t rate = g_error_rate;
    g_card = card;
    g_card_in = g_card_up = true;
    g_error_rate = 0u;
    int32_t n = load_all(title);
    g_card = was;
    g_card_in = in;
    g_card_up = up;
    g_error_rate = rate;
    return n;
}

static void test_wire(void) {
    static jes_system_t sys;
    static uint8_t prg[JES_MAX_PRG_SIZE], chr[JES_MAX_CHR_SIZE], wram[32768];
    static const struct { double lo, hi; uint32_t damage; } k_esp[5] = {
        { 1.0, 2.0, 0u }, { 40.0, 90.0, 0u }, { 100.0, 400.0, 5u }, { 200.0, 1500.0, 30u }, { 900.0, 3000.0, 60u },
    };
    uint32_t lost = 0u, frames = 0u;
    jes_init(&sys, prg, chr);
    for (int e = 0; e < 5; e++) {
        for (int i = 0; i < 40; i++) {
            const uint32_t size = (i & 1) ? 32768u : 8192u;
            start(k_esp[e].lo, k_esp[e].hi, k_esp[e].damage);
            random_saves();
            put_file("Castle.sav", g_old, 8192);
            assert(esp_ipc_scan_and_load_dir(&g_client, &sys) && sys.bios_rom_count == 3u);
            assert(strcmp(sys.rom_dir[0].title, "Castle") == 0 && strcmp(sys.rom_dir[2].title, "Zoo") == 0);
            memset(wram, 0, sizeof(wram));
            assert(esp_ipc_load_sav(&g_client, 0u, wram, 32768u) == ESP_IPC_SAV_LOADED && memcmp(wram, g_old, 8192u) == 0);
            assert(esp_ipc_load_sav(&g_client, 1u, wram, 32768u) == ESP_IPC_SAV_NONE);
            uint8_t idx = 0u;
            assert(esp_ipc_find_rom(&g_client, &sys.rom_dir[0], &idx) && idx == 0u);
            assert(esp_ipc_write_sav(&g_client, 0u, g_new, size));
            assert(is_new(on_card(g_card, "Castle"), (int32_t)size));
            assert(esp_ipc_load_sav(&g_client, 0u, wram, 32768u) == ESP_IPC_SAV_LOADED && memcmp(wram, g_new, size) == 0);
            /* A command is done once, even when only its answer gets lost */
            const uint32_t before = g_pairings;
            bool p = false;
            assert(esp_ipc_set_bt_pair(&g_client, 1u, &p) && p && g_pairings == before + 1u);
            lost += g_lost;
            frames += g_frames;
        }
    }
    printf("  [PASS] ESP32 link: %u of %u frames came too early, and no command, game or save got lost OK!\n", lost, frames);
}

static void test_card_trouble(void) {
    static jes_system_t sys;
    static uint8_t prg[JES_MAX_PRG_SIZE], chr[JES_MAX_CHR_SIZE], wram[32768];
    unsigned saved_n = 0u, failed_n = 0u, moved = 0u, loaded_n = 0u, load_failed = 0u;
    jes_init(&sys, prg, chr);
    for (int i = 0; i < 2000; i++) {
        start(40.0, 400.0, 3u);
        random_saves();
        for (int k = 0; k < 2; k++) {
            g_card = &g_cards[k];
            put_file("Castle.sav", g_old, 8192);
            put_file("Dungeon.sav", g_old, 8192);
        }
        g_card = &g_cards[0];
        assert(esp_ipc_scan_and_load_dir(&g_client, &sys));
        const jes_dir_entry_t game = sys.rom_dir[0]; /* Castle: number 0 on one card, 1 on the other */

        /* The card goes out at any moment, and it or the other one comes in. Or it stays and has errors. */
        g_swap = chance(500u);
        if (chance(700u)) g_card_event = (long)(rnd() % 40u);
        else g_error_rate = rnd() % 40u;

        if (i & 1) {
            uint8_t idx = 0u;
            bool saved = false;
            for (int t = 0; t < 2 && !saved; t++) {
                saved = esp_ipc_find_rom(&g_client, &game, &idx) && esp_ipc_write_sav(&g_client, idx, g_new, 8192u);
            }
            /* "Saved" is only said when it is true, and otherwise the old save is still whole */
            bool found = false;
            for (int k = 0; k < 2; k++) {
                int32_t n = on_card(&g_cards[k], "Castle");
                if (is_new(n, 8192)) found = true;
                else assert(is_old(n, 8192));
                n = on_card(&g_cards[k], "Dungeon"); /* No other game may get this save */
                assert(is_old(n, 8192));
            }
            assert(found || !saved);
            if (saved) saved_n++; else failed_n++;
            if (saved && idx == 1u) moved++;
        } else {
            memset(wram, 0, sizeof(wram));
            esp_ipc_sav_t r = esp_ipc_load_sav(&g_client, 0u, wram, 8192u);
            assert(r != ESP_IPC_SAV_NONE); /* That would start the game blank, and then write over the save */
            if (r == ESP_IPC_SAV_LOADED) assert(memcmp(wram, g_old, 8192u) == 0);
            if (r == ESP_IPC_SAV_LOADED) loaded_n++; else load_failed++;
        }
    }
    assert(saved_n > 100u && failed_n > 100u && moved > 10u && loaded_n > 100u && load_failed > 100u);

    /* A list of games that stops early is not a good list */
    unsigned short_list = 0u;
    for (int i = 0; i < 200; i++) {
        start(40.0, 400.0, 3u);
        g_card_event = (long)(rnd() % 60u);
        const bool ok = esp_ipc_scan_and_load_dir(&g_client, &sys);
        assert(!ok || sys.bios_rom_count == 3u);
        if (!ok && sys.bios_rom_count != 0u) short_list++;
    }
    assert(short_list > 0u);

    /* No ESP32, or one that stops: the console gets its answer after some seconds */
    start(40.0, 90.0, 0u);
    assert(esp_ipc_scan_and_load_dir(&g_client, &sys));
    g_esp_dead = true;
    double t0 = g_now;
    assert(!esp_ipc_write_sav(&g_client, 0u, g_new, 32768u) && !g_client.esp_online && g_now - t0 < 5.0e6);
    t0 = g_now;
    assert(!esp_ipc_scan_and_load_dir(&g_client, &sys) && g_now - t0 < 1.0e6);
    printf("  [PASS] Card taken out, swapped or broken: %u saves done (%u after looking for the game again), %u refused, "
           "%u loads done, %u refused, none wrong OK!\n", saved_n, moved, failed_n, loaded_n, load_failed);
}

/* ---------------------------------------------------------------------------------------------------------------------------
 * 3. The hard disk of Micronix
 * ------------------------------------------------------------------------------------------------------------------------- */
static jes_mnx_disk_t g_console_disk;
static uint8_t g_want[DISK_SECTORS][JES_MNX_SECTOR]; /* What has to be on the card */

static bool disk_cb(void *user, bool write, uint32_t sector, uint8_t *buf) {
    (void)user;
    return jes_mnx_disk_access(&g_console_disk, write, sector, buf);
}

static void new_disk(void) {
    for (size_t i = 0; i < sizeof(g_disk); i++) g_disk[i] = (uint8_t)(rnd() >> 7);
    memcpy(g_disk, "JESMNX\x1A\x01", 8);
    g_disk[8]  = DISK_CYLINDERS;
    g_disk[9]  = 0u;
    g_disk[10] = DISK_HEADS;
    g_disk[11] = DISK_PER_TRACK;
    g_disk[12] = 1u; /* Its interrupt line */
    memset(&g_disk[48], 0, 4);
    memcpy(g_disk_header, g_disk, JES_MNX_HEADER_SIZE);
    memcpy(g_want, &g_disk[JES_MNX_HEADER_SIZE], sizeof(g_want));
}

/* One sector of the disk, mostly near the last one as real programs do it. True if it worked. */
static bool disk_step(uint32_t *at, uint32_t *errors) {
    uint8_t buf[JES_MNX_SECTOR];
    *at = chance(300u) ? rnd() % DISK_SECTORS : (*at + rnd() % 3u) % DISK_SECTORS;
    const uint32_t s = *at;
    bool ok;
    if (chance(350u)) {
        for (size_t i = 0; i < sizeof(buf); i++) buf[i] = (uint8_t)(rnd() >> 11);
        ok = disk_cb(NULL, true, s, buf);
        /* If it worked, it is on the card now. If not, the sector is the old one or the new one. */
        const uint8_t *is = &g_disk[JES_MNX_HEADER_SIZE + s * JES_MNX_SECTOR];
        assert(memcmp(is, buf, sizeof(buf)) == 0 || (!ok && memcmp(is, g_want[s], sizeof(buf)) == 0));
        memcpy(g_want[s], is, sizeof(buf));
    } else {
        ok = disk_cb(NULL, false, s, buf);
        assert(!ok || memcmp(buf, g_want[s], sizeof(buf)) == 0);
    }
    if (!ok) (*errors)++;
    return ok;
}

static void check_disk(void) {
    assert(memcmp(g_disk, g_disk_header, JES_MNX_HEADER_SIZE) == 0);
    assert(memcmp(&g_disk[JES_MNX_HEADER_SIZE], g_want, sizeof(g_want)) == 0);
}

static void test_micronix_disk(void) {
    static jes_system_t   sys;
    static jes_micronix_t mnx;
    static jes_term80_t   term;
    static uint8_t  prg[JES_MAX_PRG_SIZE], chr[JES_MAX_CHR_SIZE], ram[JES_MNX_MEM_SIZE], stage[JES_MNX_HEADER_SIZE];
    static uint32_t cache[(4u * 1024u * 1024u) / 4u];
    static const struct { double lo, hi; uint32_t damage; } k_esp[3] = { { 1.0, 2.0, 0u }, { 40.0, 400.0, 3u }, { 200.0, 1500.0, 30u } };
    uint32_t errors = 0u, steps = 0u, hits = 0u, loads = 0u, at = 0u, lost = 0u;
    jes_init(&sys, prg, chr);
    jes_attach_micronix(&sys, &mnx, &term, ram, disk_cb);

    /* A. A good card, a small and a large cache, frames that get lost: everything works */
    for (int e = 0; e < 3; e++) {
        for (int big = 0; big < 2; big++) {
            new_disk();
            start(k_esp[e].lo, k_esp[e].hi, k_esp[e].damage);
            assert(esp_ipc_scan_and_load_dir(&g_client, &sys));
            jes_mnx_disk_init(&g_console_disk, &g_client, cache, big ? sizeof(cache) : 20000u);
            assert(!disk_cb(NULL, false, 0u, stage)); /* No disk yet */
            assert(esp_ipc_load_rom(&g_client, &sys, 1u, stage, sizeof(stage)) && sys.cpu_mode == JES_CPU_MODE_MICRONIX);
            assert(mnx.cylinders * mnx.heads * mnx.sectors == DISK_SECTORS);
            jes_mnx_disk_start(&g_console_disk, DISK_SECTORS);
            for (int i = 0; i < 6000; i++, steps++) assert(disk_step(&at, &errors));
            assert(!disk_cb(NULL, false, DISK_SECTORS, stage) && !disk_cb(NULL, true, DISK_SECTORS, stage));
            check_disk();
            hits  += g_console_disk.count_hits;
            loads += g_console_disk.count_loads;
            lost  += g_lost;
            if (big) assert(g_console_disk.count_loads <= (DISK_SECTORS + JES_MNX_CLUSTER - 1u) / JES_MNX_CLUSTER);
        }
    }
    assert(errors == 0u && hits > loads && lost > 100u);

    /* B. The header and what is behind the file are never written, nor parts of sectors */
    static uint8_t one[JES_MNX_SECTOR];
    assert(!esp_ipc_write_disk(&g_client, 0u, one, 512u) && !esp_ipc_write_disk(&g_client, JES_MNX_HEADER_SIZE - 512u, one, 512u));
    assert(!esp_ipc_write_disk(&g_client, JES_MNX_HEADER_SIZE + 100u, one, 512u) && !esp_ipc_write_disk(&g_client, JES_MNX_HEADER_SIZE, one, 100u));
    assert(!esp_ipc_read_disk(&g_client, DISK_FILE - 100u, one, 512u) && !esp_ipc_read_disk(&g_client, DISK_FILE, one, 512u));
    assert(!esp_ipc_write_disk(&g_client, (DISK_FILE & ~511u), one, 512u) && !esp_ipc_write_disk(&g_client, 0xFFFFFE00u, one, 512u));
    check_disk();

    /* C. The card is taken out, or has errors. What was written is there, a read is right or fails, and after the card was out
     * nothing works until the disk is started again. */
    uint32_t outs = 0u;
    errors = 0u;
    for (int i = 0; i < 300; i++) {
        new_disk();
        start(40.0, 400.0, 3u);
        assert(esp_ipc_scan_and_load_dir(&g_client, &sys));
        jes_mnx_disk_init(&g_console_disk, &g_client, cache, (i & 2) ? 40000u : sizeof(cache));
        assert(esp_ipc_load_rom(&g_client, &sys, 0u, stage, sizeof(stage)));
        jes_mnx_disk_start(&g_console_disk, DISK_SECTORS);
        if (i & 1) g_card_event = (long)(rnd() % 400u);
        else       g_error_rate = 1u + rnd() % 60u;
        for (int k = 0; k < 150; k++, steps++) (void)disk_step(&at, &errors);
        if (g_disk_dead) {
            uint8_t uniq[JES_MNX_SECTOR] = { 0u };
            outs++;
            assert(!disk_cb(NULL, true, rnd() % DISK_SECTORS, uniq) || !g_disk_dead);
            assert(!jes_disk_is_open());
        }
        check_disk();
        /* The card comes back, and the menu starts the disk again */
        g_card_event = -1;
        g_error_rate = 0u;
        g_card_in = true;
        assert(esp_ipc_scan_and_load_dir(&g_client, &sys) && esp_ipc_load_rom(&g_client, &sys, 0u, stage, sizeof(stage)));
        jes_mnx_disk_start(&g_console_disk, DISK_SECTORS);
        for (int k = 0; k < 50; k++, steps++) assert(disk_step(&at, &errors));
        check_disk();
    }
    assert(outs > 50u && errors > 1000u);

    /* D. Files that are no disk, or are cut short */
    new_disk();
    start(40.0, 90.0, 0u);
    assert(esp_ipc_scan_and_load_dir(&g_client, &sys));
    g_disk[8] = DISK_CYLINDERS + 1u;
    assert(!esp_ipc_load_rom(&g_client, &sys, 0u, stage, sizeof(stage)));
    g_disk[8] = DISK_CYLINDERS;
    g_disk[0] = 'X';
    assert(!esp_ipc_load_rom(&g_client, &sys, 0u, stage, sizeof(stage)));
    printf("  [PASS] Disk of Micronix: %u sectors, %u%% without the card, %u lost frames, %u times the card was out, "
           "%u errors told, none wrong OK!\n", steps, 100u * hits / (hits + loads), lost, outs, errors);
}

int main(int argc, char **argv) {
    if (argc > 1) g_rnd = (uint32_t)strtoul(argv[1], NULL, 0) | 1u; /* Another sequence of random numbers */
    printf("=== JES Saved Games Tests ===\n");
    test_files();
    test_wire();
    test_card_trouble();
    test_micronix_disk();
    printf("ALL SAVED GAMES TESTS PASSED!\n");
    return 0;
}
