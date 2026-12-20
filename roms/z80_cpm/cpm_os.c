/*
 * JES-01 CP/M 2.2 Operating System (CCP + BDOS + Virtual FDC BIOS)
 * MIT License — 100% Original Z80 Implementation
 *
 * Resident Memory Map (64 KB Flat Z80 RAM):
 *   $0000-$00FF : CP/M 2.2 Page Zero (JP WBOOT, JP BDOS, FCB1/2, Default DMA $0080)
 *   $0100-$D3FF : 53 KB Transient Program Area (TPA) for real .COM binaries!
 *   $D400-$EEFF : Resident JES-CP/M 2.2 OS Code (CCP + BDOS + BIOS)
 *   $F000-$FBFF : Resident OS RAM / Directory Sector Buffer / RX FIFO
 *   $FC00-$FFF0 : Resident OS / BDOS Stack
 *
 * Virtual Disk A: Layout (256 KB = 2048 x 128-byte sectors via Ports $10-$14):
 *   Sectors  0..3   : Cold Boot Loader (512 B)
 *   Sectors  4..67  : Resident CP/M 2.2 OS Image (8 KB -> $D400)
 *   Sectors 68..83  : Directory Table (16 sectors = 64 x 32-byte entries)
 *   Sectors 84..2047: File Data Area (1964 sectors = 245.5 KB)
 */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#define DISK_TOTAL_SECS   2048u
#define DIR_START_SEC     68u
#define DIR_NUM_SECS      16u
#define DIR_MAX_ENTRIES   64u
#define DATA_START_SEC    84u

/* 32-byte On-Disk Directory Entry (4 per 128-byte sector) */
typedef struct {
    uint8_t  status;      /* 0x00 = active, 0xE5 = free/erased */
    char     name[8];     /* Space-padded uppercase */
    char     ext[3];      /* Space-padded uppercase */
    uint16_t start_sec;   /* Starting 128-byte disk sector */
    uint16_t num_secs;    /* Allocated 128-byte sector count */
    uint16_t byte_len;    /* Exact file length in bytes (0..65535) */
    uint8_t  reserved[14];
} disk_dirent_t;

/* Extern ASM primitives in crt0_cpm_os.s */
extern void    os_putc(uint8_t c);
extern uint8_t os_getc(void);
extern uint8_t os_kbhit(void);
extern uint8_t os_fdc_xfer(void);
extern void    os_exec_tpa(void);
extern uint8_t os_is_warm(void);

/* Shared ASM/C BDOS & FDC mailboxes */
volatile uint8_t  g_bdos_fn;
volatile uint16_t g_bdos_de;
volatile uint16_t g_bdos_ret;
volatile uint16_t g_fdc_sec;
volatile uint16_t g_fdc_dma;
volatile uint8_t  g_fdc_cmd;

/* OS State */
static uint16_t g_dma_addr = 0x0080u;
static uint8_t  g_sec_buf[128];
static uint8_t  g_search_idx = 0u;
static char     g_search_pat[11];
static char     g_cmd_line[64];

/* FCB private slot offsets inside unused CP/M FCB bytes [16..23] */
#define FCB_DIR_IDX(f)    ((f)[16])
#define FCB_START_LO(f)   ((f)[17])
#define FCB_START_HI(f)   ((f)[18])
#define FCB_SECS_LO(f)    ((f)[19])
#define FCB_SECS_HI(f)    ((f)[20])
#define FCB_CUR_LO(f)     ((f)[21])
#define FCB_CUR_HI(f)     ((f)[22])
#define FCB_FLAGS(f)      ((f)[23]) /* bit0 = open, bit1 = dirty/write */

static uint8_t disk_read_sec(uint16_t sec, void *dst) {
    g_fdc_sec = sec;
    g_fdc_dma = (uint16_t)dst;
    g_fdc_cmd = 1u;
    return os_fdc_xfer();
}

static uint8_t disk_write_sec(uint16_t sec, const void *src) {
    g_fdc_sec = sec;
    g_fdc_dma = (uint16_t)src;
    g_fdc_cmd = 2u;
    return os_fdc_xfer();
}

static void puts_s(const char *s) {
    while (*s) os_putc((uint8_t)*s++);
}

static void put_crlf(void) {
    os_putc('\r');
    os_putc('\n');
}

static char upc(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static void put_hex4(uint8_t n) {
    n &= 0x0Fu;
    os_putc((uint8_t)(n < 10u ? ('0' + n) : ('A' + n - 10u)));
}

static void put_hex8(uint8_t v) {
    put_hex4((uint8_t)(v >> 4));
    put_hex4(v);
}

static void put_hex16(uint16_t v) {
    put_hex8((uint8_t)(v >> 8));
    put_hex8((uint8_t)(v & 0xFFu));
}

static void put_u16(uint16_t v) {
    char buf[6];
    uint8_t n = 0u;
    if (v == 0u) { os_putc('0'); return; }
    while (v > 0u) { buf[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n > 0u) os_putc((uint8_t)buf[--n]);
}

static bool match_name11(const char *pat, const char *entry11) {
    for (uint8_t i = 0u; i < 11u; i++) {
        char p = upc(pat[i]);
        if (p == '?') continue;
        if (p != upc(entry11[i])) return false;
    }
    return true;
}

static void read_dirent(uint8_t idx, disk_dirent_t *out) {
    uint16_t sec = (uint16_t)(DIR_START_SEC + (idx >> 2));
    disk_read_sec(sec, g_sec_buf);
    memcpy(out, &g_sec_buf[(idx & 3u) * 32u], 32u);
}

static void write_dirent(uint8_t idx, const disk_dirent_t *de) {
    uint16_t sec = (uint16_t)(DIR_START_SEC + (idx >> 2));
    disk_read_sec(sec, g_sec_buf);
    memcpy(&g_sec_buf[(idx & 3u) * 32u], de, 32u);
    disk_write_sec(sec, g_sec_buf);
}

/* Find next free contiguous sector ceiling on Drive A: */
static uint16_t find_next_free_sector(void) {
    uint16_t high = DATA_START_SEC;
    disk_dirent_t de;
    for (uint8_t i = 0u; i < DIR_MAX_ENTRIES; i++) {
        read_dirent(i, &de);
        if (de.status == 0x00u) {
            uint16_t end = (uint16_t)(de.start_sec + de.num_secs);
            if (end > high) high = end;
        }
    }
    return high;
}

static int8_t find_file_entry(const char *name11, disk_dirent_t *out) {
    disk_dirent_t de;
    for (uint8_t i = 0u; i < DIR_MAX_ENTRIES; i++) {
        read_dirent(i, &de);
        if (de.status == 0x00u && match_name11(name11, de.name)) {
            if (out) memcpy(out, &de, sizeof(de));
            return (int8_t)i;
        }
    }
    return -1;
}

static void parse_filename_to_fcb(const char **pp, uint8_t *fcb, const char *default_ext) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t') p++;
    memset(fcb, 0, 36u);
    memset(fcb + 1, ' ', 11u);
    if (p[0] && p[1] == ':') {
        fcb[0] = (uint8_t)(upc(p[0]) - 'A' + 1u);
        p += 2;
    }
    uint8_t ni = 0u;
    while (*p && *p != ' ' && *p != '\t' && *p != '.' && *p != '=') {
        if (*p == '*') {
            while (ni < 8u) fcb[1u + ni++] = '?';
            p++;
            break;
        }
        if (ni < 8u) fcb[1u + ni++] = (uint8_t)upc(*p);
        p++;
    }
    if (*p == '.') {
        p++;
        uint8_t ei = 0u;
        while (*p && *p != ' ' && *p != '\t' && *p != '=') {
            if (*p == '*') {
                while (ei < 3u) fcb[9u + ei++] = '?';
                p++;
                break;
            }
            if (ei < 3u) fcb[9u + ei++] = (uint8_t)upc(*p);
            p++;
        }
    } else if (default_ext) {
        fcb[9]  = (uint8_t)default_ext[0];
        fcb[10] = (uint8_t)default_ext[1];
        fcb[11] = (uint8_t)default_ext[2];
    }
    *pp = p;
}

static uint8_t read_console_line(char *buf, uint8_t max_len) {
    uint8_t len = 0u;
    for (;;) {
        uint8_t c = os_getc();
        if (c == 0x03u) {
            puts_s("^C\r\n");
            buf[0] = '\0';
            return 0u;
        }
        if (c == '\r' || c == '\n') {
            buf[len] = '\0';
            return len;
        }
        if (c == '\b' || c == 0x7Fu) {
            if (len > 0u) {
                len--;
                os_putc('\b');
                os_putc(' ');
                os_putc('\b');
            }
            continue;
        }
        if (c >= 0x20u && c <= 0x7Eu && len < max_len) {
            buf[len++] = (char)c;
            os_putc(c);
        }
    }
}

/* ============================================================================
 * CP/M 2.2 BDOS DISPATCHER (CALL 0x0005)
 * ============================================================================ */

static uint8_t bdos_search_step(void) {
    disk_dirent_t de;
    while (g_search_idx < DIR_MAX_ENTRIES) {
        uint8_t idx = g_search_idx++;
        read_dirent(idx, &de);
        if (de.status == 0x00u && match_name11(g_search_pat, de.name)) {
            uint8_t *dma = (uint8_t *)g_dma_addr;
            memset(dma, 0, 128u);
            dma[0] = 0x00u;
            memcpy(dma + 1, de.name, 11u);
            dma[15] = (uint8_t)(de.num_secs > 128u ? 128u : de.num_secs);
            return 0u; /* Slot 0 in DMA */
        }
    }
    return 0xFFu;
}

void cpm_bdos_dispatch(void) {
    uint8_t  fn = g_bdos_fn;
    uint16_t de = g_bdos_de;
    uint16_t ret = 0u;

    switch (fn) {
        case 1u: { /* C_READ: Read console char with echo */
            uint8_t c = os_getc();
            if (c >= 0x20u || c == '\r' || c == '\n' || c == '\t' || c == '\b') {
                os_putc(c);
            }
            ret = c;
            break;
        }
        case 2u: /* C_WRITE: Write char E */
            os_putc((uint8_t)(de & 0xFFu));
            break;
        case 6u: { /* C_RAWIO: Direct console I/O */
            uint8_t e = (uint8_t)(de & 0xFFu);
            if (e == 0xFFu) {
                ret = os_kbhit() ? os_getc() : 0u;
            } else if (e == 0xFEu) {
                ret = os_kbhit() ? 0xFFu : 0x00u;
            } else {
                os_putc(e);
            }
            break;
        }
        case 9u: { /* C_WRITESTR: Print '$'-terminated string at DE */
            const uint8_t *s = (const uint8_t *)de;
            while (*s != '$') os_putc(*s++);
            break;
        }
        case 10u: { /* C_READSTR: Buffered console input at DE */
            uint8_t *b = (uint8_t *)de;
            uint8_t maxc = b[0];
            if (maxc == 0u) maxc = 1u;
            b[1] = read_console_line((char *)(b + 2), maxc);
            break;
        }
        case 11u: /* C_STAT: Console status */
            ret = os_kbhit() ? 0xFFu : 0x00u;
            break;
        case 12u: /* S_BDOSVER: CP/M 2.2 */
            ret = 0x0022u;
            break;
        case 13u: /* DRV_ALLRESET */
            g_dma_addr = 0x0080u;
            ret = 0u;
            break;
        case 14u: /* DRV_SET */
        case 25u: /* DRV_GET (Drive A = 0) */
            ret = 0u;
            break;
        case 15u: { /* F_OPEN */
            uint8_t *fcb = (uint8_t *)de;
            disk_dirent_t ent;
            int8_t idx = find_file_entry((const char *)(fcb + 1), &ent);
            if (idx < 0) {
                ret = 0xFFu;
            } else {
                FCB_DIR_IDX(fcb)  = (uint8_t)idx;
                FCB_START_LO(fcb) = (uint8_t)(ent.start_sec & 0xFFu);
                FCB_START_HI(fcb) = (uint8_t)(ent.start_sec >> 8);
                FCB_SECS_LO(fcb)  = (uint8_t)(ent.num_secs & 0xFFu);
                FCB_SECS_HI(fcb)  = (uint8_t)(ent.num_secs >> 8);
                FCB_CUR_LO(fcb)   = 0u;
                FCB_CUR_HI(fcb)   = 0u;
                FCB_FLAGS(fcb)    = 0x01u;
                fcb[32]           = 0u;
                ret = 0u;
            }
            break;
        }
        case 16u: { /* F_CLOSE */
            uint8_t *fcb = (uint8_t *)de;
            if (FCB_FLAGS(fcb) & 0x02u) {
                disk_dirent_t ent;
                uint8_t idx = FCB_DIR_IDX(fcb);
                read_dirent(idx, &ent);
                uint16_t secs = (uint16_t)FCB_SECS_LO(fcb) | ((uint16_t)FCB_SECS_HI(fcb) << 8);
                ent.num_secs = secs;
                ent.byte_len = (uint16_t)(secs * 128u);
                write_dirent(idx, &ent);
            }
            FCB_FLAGS(fcb) = 0u;
            ret = 0u;
            break;
        }
        case 17u: { /* F_SFIRST */
            const uint8_t *fcb = (const uint8_t *)de;
            memcpy(g_search_pat, fcb + 1, 11u);
            g_search_idx = 0u;
            ret = bdos_search_step();
            break;
        }
        case 18u: /* F_SNEXT */
            ret = bdos_search_step();
            break;
        case 19u: { /* F_DELETE */
            const uint8_t *fcb = (const uint8_t *)de;
            disk_dirent_t ent;
            bool deleted = false;
            for (uint8_t i = 0u; i < DIR_MAX_ENTRIES; i++) {
                read_dirent(i, &ent);
                if (ent.status == 0x00u && match_name11((const char *)(fcb + 1), ent.name)) {
                    ent.status = 0xE5u;
                    write_dirent(i, &ent);
                    deleted = true;
                }
            }
            ret = deleted ? 0u : 0xFFu;
            break;
        }
        case 20u: { /* F_READ: Sequential 128-byte record */
            uint8_t *fcb = (uint8_t *)de;
            uint16_t start = (uint16_t)FCB_START_LO(fcb) | ((uint16_t)FCB_START_HI(fcb) << 8);
            uint16_t total = (uint16_t)FCB_SECS_LO(fcb)  | ((uint16_t)FCB_SECS_HI(fcb) << 8);
            uint16_t cur   = (uint16_t)FCB_CUR_LO(fcb)   | ((uint16_t)FCB_CUR_HI(fcb) << 8);
            if (!(FCB_FLAGS(fcb) & 0x01u) || cur >= total) {
                ret = 1u; /* EOF */
            } else {
                disk_read_sec((uint16_t)(start + cur), (void *)g_dma_addr);
                cur++;
                FCB_CUR_LO(fcb) = (uint8_t)(cur & 0xFFu);
                FCB_CUR_HI(fcb) = (uint8_t)(cur >> 8);
                fcb[32] = (uint8_t)(cur & 0x7Fu);
                ret = 0u;
            }
            break;
        }
        case 21u: { /* F_WRITE: Sequential 128-byte record */
            uint8_t *fcb = (uint8_t *)de;
            uint16_t start = (uint16_t)FCB_START_LO(fcb) | ((uint16_t)FCB_START_HI(fcb) << 8);
            uint16_t total = (uint16_t)FCB_SECS_LO(fcb)  | ((uint16_t)FCB_SECS_HI(fcb) << 8);
            uint16_t cur   = (uint16_t)FCB_CUR_LO(fcb)   | ((uint16_t)FCB_CUR_HI(fcb) << 8);
            if (!(FCB_FLAGS(fcb) & 0x01u) || (uint32_t)start + cur >= DISK_TOTAL_SECS) {
                ret = 1u;
            } else {
                disk_write_sec((uint16_t)(start + cur), (const void *)g_dma_addr);
                cur++;
                if (cur > total) total = cur;
                FCB_CUR_LO(fcb)  = (uint8_t)(cur & 0xFFu);
                FCB_CUR_HI(fcb)  = (uint8_t)(cur >> 8);
                FCB_SECS_LO(fcb) = (uint8_t)(total & 0xFFu);
                FCB_SECS_HI(fcb) = (uint8_t)(total >> 8);
                FCB_FLAGS(fcb)  |= 0x02u;
                ret = 0u;
            }
            break;
        }
        case 22u: { /* F_MAKE: Create new file */
            uint8_t *fcb = (uint8_t *)de;
            disk_dirent_t ent;
            int8_t free_idx = -1;
            for (uint8_t i = 0u; i < DIR_MAX_ENTRIES; i++) {
                read_dirent(i, &ent);
                if (ent.status == 0x00u && match_name11((const char *)(fcb + 1), ent.name)) {
                    ent.status = 0xE5u;
                    write_dirent(i, &ent);
                }
                if (free_idx < 0 && ent.status != 0x00u) free_idx = (int8_t)i;
            }
            if (free_idx < 0) {
                ret = 0xFFu;
            } else {
                uint16_t start = find_next_free_sector();
                memset(&ent, 0, sizeof(ent));
                ent.status = 0x00u;
                memcpy(ent.name, fcb + 1, 11u);
                ent.start_sec = start;
                ent.num_secs  = 0u;
                write_dirent((uint8_t)free_idx, &ent);

                FCB_DIR_IDX(fcb)  = (uint8_t)free_idx;
                FCB_START_LO(fcb) = (uint8_t)(start & 0xFFu);
                FCB_START_HI(fcb) = (uint8_t)(start >> 8);
                FCB_SECS_LO(fcb)  = 0u;
                FCB_SECS_HI(fcb)  = 0u;
                FCB_CUR_LO(fcb)   = 0u;
                FCB_CUR_HI(fcb)   = 0u;
                FCB_FLAGS(fcb)    = 0x03u;
                ret = 0u;
            }
            break;
        }
        case 26u: /* F_DMAOFF */
            g_dma_addr = de;
            break;
        default:
            ret = 0u;
            break;
    }

    g_bdos_ret = ret;
}

/* ============================================================================
 * CP/M 2.2 CONSOLE COMMAND PROCESSOR (CCP — A> PROMPT)
 * ============================================================================ */

static bool eq_cmd(const char *tok, const char *kw) {
    while (*kw) {
        if (upc(*tok++) != *kw++) return false;
    }
    return (*tok == '\0');
}

static void print_fname(const disk_dirent_t *de) {
    for (uint8_t i = 0u; i < 8u; i++) os_putc((uint8_t)de->name[i]);
    os_putc(' ');
    for (uint8_t i = 0u; i < 3u; i++) os_putc((uint8_t)de->ext[i]);
}

static void ccp_dir(const char *args) {
    uint8_t fcb[36];
    const char *p = args;
    while (*p == ' ') p++;
    if (*p == '\0') {
        memset(fcb + 1, '?', 11u);
    } else {
        parse_filename_to_fcb(&p, fcb, "???");
    }

    disk_dirent_t de;
    uint8_t col = 0u;
    uint8_t count = 0u;
    for (uint8_t i = 0u; i < DIR_MAX_ENTRIES; i++) {
        read_dirent(i, &de);
        if (de.status == 0x00u && match_name11((const char *)(fcb + 1), de.name)) {
            if (col == 0u) puts_s("A: ");
            else           puts_s(" : ");
            print_fname(&de);
            col++;
            count++;
            if (col == 2u) { /* 2 columns = 31 chars -> crisp on 42-col CRT! */
                put_crlf();
                col = 0u;
            }
        }
    }
    if (col > 0u) put_crlf();
    if (count == 0u) puts_s("NO FILE\r\n");
}

static void ccp_type(const char *args) {
    uint8_t fcb[36];
    const char *p = args;
    parse_filename_to_fcb(&p, fcb, "   ");
    disk_dirent_t de;
    if (find_file_entry((const char *)(fcb + 1), &de) < 0) {
        puts_s("NO FILE\r\n");
        return;
    }
    for (uint16_t s = 0u; s < de.num_secs; s++) {
        disk_read_sec((uint16_t)(de.start_sec + s), g_sec_buf);
        for (uint8_t i = 0u; i < 128u; i++) {
            uint8_t c = g_sec_buf[i];
            if (c == 0x1Au || c == 0x00u) {
                put_crlf();
                return;
            }
            if (c == '\n') os_putc('\r');
            if (c != '\r') os_putc(c);
        }
    }
    put_crlf();
}

static void ccp_dump(const char *args) {
    uint8_t fcb[36];
    const char *p = args;
    parse_filename_to_fcb(&p, fcb, "   ");
    disk_dirent_t de;
    if (find_file_entry((const char *)(fcb + 1), &de) < 0) {
        puts_s("NO FILE\r\n");
        return;
    }
    uint16_t max_s = de.num_secs > 2u ? 2u : de.num_secs;
    for (uint16_t s = 0u; s < max_s; s++) {
        disk_read_sec((uint16_t)(de.start_sec + s), g_sec_buf);
        for (uint8_t r = 0u; r < 16u; r++) {
            uint16_t off = (uint16_t)(s * 128u + r * 8u);
            put_hex16(off);
            puts_s(": ");
            for (uint8_t j = 0u; j < 8u; j++) {
                put_hex8(g_sec_buf[r * 8u + j]);
                os_putc(' ');
            }
            for (uint8_t j = 0u; j < 8u; j++) {
                uint8_t b = g_sec_buf[r * 8u + j];
                os_putc((b >= 0x20u && b <= 0x7Eu) ? b : '.');
            }
            put_crlf();
        }
    }
}

static void ccp_era(const char *args) {
    uint8_t fcb[36];
    const char *p = args;
    parse_filename_to_fcb(&p, fcb, "   ");
    disk_dirent_t de;
    bool ok = false;
    for (uint8_t i = 0u; i < DIR_MAX_ENTRIES; i++) {
        read_dirent(i, &de);
        if (de.status == 0x00u && match_name11((const char *)(fcb + 1), de.name)) {
            de.status = 0xE5u;
            write_dirent(i, &de);
            ok = true;
        }
    }
    if (!ok) puts_s("NO FILE\r\n");
}

static void ccp_ren(const char *args) {
    uint8_t fcb_new[36], fcb_old[36];
    const char *p = args;
    parse_filename_to_fcb(&p, fcb_new, "   ");
    while (*p == ' ') p++;
    if (*p != '=') { puts_s("REN NEW=OLD\r\n"); return; }
    p++;
    parse_filename_to_fcb(&p, fcb_old, "   ");
    disk_dirent_t de;
    int8_t idx = find_file_entry((const char *)(fcb_old + 1), &de);
    if (idx < 0) { puts_s("NO FILE\r\n"); return; }
    memcpy(de.name, fcb_new + 1, 11u);
    write_dirent((uint8_t)idx, &de);
}

static void ccp_save(const char *args) {
    const char *p = args;
    while (*p == ' ') p++;
    uint16_t pages = 0u;
    while (*p >= '0' && *p <= '9') {
        pages = (uint16_t)(pages * 10u + (uint16_t)(*p - '0'));
        p++;
    }
    if (pages == 0u || pages > 200u) { puts_s("SAVE <PAGES> <FILE>\r\n"); return; }
    uint8_t fcb[36];
    parse_filename_to_fcb(&p, fcb, "COM");
    g_bdos_fn = 22u;
    g_bdos_de = (uint16_t)fcb;
    cpm_bdos_dispatch();
    if (g_bdos_ret == 0xFFu) { puts_s("DIR FULL\r\n"); return; }
    uint16_t recs = (uint16_t)(pages * 2u);
    for (uint16_t r = 0u; r < recs; r++) {
        g_dma_addr = (uint16_t)(0x0100u + r * 128u);
        g_bdos_fn = 21u;
        g_bdos_de = (uint16_t)fcb;
        cpm_bdos_dispatch();
    }
    g_bdos_fn = 16u;
    g_bdos_de = (uint16_t)fcb;
    cpm_bdos_dispatch();
    g_dma_addr = 0x0080u;
}

static void ccp_stat(void) {
    uint16_t used_secs = 0u;
    uint8_t files = 0u;
    disk_dirent_t de;
    for (uint8_t i = 0u; i < DIR_MAX_ENTRIES; i++) {
        read_dirent(i, &de);
        if (de.status == 0x00u) {
            files++;
            used_secs = (uint16_t)(used_secs + de.num_secs);
        }
    }
    uint16_t free_kb = (uint16_t)(((DISK_TOTAL_SECS - DATA_START_SEC) - used_secs) / 8u);
    puts_s("A: R/W, ");
    put_u16(files);
    puts_s(" Files, ");
    put_u16((uint16_t)(used_secs / 8u));
    puts_s("K Used, ");
    put_u16(free_kb);
    puts_s("K Free\r\nTPA: 53K ($0100-$D3FF) | CP/M 2.2\r\n");
}

static void ccp_help(void) {
    puts_s("Built-ins: DIR TYPE DUMP STAT ERA REN CLS\r\n");
    puts_s("Languages on Drive A:\r\n");
    puts_s(" BASIC  - JES Tiny BASIC (LOAD SINE.BAS)\r\n");
    puts_s(" FORTH  - JES Z80 Forth  (Type WORDS)\r\n");
    puts_s(" LISP   - JES Tiny LISP  (Type (DEMO))\r\n");
    puts_s(" MON    - Z80 Hex Monitor\r\n");
    puts_s(" HELLO  - Pure Z80 BDOS .COM Demo\r\n");
}

static void ccp_run_com(const char *cmd_tok, const char *args) {
    uint8_t fcb[36];
    const char *p = cmd_tok;
    parse_filename_to_fcb(&p, fcb, "COM");

    disk_dirent_t de;
    if (find_file_entry((const char *)(fcb + 1), &de) < 0) {
        puts_s(cmd_tok);
        puts_s("?\r\n");
        return;
    }

    /* Populate Page Zero Default FCB1 ($005C) & Command Tail ($0080) */
    uint8_t *tail = (uint8_t *)0x0080u;
    memset(tail, 0, 128u);
    uint8_t tlen = 0u;
    const char *ap = args;
    while (*ap && tlen < 125u) {
        tail[1u + tlen++] = (uint8_t)upc(*ap++);
    }
    tail[0] = tlen;
    const char *fp = args;
    parse_filename_to_fcb(&fp, (uint8_t *)0x005Cu, "   ");
    parse_filename_to_fcb(&fp, (uint8_t *)0x006Cu, "   ");
    g_dma_addr = 0x0080u;

    /* Load .COM binary from Drive A: straight into TPA at $0100! */
    uint16_t addr = 0x0100u;
    for (uint16_t s = 0u; s < de.num_secs; s++) {
        if (addr >= 0xD300u) break;
        disk_read_sec((uint16_t)(de.start_sec + s), (void *)addr);
        addr = (uint16_t)(addr + 128u);
    }

    os_exec_tpa(); /* Jumps to $0100; returns to WBOOT ($0000) on exit */
}

void cpm_os_main(void) {
    g_dma_addr = 0x0080u;
    if (!os_is_warm()) {
        os_putc(0x0Cu);
        puts_s("========================================\r\n");
        puts_s(" JES-01 CP/M 2.2 (64K Z84C00 @ 4.00MHz)\r\n");
        puts_s(" 53K TPA ($0100-$D3FF) | Drive A: 256K\r\n");
        puts_s("========================================\r\n");
        puts_s("Languages: BASIC  FORTH  LISP  MON\r\n");
        puts_s("Type DIR, TYPE README.TXT, or HELP.\r\n\r\n");
    } else {
        put_crlf();
    }

    for (;;) {
        puts_s("A>");
        uint8_t len = read_console_line(g_cmd_line, 60u);
        put_crlf();
        if (len == 0u) continue;

        const char *p = g_cmd_line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0') continue;

        char tok[16];
        uint8_t ti = 0u;
        while (*p && *p != ' ' && *p != '\t' && ti < 15u) {
            tok[ti++] = upc(*p++);
        }
        tok[ti] = '\0';

        if (eq_cmd(tok, "DIR"))       ccp_dir(p);
        else if (eq_cmd(tok, "TYPE")) ccp_type(p);
        else if (eq_cmd(tok, "DUMP")) ccp_dump(p);
        else if (eq_cmd(tok, "ERA"))  ccp_era(p);
        else if (eq_cmd(tok, "REN"))  ccp_ren(p);
        else if (eq_cmd(tok, "SAVE")) ccp_save(p);
        else if (eq_cmd(tok, "STAT")) ccp_stat();
        else if (eq_cmd(tok, "CLS"))  os_putc(0x0Cu);
        else if (eq_cmd(tok, "HELP") || eq_cmd(tok, "?")) ccp_help();
        else ccp_run_com(tok, p);
    }
}
