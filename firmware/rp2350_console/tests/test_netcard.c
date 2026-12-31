/* The network card of Micronix, through its two ports as the driver uses them */
#include "jes_micronix.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)

enum { RECV, OPEN, CLOSE, BIND, CONNECT, LISTEN, SEND, STATUS, JOIN, GETCONF, SETCONF, ACCEPT, SOCKSTAT };
enum { ACK = 0x80, DATA, EVENT };

static jes_micronix_t m;
static uint8_t ram[JES_MNX_MEM_SIZE + 64u];
static uint32_t seed = 1u;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }

static bool no_disk(void *u, bool w, uint32_t s, uint8_t *b) { (void)u; (void)w; (void)s; (void)b; return false; }
static void no_tx(void *u, unsigned l, uint8_t c) { (void)u; (void)l; (void)c; }
static int  no_rx(void *u, unsigned l) { (void)u; (void)l; return -1; }

static uint8_t status(void) { return jes_mnx_in(&m, 0x61u); }

static struct { uint8_t type, socket; uint32_t len; uint8_t p[1024]; } got;

static bool take(void) {
    CHECK(((status() & 1u) != 0u) == ((m.pic.irr & 4u) != 0u), "the interrupt line does not follow the card");
    if (!(status() & 1u)) return false;
    got.type    = jes_mnx_in(&m, 0x60u);
    got.socket  = jes_mnx_in(&m, 0x60u);
    got.len     = jes_mnx_in(&m, 0x60u);
    got.len    |= (uint32_t)jes_mnx_in(&m, 0x60u) << 8;
    CHECK(got.type >= ACK && got.type <= EVENT && got.len <= 1024u, "not a frame: type %02X, %u bytes", got.type, got.len);
    for (uint32_t i = 0; i < got.len; i++) {
        CHECK(status() & 1u, "a frame is cut short");
        got.p[i] = jes_mnx_in(&m, 0x60u);
    }
    return true;
}

static void put(uint8_t type, uint8_t socket, const void *p, uint32_t len) {
    const uint8_t head[4] = { type, socket, (uint8_t)len, (uint8_t)(len >> 8) };
    for (uint32_t i = 0; i < 4u; i++) jes_mnx_out(&m, 0x60u, head[i]);
    for (uint32_t i = 0; i < len; i++) jes_mnx_out(&m, 0x60u, ((const uint8_t *)p)[i]);
}

static void expect(uint8_t type, uint8_t socket, const char *bytes, uint32_t len, const char *what) {
    CHECK(take(), "%s: no answer", what);
    CHECK(got.type == type && got.socket == socket && got.len == len && memcmp(got.p, bytes, len) == 0,
          "%s: got type %02X socket %u length %u first %02X", what, got.type, got.socket, got.len, got.p[0]);
}
static void quiet(const char *what) { CHECK(!take(), "%s: a frame too many, type %02X socket %u", what, got.type, got.socket); }

static void test_session(void) {
    CHECK(status() == 2u, "status after the start");
    CHECK(jes_mnx_in(&m, 0x60u) == 0u && status() == 2u, "an empty card gives something");
    CHECK(jes_mnx_in(&m, 0x62u) == 0xFFu, "port 62");
    put(STATUS, 0u, NULL, 0u);
    expect(ACK, 0u, "\0\0\0\0\0", 5u, "status of a closed socket");
    put(JOIN, 0xFFu, NULL, 0u);
    expect(ACK, 0xFFu, "\x7F\0\0\1", 4u, "join");
    CHECK(status() == 6u, "status after join");

    /* A server on port 514 */
    put(LISTEN, 0u, NULL, 0u);   expect(ACK, 0u, "\1", 1u, "listen on a closed socket");
    put(OPEN, 0u, "\0", 1u);     expect(ACK, 0u, "\3", 1u, "there is no UDP");
    put(OPEN, 0u, "\1", 1u);     expect(ACK, 0u, "\0", 1u, "open");
    put(OPEN, 0u, "\1", 1u);     expect(ACK, 0u, "\2", 1u, "open twice");
    put(LISTEN, 0u, NULL, 0u);   expect(ACK, 0u, "\2", 1u, "listen without a port");
    put(BIND, 0u, "\2\2", 2u);   expect(ACK, 0u, "\0", 1u, "bind");
    put(LISTEN, 0u, NULL, 0u);   expect(ACK, 0u, "\0", 1u, "listen");
    put(LISTEN, 0u, NULL, 0u);   expect(ACK, 0u, "\0", 1u, "listen again");
    put(ACCEPT, 0u, NULL, 0u);   expect(ACK, 0u, "\7", 1u, "nobody has called");

    /* Wrong port, wrong address */
    put(OPEN, 1u, "\1", 1u);     expect(ACK, 1u, "\0", 1u, "open 1");
    put(CONNECT, 1u, "\x7F\0\0\1\2\3", 6u);
    expect(ACK, 1u, "\0", 1u, "connect"); expect(EVENT, 1u, "\3", 1u, "wrong port");
    put(CONNECT, 1u, "\x0A\1\2\3\2\2", 6u);
    expect(ACK, 1u, "\0", 1u, "connect"); expect(EVENT, 1u, "\3", 1u, "wrong address");
    quiet("after the wrong address");

    /* A client */
    put(CONNECT, 1u, "\x7F\0\0\1\2\2", 6u);
    expect(ACK, 1u, "\0", 1u, "connect");
    expect(EVENT, 0u, "\1\x7F\0\0\1\x9C\x41", 7u, "the server hears of it");
    expect(EVENT, 1u, "\1\x7F\0\0\1\2\2", 7u, "the client is connected");
    put(OPEN, 2u, "\1", 1u);     expect(ACK, 2u, "\0", 1u, "open 2");
    put(CONNECT, 2u, "\x7F\0\0\1\2\2", 6u);
    expect(ACK, 2u, "\0", 1u, "connect 2"); expect(EVENT, 2u, "\3", 1u, "one is waiting already");
    put(SEND, 1u, "early", 5u);  expect(ACK, 1u, "\0", 1u, "send before accept");
    quiet("nobody has accepted");
    put(ACCEPT, 0u, NULL, 0u); /* Not socket 2: a program has it, although it was refused */
    expect(ACK, 0u, "\0\3", 2u, "accept"); expect(EVENT, 3u, "\4", 1u, "the early bytes are announced");
    put(CLOSE, 2u, NULL, 0u);    expect(ACK, 2u, "\0", 1u, "the refused one closes"); quiet("and nobody else notices");
    put(SOCKSTAT, 0xFFu, NULL, 0u);
    expect(ACK, 0xFFu, "\3\2\2\0\0\0\0\0\0" "\5\x9C\x41\x7F\0\0\1\2\2" "\5\2\2\x7F\0\0\1\x9C\x41", 27u, "netstat");

    /* Data, in pieces */
    put(SEND, 1u, "bird", 4u);   expect(ACK, 1u, "\0", 1u, "send"); quiet("one event until the next read");
    put(STATUS, 3u, NULL, 0u);   expect(ACK, 3u, "\5\x9\0\0\0", 5u, "status");
    put(RECV, 3u, "\6\0", 2u);   expect(DATA, 3u, "earlyb", 6u, "read"); expect(EVENT, 3u, "\4", 1u, "there is more");
    put(RECV, 3u, "\x80\0", 2u); expect(DATA, 3u, "ird", 3u, "read the rest"); quiet("all is read");
    put(RECV, 3u, "\x80\0", 2u); expect(ACK, 3u, "\7", 1u, "nothing yet");

    /* The client closes: first the data, then the end */
    put(SEND, 1u, "bye", 3u);    expect(ACK, 1u, "\0", 1u, "send"); expect(EVENT, 3u, "\4", 1u, "ready");
    put(CLOSE, 1u, NULL, 0u);    expect(ACK, 1u, "\0", 1u, "close"); quiet("the event is out already");
    put(RECV, 3u, "\x80\0", 2u); expect(DATA, 3u, "bye", 3u, "the last bytes"); expect(EVENT, 3u, "\4", 1u, "and the end");
    put(RECV, 3u, "\x80\0", 2u); expect(ACK, 3u, "\6", 1u, "closed");
    put(SEND, 3u, "x", 1u);      expect(ACK, 3u, "\6", 1u, "send to nobody");
    put(CLOSE, 3u, NULL, 0u);    expect(ACK, 3u, "\0", 1u, "close");

    /* What does not exist */
    put(OPEN, 8u, "\1", 1u);     expect(ACK, 8u, "\1", 1u, "socket 8");
    put(13u, 0u, NULL, 0u);      expect(ACK, 0u, "\2", 1u, "command 13");
    put(CONNECT, 1u, "\x7F", 1u); expect(ACK, 1u, "\2", 1u, "half an address");
    static const uint8_t big[9000];
    put(SEND, 1u, big, sizeof(big)); expect(ACK, 1u, "\3", 1u, "a frame that is too long");
    put(STATUS, 1u, NULL, 0u);   expect(ACK, 1u, "\0\0\0\0\0", 5u, "and the next one is understood");

    /* netconf */
    put(GETCONF, 0xFFu, NULL, 0u); expect(ACK, 0xFFu, "\0\0", 2u, "no name yet");
    put(SETCONF, 0xFFu, "\0\0", 2u); expect(ACK, 0xFFu, "\2", 1u, "a name without letters");
    put(SETCONF, 0xFFu, "\4home\3abc", 9u); expect(ACK, 0xFFu, "\0", 1u, "netconf");
    jes_mnx_reset(&m);
    CHECK(status() == 2u, "status after a reset");
    put(GETCONF, 0xFFu, NULL, 0u); expect(ACK, 0xFFu, "\4home\3abc", 9u, "the name outlives a reset");
    put(SOCKSTAT, 0xFFu, NULL, 0u); expect(ACK, 0xFFu, "", 0u, "the sockets do not");
}

/* A buffer that is full, a connection that ends without a word, and a computer that does not read */
static void test_limits(void) {
    static const uint8_t block[1024];
    jes_mnx_reset(&m);
    put(OPEN, 0u, "\1", 1u); put(BIND, 0u, "\0\7", 2u); put(LISTEN, 0u, NULL, 0u);
    put(OPEN, 1u, "\1", 1u); put(CONNECT, 1u, "\x7F\0\0\1\0\7", 6u); put(ACCEPT, 0u, NULL, 0u);
    while (take()) { }
    CHECK(m.net.socket[1].state == 5u && m.net.socket[2].state == 5u, "not connected");
    for (uint32_t i = 0; i < JES_NET_BUFFER / 1024u; i++) {
        put(SEND, 1u, block, 1024u); expect(ACK, 1u, "\0", 1u, "fill the buffer");
        if (i == 0u) expect(EVENT, 2u, "\4", 1u, "ready");
    }
    put(SEND, 1u, "x", 1u);      expect(ACK, 1u, "\3", 1u, "one byte too many");
    put(RECV, 2u, "\1\0", 2u);   expect(DATA, 2u, "", 1u, "make room"); expect(EVENT, 2u, "\4", 1u, "there is more");
    put(SEND, 1u, "x", 1u);      expect(ACK, 1u, "\0", 1u, "now it fits");
    put(CLOSE, 2u, NULL, 0u);    expect(EVENT, 1u, "\4", 1u, "closed with bytes unread"); expect(ACK, 2u, "\0", 1u, "close");
    put(RECV, 1u, "\1\0", 2u);   expect(ACK, 1u, "\6", 1u, "the other side hears of it");

    jes_mnx_reset(&m);
    put(OPEN, 0u, "\1", 1u); put(BIND, 0u, "\0\7", 2u); put(LISTEN, 0u, NULL, 0u);
    put(OPEN, 1u, "\1", 1u); put(CONNECT, 1u, "\x7F\0\0\1\0\7", 6u); put(ACCEPT, 0u, NULL, 0u);
    while (take()) { }
    put(CLOSE, 2u, NULL, 0u);
    expect(EVENT, 1u, "\4", 1u, "the end is announced"); expect(ACK, 2u, "\0", 1u, "close");

    uint32_t frames = 0u;
    for (uint32_t i = 0; i < 2000u; i++) put(STATUS, 3u, NULL, 0u);
    while (take()) {
        CHECK(got.type == ACK && got.socket == 3u && got.len == 5u, "a damaged frame");
        frames++;
    }
    CHECK(frames == JES_NET_FIFO / 9u, "%u whole frames", frames);
}

/* The line stays on until all is read, also when the interrupt was taken */
static void test_interrupt(void) {
    jes_mnx_reset(&m);
    m.trap_left = 0u; /* The start is over */
    jes_mnx_out(&m, 0x4Fu, 0u);
    jes_mnx_out(&m, 0x4Cu, 0x1Fu); jes_mnx_out(&m, 0x4Du, 0x04u); jes_mnx_out(&m, 0x4Du, 0x0Du); jes_mnx_out(&m, 0x4Du, 0x00u);
    CHECK(!m.int_line, "an interrupt from an empty card");
    put(STATUS, 0u, NULL, 0u);
    CHECK(m.int_line, "no interrupt");
    CHECK(jes_mnx_int_ack(&m) == 0xCDu, "not a CALL");
    jes_mnx_took(&m, 0u, false); jes_mnx_took(&m, 0u, false);
    CHECK((m.pic.irr & 4u) != 0u, "the line went off before the card was read");
    jes_mnx_out(&m, 0x4Cu, 0x1Fu); jes_mnx_out(&m, 0x4Du, 0x04u); jes_mnx_out(&m, 0x4Du, 0x0Du);
    CHECK((m.pic.irr & 4u) != 0u, "the line went off when the controller was set up again");
    jes_mnx_out(&m, 0x4Cu, 0x0Cu); /* Asked instead of interrupted */
    CHECK(jes_mnx_in(&m, 0x4Cu) == 0x82u && (m.pic.irr & 4u) != 0u, "the line went off when the controller was asked");
    CHECK(take(), "no answer");
    CHECK((m.pic.irr & 4u) == 0u && status() == 2u, "the line stays on");
}

/* Random commands. Nothing may be lost, mixed up or written past the memory, and the card must always answer. */
static void test_random(uint32_t rounds) {
    static struct { uint32_t sent, read; } way[JES_NET_ENDS];
    uint32_t moved = 0u, refused = 0u, accepted = 0u;
    jes_mnx_reset(&m);
    for (uint32_t r = 0; r < rounds; r++) {
        uint8_t p[1100];
        const uint8_t s = (uint8_t)(rnd() % 8u);
        uint8_t type = (uint8_t)(rnd() % 14u);
        if (rnd() % 3u == 0u) type = (rnd() & 1u) ? SEND : RECV;
        if (type == CLOSE && rnd() % 4u != 0u) type = ACCEPT;
        uint32_t len = 0u;
        const jes_net_socket_t *me = &m.net.socket[s];
        const uint8_t e = me->end, peer = (me->state == 5u) ? m.net.end[e].peer : JES_NET_NONE;
        switch (type) {
            case OPEN:    p[0] = (rnd() % 8u) != 0u; len = 1u; break;
            case BIND:    p[0] = 0u; p[1] = (uint8_t)(1u + rnd() % 3u); len = 2u; break;
            case CONNECT: memcpy(p, "\x7F\0\0\1\0", 5); p[5] = (uint8_t)(1u + rnd() % 3u); len = 6u; break;
            case RECV:    p[0] = (uint8_t)rnd(); p[1] = (uint8_t)(rnd() % 5u); len = 2u; break;
            case SEND:
                len = rnd() % 1025u;
                for (uint32_t i = 0; i < len; i++) p[i] = (uint8_t)((peer == JES_NET_NONE ? 0u : way[peer].sent + i) * 7u + peer);
                break;
            case SETCONF: for (uint32_t i = 0; i < 40u; i++) p[i] = (uint8_t)(rnd() % 40u); len = rnd() % 41u; break;
            default: break;
        }
        put(type, s, p, len);
        bool answer = false;
        while (take()) {
            if (got.type != EVENT) {
                CHECK(!answer, "two answers to command %u", type);
                answer = true;
                if (type == SEND && got.p[0] == 0u) way[peer].sent += len;
                if (type == SEND && got.p[0] == 3u) refused++;
                if (type == ACCEPT && got.p[0] == 0u) accepted++;
                if (got.type == DATA) {
                    CHECK(type == RECV && got.socket == s && got.len != 0u, "data that nobody asked for");
                    for (uint32_t i = 0; i < got.len; i++) {
                        CHECK(got.p[i] == (uint8_t)((way[e].read + i) * 7u + e), "wrong byte at %u of end %u", way[e].read + i, e);
                    }
                    way[e].read += got.len;
                    moved += got.len;
                } else if (type == RECV && got.p[0] == 6u) {
                    CHECK(way[e].read == way[e].sent, "closed with %u bytes unread", way[e].sent - way[e].read);
                }
            }
        }
        CHECK(answer, "no answer to command %u", type);
        for (uint32_t i = 0; i < JES_NET_ENDS; i++) { /* The next connection starts at 0 */
            if (!m.net.end[i].used) way[i].sent = way[i].read = 0u;
        }
    }
    CHECK(moved > 100000u && refused > 10u && accepted > 100u, "too little happened: %u bytes, %u refused, %u accepted", moved, refused, accepted);
    printf("netcard: %u random commands, %u connections, %u bytes, %u times full\n", rounds, accepted, moved, refused);
}

int main(int argc, char **argv) {
    if (argc > 1) seed = (uint32_t)atoi(argv[1]) * 2654435761u | 1u;
    memset(ram + JES_MNX_MEM_SIZE, 0xA5, 64u);
    const jes_mnx_host_t host = { .tx = no_tx, .rx = no_rx, .disk = no_disk };
    jes_mnx_init(&m, ram, ram, &host);
    jes_mnx_reset(&m);
    test_session();
    test_limits();
    test_interrupt();
    test_random(400000u);
    for (uint32_t i = 0; i < 64u; i++) CHECK(ram[JES_MNX_MEM_SIZE + i] == 0xA5u, "written past the memory");
    printf("netcard: all checks passed\n");
    return 0;
}
