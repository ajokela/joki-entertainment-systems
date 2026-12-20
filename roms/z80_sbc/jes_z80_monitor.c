/*
 * JES-01 RetroShield Z80 SBC Machine-Code Monitor (MIT License)
 * Targets Z84C00 @ 4.00 MHz + Intel 8251 USART ($00/$01) + IM 1 RX Interrupts.
 * Fits cleanly in 8 KB ROM ($0000-$1FFF) with 56 KB flat RAM ($2000-$FFFF).
 */

#include <stdint.h>
#include <stdbool.h>

extern void    sbc_putc(uint8_t c);
extern uint8_t sbc_getc(void);
extern uint8_t sbc_kbhit(void);
extern void    sbc_call_addr(uint16_t addr);
extern uint8_t sbc_memtest_56k(void);
#ifdef CPM_COM
extern void    cpm_exit(void);
#endif

static char     g_line[64];
static uint16_t g_dump_addr = 0x0000u;

static void puts_s(const char *s) {
    while (*s) sbc_putc((uint8_t)*s++);
}

static void put_crlf(void) {
    sbc_putc('\r');
    sbc_putc('\n');
}

static void put_hex4(uint8_t n) {
    n &= 0x0Fu;
    sbc_putc((uint8_t)(n < 10u ? ('0' + n) : ('A' + n - 10u)));
}

static void put_hex8(uint8_t v) {
    put_hex4((uint8_t)(v >> 4));
    put_hex4(v);
}

static void put_hex16(uint16_t v) {
    put_hex8((uint8_t)(v >> 8));
    put_hex8((uint8_t)(v & 0xFFu));
}

static void put_u16_dec(uint16_t v) {
    char buf[6];
    uint8_t n = 0u;
    if (v == 0u) {
        sbc_putc('0');
        return;
    }
    while (v > 0u) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u) {
        sbc_putc((uint8_t)buf[--n]);
    }
}

static uint8_t read_line(void) {
    uint8_t len = 0u;
    for (;;) {
        uint8_t c = sbc_getc();
        if (c == 0x03u) { /* Ctrl+C */
            puts_s("^C\r\n");
            g_line[0] = '\0';
            return 0u;
        }
        if (c == '\r' || c == '\n') {
            put_crlf();
            g_line[len] = '\0';
            return len;
        }
        if (c == '\b' || c == 0x7Fu) {
            if (len > 0u) {
                len--;
                sbc_putc('\b');
                sbc_putc(' ');
                sbc_putc('\b');
            }
            continue;
        }
        if (c >= 0x20u && c <= 0x7Eu && len < 62u) {
            g_line[len++] = (char)c;
            sbc_putc(c);
        }
    }
}

static int8_t hex_digit(char c) {
    if (c >= '0' && c <= '9') return (int8_t)(c - '0');
    if (c >= 'A' && c <= 'F') return (int8_t)(c - 'A' + 10);
    if (c >= 'a' && c <= 'f') return (int8_t)(c - 'a' + 10);
    return -1;
}

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

static bool parse_hex(const char **pp, uint16_t *out) {
    const char *p = skip_ws(*pp);
    int8_t d = hex_digit(*p);
    if (d < 0) return false;
    uint16_t val = 0u;
    while ((d = hex_digit(*p)) >= 0) {
        val = (uint16_t)((val << 4) | (uint16_t)d);
        p++;
    }
    *out = val;
    *pp = p;
    return true;
}

static void cmd_help(void) {
    puts_s("Commands:\r\n");
    puts_s(" D [XXXX]      Dump 64B hex+ASCII\r\n");
    puts_s(" E XXXX BB...  Enter hex bytes in RAM\r\n");
    puts_s(" F XXXX NN BB  Fill NN bytes with BB\r\n");
    puts_s(" G XXXX        Call Z80 code at XXXX\r\n");
    puts_s(" M             Test 56 KB flat RAM\r\n");
    puts_s(" A             95-glyph ASCII chart\r\n");
    puts_s(" C             Clear CRT screen\r\n");
    puts_s("Press F9:Amber/Green/Navy  F12:BIOS\r\n");
}

static void cmd_dump(const char *p) {
    uint16_t addr;
    if (parse_hex(&p, &addr)) {
        g_dump_addr = addr;
    }
    /* 8 bytes per row x 8 rows = 64 bytes (39 chars wide -> crisp on 42-col CRT!) */
    for (uint8_t row = 0u; row < 8u; row++) {
        uint16_t base = g_dump_addr;
        put_hex16(base);
        puts_s(": ");
        for (uint8_t i = 0u; i < 8u; i++) {
            uint8_t b = *((volatile uint8_t *)(base + i));
            put_hex8(b);
            sbc_putc(' ');
        }
        sbc_putc(' ');
        for (uint8_t i = 0u; i < 8u; i++) {
            uint8_t b = *((volatile uint8_t *)(base + i));
            sbc_putc((b >= 0x20u && b <= 0x7Eu) ? b : '.');
        }
        put_crlf();
        g_dump_addr = (uint16_t)(g_dump_addr + 8u);
    }
}

static void cmd_enter(const char *p) {
    uint16_t addr = 0u;
    if (!parse_hex(&p, &addr)) {
        puts_s("Usage: E XXXX BB [BB...]\r\n");
        return;
    }
    uint16_t count = 0u;
    uint16_t v = 0u;
    while (parse_hex(&p, &v)) {
        *((volatile uint8_t *)addr) = (uint8_t)(v & 0xFFu);
        addr++;
        count++;
    }
    puts_s("Wrote ");
    put_u16_dec(count);
    puts_s(" byte(s)\r\n");
}

static void cmd_fill(const char *p) {
    uint16_t addr = 0u, len = 0u, val = 0u;
    if (!parse_hex(&p, &addr) || !parse_hex(&p, &len) || !parse_hex(&p, &val)) {
        puts_s("Usage: F XXXX LEN BB\r\n");
        return;
    }
    for (uint16_t i = 0u; i < len; i++) {
        *((volatile uint8_t *)(addr + i)) = (uint8_t)(val & 0xFFu);
    }
    puts_s("Filled ");
    put_u16_dec(len);
    puts_s(" bytes @ $");
    put_hex16(addr);
    put_crlf();
}

static void cmd_memtest(void) {
    puts_s("Testing RAM $2400-$FEFF... ");
    if (sbc_memtest_56k() == 0u) {
        puts_s("PASS!\r\n56 KB flat RAM verified (0 errors).\r\n");
    } else {
        puts_s("FAIL!\r\n");
    }
}

static void cmd_ascii(void) {
    puts_s("ASCII 0x20..0x7E:\r\n");
    for (uint8_t c = 0x20u; c <= 0x7Eu; c++) {
        sbc_putc(c);
        if (((c - 0x20u) & 31u) == 31u) put_crlf();
    }
    put_crlf();
}

void main(void) {
    sbc_putc(0x0Cu); /* Clear CRT */
    puts_s("========================================\r\n");
#ifdef CPM_COM
    puts_s("  JES-01 Z80 MONITOR (CP/M 2.2 .COM)\r\n");
    puts_s("  Z84C00 4.00 MHz | TPA $0100-$D3FF\r\n");
    puts_s("========================================\r\n");
    puts_s("Type H for help, D 0100, or Q for A>.\r\n\r\n");
#else
    puts_s("  JES-01 Z80 SBC MONITOR v1.0 (MIT)\r\n");
    puts_s("  Z84C00 4.00 MHz | 56 KB Flat RAM\r\n");
    puts_s("  8251 ($00/$01) + IM 1 RX Interrupts\r\n");
    puts_s("========================================\r\n");
    puts_s("Type H for help (e.g. D 0000, M, A).\r\n\r\n");
#endif

    for (;;) {
        puts_s("Z80> ");
        if (read_line() == 0u) continue;
        const char *p = skip_ws(g_line);
        char cmd = *p;
        if (cmd >= 'a' && cmd <= 'z') cmd = (char)(cmd - 32);
        if (cmd == '\0') continue;
        p++;

        switch (cmd) {
            case 'H':
            case '?':
                cmd_help();
                break;
            case 'D':
                cmd_dump(p);
                break;
            case 'E':
                cmd_enter(p);
                break;
            case 'F':
                cmd_fill(p);
                break;
            case 'G': {
                uint16_t addr = 0u;
                if (!parse_hex(&p, &addr)) {
                    puts_s("Usage: G XXXX\r\n");
                } else {
                    puts_s("Calling $");
                    put_hex16(addr);
                    puts_s("...\r\n");
                    sbc_call_addr(addr);
                    puts_s("\r\nReturned.\r\n");
                }
                break;
            }
            case 'M':
                cmd_memtest();
                break;
            case 'A':
                cmd_ascii();
                break;
            case 'C':
                sbc_putc(0x0Cu);
                break;
#ifdef CPM_COM
            case 'Q':
                cpm_exit();
                break;
#endif
            default:
                puts_s("?Unknown command. Type H for help.\r\n");
                break;
        }
    }
}
