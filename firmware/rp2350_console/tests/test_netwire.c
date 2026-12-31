/* The network card and its wire against an imitation of the relay, with a clock of its own: delays, lost frames, slow programs */
#include "fake_relay.h"

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)

enum { RECV, OPEN, CLOSE, BIND, CONNECT, LISTEN, SEND, ACCEPT = 11, PING = 0x20, PONG, FIND, FOUND };
enum { ACK = 0x80, DATA, EVENT };
enum { EV_OPEN = 1, EV_FAILED = 3 };

static jes_netcard_t card;
static jes_netwire_t wire;
static fake_relay_t  relay;
static uint8_t  mem[JES_NET_MEM_SIZE + 64u];
static uint8_t  page[300000];
static uint32_t now, began, start = 1u;
static uint8_t  event_of[8];
static struct { uint8_t type, socket; uint32_t len; uint8_t p[1024]; } got;

static bool frame(void) {
    if (!(jes_net_status(&card) & 1u)) return false;
    got.type   = jes_net_read(&card);
    got.socket = jes_net_read(&card);
    got.len    = jes_net_read(&card);
    got.len   |= (uint32_t)jes_net_read(&card) << 8;
    CHECK(got.len <= 1024u, "not a frame");
    for (uint32_t i = 0; i < got.len; i++) got.p[i] = jes_net_read(&card);
    return true;
}
static void note(void) { if (got.type == EVENT && got.p[0] != 4u && got.socket < 8u) event_of[got.socket] = got.p[0]; }

static void command(uint8_t type, uint8_t socket, const void *p, uint32_t len) {
    const uint8_t head[4] = { type, socket, (uint8_t)len, (uint8_t)(len >> 8) };
    for (uint32_t i = 0; i < 4u; i++) jes_net_write(&card, head[i]);
    for (uint32_t i = 0; i < len; i++) jes_net_write(&card, ((const uint8_t *)p)[i]);
    do { CHECK(frame(), "command %02X: no answer", type); note(); } while (got.type == EVENT);
    CHECK(got.socket == socket, "command %02X: answer for socket %u", type, got.socket);
}

static void tick(uint32_t us) {
    now += us;
    jes_wire_poll(&wire, now);
    fr_run(&relay, &wire, now);
    while (frame()) note();
}

static void fresh(uint32_t delay_us, uint32_t loss, uint32_t page_len) {
    memset(mem + JES_NET_MEM_SIZE, 0xA5, 64u);
    memset(&relay, 0, sizeof(relay));
    memset(event_of, 0, sizeof(event_of));
    relay.delay_us = delay_us;
    relay.loss     = loss;
    relay.seed     = start * 77u + delay_us + loss;
    relay.page     = page;
    relay.page_len = page_len;
    began = now = (began & 1u) ? start * 0x1234568u : 0xFFFF8001u - start * 0x1000u; /* Every other run goes past the end of the clock */
    jes_net_init(&card, mem);
    jes_wire_init(&wire, &card);
    jes_wire_poll(&wire, now);
}

static uint32_t in_use(void) {
    uint32_t n = 0u;
    for (uint32_t i = 0; i < JES_WIRE_CONNS; i++) n += wire.conn[i].state != 0u;
    return n;
}

static void dial(uint8_t s, uint8_t port) {
    const uint8_t to[6] = { 93, 184, 216, 34, 0, port };
    command(OPEN, s, "\1", 1u);
    CHECK(got.p[0] == 0u, "open: %u", got.p[0]);
    event_of[s] = 0u;
    command(CONNECT, s, to, 6u);
    CHECK(got.p[0] == 0u, "connect: %u", got.p[0]);
}
static uint8_t answer(uint8_t s) {
    for (uint32_t i = 0; i < 30000u && event_of[s] == 0u; i++) tick(1000u);
    return event_of[s];
}
static void hang_up(uint8_t s) { command(CLOSE, s, NULL, 0u); }

static void all_done(const char *what) {
    for (uint32_t i = 0; i < 40000u && (in_use() != 0u || jes_wire_wanted(&wire)); i++) tick(1000u);
    CHECK(in_use() == 0u, "%s: %u connections are left", what, in_use());
    CHECK(!jes_wire_wanted(&wire), "%s: the wire still wants the relay", what);
    CHECK(relay.bad == 0u, "%s: %u frames that no network would take", what, relay.bad);
    for (uint32_t i = 0; i < 64u; i++) CHECK(mem[JES_NET_MEM_SIZE + i] == 0xA5u, "%s: written past the memory", what);
}

/* A program that writes `out` bytes, reads until the end, and takes `pause` us between two commands */
typedef struct { uint8_t s, port; uint32_t out, sent, in; bool ended, shut; } prog_t;
static void step(prog_t *p) {
    static const char k_ask[] = "GET / HTTP/1.0\r\n\r\n";
    if (p->port == 80u && p->sent == 0u) {
        command(SEND, p->s, k_ask, sizeof(k_ask) - 1u);
        CHECK(got.p[0] == 0u, "send the question: %u", got.p[0]);
        p->sent = 1u;
    } else if (p->port != 80u && p->sent < p->out) {
        const uint32_t n = (p->out - p->sent > 700u) ? 700u : p->out - p->sent;
        command(SEND, p->s, page + p->sent, n);
        CHECK(got.p[0] == 0u || got.p[0] == 3u, "send: %u after %u bytes", got.p[0], p->sent);
        if (got.p[0] == 0u) p->sent += n;
    }
    command(RECV, p->s, "\0\2", 2u);
    if (got.type == DATA) {
        CHECK(memcmp(got.p, page + p->in, got.len) == 0, "port %u: wrong bytes at %u", p->port, p->in);
        p->in += got.len;
    } else {
        CHECK(got.p[0] == 6u || got.p[0] == 7u, "read: %u", got.p[0]);
        p->ended = got.p[0] == 6u;
    }
}

static bool     greedy;    /* For the next fetch */
static uint32_t rest_at;   /* After this many bytes the program does nothing for 20 seconds */
static void fetch(uint32_t delay_us, uint32_t loss, uint32_t len, uint8_t port, uint32_t pause) {
    char what[96];
    snprintf(what, sizeof(what), "%u bytes from port %u, delay %u, loss %u, pause %u", len, port, delay_us, loss, pause);
    fresh(delay_us, loss, len);
    relay.greedy = greedy;
    dial(0u, port);
    CHECK(answer(0u) == EV_OPEN, "%s: no connection", what);
    prog_t p = { .s = 0u, .port = port };
    for (uint32_t i = 0, rested = 0; i < 400000u && !p.ended; i++) {
        step(&p);
        tick(pause);
        if (rest_at && !rested && p.in >= rest_at) {
            for (rested = 1u; rested < 20000u; rested++) tick(1000u);
            do step(&p); while (got.type == DATA); /* And then it reads faster than the wire can fill */
        }
    }
    CHECK(p.ended && p.in == len, "%s: got %u, %s", what, p.in, p.ended ? "ended" : "no end");
    CHECK(relay.gave_up == 0u, "%s: the relay gave up", what);
    hang_up(0u);
    all_done(what);
}

static void echo(uint32_t delay_us, uint32_t loss, uint32_t len) {
    fresh(delay_us, loss, 0u);
    dial(3u, 7u);
    CHECK(answer(3u) == EV_OPEN, "echo: no connection");
    prog_t p = { .s = 3u, .port = 7u, .out = len };
    for (uint32_t i = 0; i < 400000u && p.in < len; i++) {
        if (p.sent - p.in > 4000u) p.out = p.sent; else p.out = len; /* The imitation keeps 8 KB */
        step(&p);
        CHECK(!p.ended, "echo: ended after %u of %u", p.in, len);
        tick(1500u);
    }
    CHECK(p.in == len, "echo: %u of %u came back (delay %u, loss %u)", p.in, len, delay_us, loss);
    hang_up(3u);
    all_done("echo");
}

static void upload(uint32_t delay_us, uint32_t loss, uint32_t len, uint32_t relay_room) {
    fresh(delay_us, loss, 0u);
    relay.room = relay_room;
    dial(0u, 9u);
    CHECK(answer(0u) == EV_OPEN, "upload: no connection");
    prog_t p = { .s = 0u, .port = 9u, .out = len };
    for (uint32_t i = 0; i < 400000u && p.sent < len; i++) { step(&p); tick(1500u); }
    CHECK(p.sent == len, "upload: only %u of %u", p.sent, len);
    hang_up(0u); /* What is left goes out before the end */
    all_done("upload");
    uint32_t sum = 0u;
    for (uint32_t i = 0; i < len; i++) sum = sum * 31u + page[i];
    CHECK(relay.frames < 100u + len / 20u, "upload: %u frames for %u bytes", relay.frames, len);
    CHECK(relay.taken == len && relay.sum == sum, "upload: %u of %u arrived (delay %u, loss %u)", relay.taken, len, delay_us, loss);
}

static void test_refusals(void) {
    fresh(20000u, 0u, 10u);
    dial(0u, 81u);
    CHECK(answer(0u) == EV_FAILED && now - began < 100000u, "a refusal must come at once");
    hang_up(0u);
    dial(0u, 82u); /* Nobody there */
    CHECK(answer(0u) == EV_FAILED && now - began > 12000000u, "silence: event %u", event_of[0]);
    hang_up(0u);
    dial(0u, 82u); /* The program does not wait for it */
    hang_up(0u);
    all_done("hang up while calling");
    dial(0u, 83u);
    CHECK(answer(0u) == EV_OPEN, "port 83");
    prog_t p = { .s = 0u, .port = 83u };
    for (uint32_t i = 0; i < 1000u && !p.ended; i++) { step(&p); tick(1000u); }
    CHECK(p.ended && p.in == 0u, "an end without bytes");
    hang_up(0u);
    all_done("refusals");
}

static void test_many(void) {
    fresh(15000u, 0u, 60000u);
    prog_t p[8];
    for (uint8_t s = 0; s < 8u; s++) { p[s] = (prog_t){ .s = s, .port = (s & 1u) ? 19u : 80u }; dial(s, p[s].port); }
    uint32_t left = 8u;
    for (uint32_t i = 0; i < 100000u && left; i++) {
        for (uint8_t s = 0; s < 8u; s++) {
            if (event_of[s] != EV_OPEN || p[s].shut) continue;
            step(&p[s]);
            if (p[s].ended) { CHECK(p[s].in == 60000u, "socket %u: %u bytes", s, p[s].in); p[s].shut = true; hang_up(s); left--; }
        }
        tick(1000u);
    }
    CHECK(left == 0u, "%u of 8 connections did not end", left);
    all_done("eight at once");
    for (uint32_t i = 0; i < 60u; i++) { dial(0u, 83u); CHECK(answer(0u) == EV_OPEN, "call %u", i); hang_up(0u); tick(1000u); }
    all_done("sixty calls");
}

/* The program leaves in the middle: the relay hears of it, and nothing stays behind */
static void test_leaving(void) {
    fresh(20000u, 0u, 200000u);
    dial(0u, 19u);
    CHECK(answer(0u) == EV_OPEN, "leaving");
    for (uint32_t i = 0; i < 200u; i++) tick(1000u);
    hang_up(0u);
    all_done("leaving");
    for (uint32_t i = 0; i < FR_FLOWS; i++) CHECK(!relay.flow[i].used, "the relay still has the connection");
}

static void test_down(void) {
    fresh(20000u, 0u, 200000u);
    dial(0u, 19u); CHECK(answer(0u) == EV_OPEN, "down");
    dial(1u, 82u);
    for (uint32_t i = 0; i < 100u; i++) tick(1000u);
    command(PING, 0xFFu, "\1\2\3\4", 4u);
    command(FIND, 0xFFu, "a.b", 3u);
    jes_wire_down(&wire);
    memset(relay.flow, 0, sizeof(relay.flow));
    relay.count = 0u;
    CHECK(!jes_wire_wanted(&wire), "down: the wire still wants the relay");
    tick(1000u);
    CHECK(event_of[1] == EV_FAILED, "down: a call must fail, event %u", event_of[1]);
    prog_t p = { .s = 0u, .port = 19u };
    for (uint32_t i = 0; i < 1000u && !p.ended; i++) { step(&p); tick(1000u); }
    CHECK(p.ended && p.in != 0u, "down: what had come must still be read, then the end");
    command(FOUND, 0xFFu, NULL, 0u);
    CHECK(got.p[0] == 3u, "down: find says %u", got.p[0]);
    hang_up(0u);
    hang_up(1u);
    all_done("down");
}

static uint8_t find(const char *name) {
    command(FIND, 0xFFu, name, (uint32_t)strlen(name));
    for (uint32_t i = 0; i < 40000u; i++) {
        command(FOUND, 0xFFu, NULL, 0u);
        CHECK(got.len == 5u, "found: %u bytes", got.len);
        if (got.p[0] != 0u) return got.p[0];
        tick(1000u);
    }
    return 0u;
}
static void test_ping_and_names(void) {
    fresh(40000u, 0u, 0u);
    command(PING, 0xFFu, "\1\2\3\4", 4u);
    CHECK(got.p[0] == 0u, "ping: %u", got.p[0]);
    command(PONG, 0xFFu, NULL, 0u);
    CHECK(got.len == 4u && got.p[0] == 0u, "an answer before there can be one");
    for (uint32_t i = 0; i < 60u; i++) tick(1000u);
    command(PONG, 0xFFu, NULL, 0u);
    const uint32_t ms = got.p[1] | (uint32_t)got.p[2] << 8;
    CHECK(got.p[0] == 1u && ms >= 40u && ms <= 43u && got.p[3] == 56u, "pong: %u, %u ms, ttl %u", got.p[0], ms, got.p[3]);
    command(PING, 0xFFu, "\1\2\3\x63", 4u);
    for (uint32_t i = 0; i < 3000u; i++) tick(1000u);
    command(PONG, 0xFFu, NULL, 0u);
    CHECK(got.p[0] == 0u, "an answer from nobody");

    CHECK(find("example.com") == 1u && memcmp(got.p + 1, k_fr_ip, 4) == 0, "example.com");
    CHECK(find("jes.quest.") == 1u, "a dot at the end");
    CHECK(find("xyz.abc") == 2u, "a name that does not exist");
    const uint32_t before = relay.names;
    CHECK(find("a..b") == 2u && find(".a") == 2u && find(".") == 2u, "names that can not be");
    char longest[140];
    memset(longest, 'a', sizeof(longest));
    longest[64] = 0;
    CHECK(find(longest) == 2u, "a part of 64 letters");
    for (uint32_t i = 60u; i < 139u; i += 60u) longest[i] = '.';
    longest[64] = 'a'; longest[139] = 0;
    CHECK(find(longest) == 2u && relay.names == before, "a name that is too long");
    CHECK(find("quiet.abc") == 3u && relay.names == before + 5u, "nobody answers: %u questions", relay.names - before);
    all_done("ping and names");
}

/* Frames cut short or damaged must not do more than get lost */
static void test_damage(void) {
    fresh(3000u, 0u, 100000u);
    uint32_t seen = 0u;
    for (uint32_t round = 0; round < 40u; round++) {
        dial(0u, 19u);
        dial(1u, 7u);
        command(FIND, 0xFFu, "a.b", 3u);
        command(PING, 0xFFu, "\1\2\3\4", 4u);
        for (uint32_t i = 0; i < 60u; i++) {
            for (uint32_t k = 0; k < relay.count; k++) {
                uint32_t q = (relay.head + k) % FR_QUEUE;
                uint8_t *f = malloc(relay.q[q].len); /* So that the sanitizer sees a read past the end */
                const uint32_t len = fr_rand(&relay) % (relay.q[q].len + 1u);
                uint8_t *cut = realloc(f, len ? len : 1u);
                CHECK(cut, "no memory");
                memcpy(cut, relay.q[q].p, len);
                for (uint32_t n = fr_rand(&relay) % 4u; n && len > 15u; n--) cut[15u + fr_rand(&relay) % (len - 15u < 60u ? len - 15u : 60u)] = (uint8_t)fr_rand(&relay);
                jes_wire_give(&wire, cut, len);
                free(cut);
                seen++;
            }
            command(RECV, 0u, "\0\4", 2u);
            command(SEND, 1u, page, 100u);
            tick(1000u);
        }
        hang_up(0u);
        hang_up(1u);
        for (uint32_t i = 0; i < 50u; i++) tick(1000u);
    }
    CHECK(seen > 5000u, "only %u damaged frames", seen);
    relay.bad = 0u; /* It answers what it was told */
    all_done("damage");
}

/* Gives a frame that ends where the memory ends, so that the sanitizer sees a read past it. The length in it is made to fit. */
static void give_exact(const uint8_t *p, uint32_t len) {
    uint8_t *f = malloc(len);
    CHECK(f, "no memory");
    memcpy(f, p, len);
    if (len > 18u) fr_put16(f + 17, len - 15u);
    jes_wire_give(&wire, f, len);
    free(f);
}

static void test_cut_frames(void) {
    uint8_t  p[1600];
    uint32_t full = 100u;
    for (uint32_t len = 1u; len <= full; len++) { /* The answer to a question about a name, one byte longer each time */
        fresh(1000u, 0u, 0u);
        command(FIND, 0xFFu, "a.b", 3u);
        for (uint32_t n; (n = jes_wire_take(&wire, p)) != 0u;) fr_frame(&relay, p, n);
        CHECK(relay.count == 1u, "no answer to cut");
        full = 15u + fr16(relay.q[relay.head].p + 17);
        give_exact(relay.q[relay.head].p, len);
        command(FOUND, 0xFFu, NULL, 0u);
        CHECK((got.p[0] == 1u) == (len == full), "%u of %u bytes of an answer: %u", len, full, got.p[0]);
    }
    fresh(1000u, 0u, 0u);
    dial(0u, 7u);
    for (uint32_t n; (n = jes_wire_take(&wire, p)) != 0u;) fr_frame(&relay, p, n);
    memcpy(p, relay.q[relay.head].p, 55u);
    p[46] ^= 1u; /* It confirms something that we did not send */
    give_exact(p, 55u);
    tick(100u);
    CHECK(event_of[0] == 0u, "a wrong answer to our call");
    CHECK(answer(0u) == EV_OPEN, "the right answer to our call");
    for (uint32_t head = 0u; head < 16u; head++) {
        const uint32_t before = wire.conn[0].rcv;
        fr_put32(p + 39, before);
        p[47] = (uint8_t)(head << 4);
        p[48] = 0x18u;
        give_exact(p, 55u);
        CHECK(wire.conn[0].rcv == before, "a header of %u bytes in a segment of 20", head * 4u);
    }
    hang_up(0u);
    all_done("cut frames");
}

/* This machine is still at 127.0.0.1, and at its own address too. None of that goes to the relay. */
static void test_beside(void) {
    static const uint8_t k_here[2][6] = { { 127, 0, 0, 1, 0, 5 }, { 10, 0, 2, 15, 0, 5 } };
    for (uint32_t i = 0; i < 2u; i++) {
        fresh(1000u, 0u, 0u);
        command(OPEN, 0u, "\1", 1u);
        command(BIND, 0u, "\0\5", 2u);
        command(LISTEN, 0u, NULL, 0u);
        command(OPEN, 1u, "\1", 1u);
        command(CONNECT, 1u, k_here[i], 6u);
        CHECK(got.p[0] == 0u, "connect to ourselves: %u", got.p[0]);
        command(ACCEPT, 0u, NULL, 0u);
        CHECK(got.type == ACK && got.p[0] == 0u && got.len > 1u, "accept: %u", got.p[0]);
        const uint8_t s = got.p[1];
        command(SEND, 1u, "hello", 5u);
        command(RECV, s, "\0\1", 2u);
        CHECK(got.type == DATA && got.len == 5u && memcmp(got.p, "hello", 5) == 0, "a word to ourselves");
        for (uint32_t k = 0; k < 100u; k++) tick(1000u);
        CHECK(relay.frames == 0u && in_use() == 0u, "%u frames went to the relay", relay.frames);
    }
}

/* The reset button in the middle of a transfer */
static void test_reset(void) {
    fresh(20000u, 0u, 200000u);
    dial(0u, 19u);
    dial(1u, 7u);
    CHECK(answer(0u) == EV_OPEN && answer(1u) == EV_OPEN, "reset");
    for (uint32_t i = 0; i < 100u; i++) tick(1000u);
    jes_net_reset(&card);
    CHECK(!(jes_net_status(&card) & 1u), "reset: the card still has something to say");
    all_done("reset");
    for (uint32_t i = 0; i < FR_FLOWS; i++) CHECK(!relay.flow[i].used, "reset: the relay still has a connection");
    dial(0u, 83u);
    CHECK(answer(0u) == EV_OPEN, "a call after the reset");
    hang_up(0u);
    all_done("after the reset");
}

int main(int argc, char **argv) {
    if (argc > 1) start = (uint32_t)atoi(argv[1]);
    uint32_t x = start * 2654435761u | 1u;
    for (uint32_t i = 0; i < sizeof(page); i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; page[i] = (uint8_t)x; }
    static const uint32_t k_len[] = { 0u, 1u, 512u, 1399u, 1400u, 1401u, 2800u, 16384u, 30001u };
    for (uint32_t i = 0; i < sizeof(k_len) / sizeof(k_len[0]); i++) { fetch(20000u, 0u, k_len[i], 80u, 1000u); fetch(1000u, 0u, k_len[i], 19u, 300u); }
    fetch(30000u, 0u, 300000u, 80u, 1000u);
    fetch(150000u, 0u, 200000u, 19u, 2000u);
    fetch(20000u, 0u, 60000u, 19u, 60000u); /* Slow programs: the relay must not give up */
    fetch(20000u, 0u, 60000u, 80u, 400000u);
    for (uint32_t loss = 5u; loss < 40u; loss += 7u) { fetch(20000u, loss, 60000u, 80u, 1500u); echo(20000u, loss, 20000u); upload(20000u, loss, 30000u, 0u); }
    echo(20000u, 0u, 100000u);
    upload(20000u, 0u, 1u, 0u);
    upload(20000u, 0u, 100000u, 0u);
    upload(20000u, 0u, 30000u, 900u);
    upload(20000u, 9u, 30000u, 2000u);
    for (rest_at = 1u; rest_at < 20000u; rest_at += 4500u) {
        fetch(20000u, 0u, 20000u, 80u, 1000u);
        fetch(20000u, 0u, 100000u, 19u, 1000u);
    }
    greedy = true;
    /* Lost frames and a long rest are not tried together: the real relay sits behind a WebSocket, which loses nothing */
    for (rest_at = 1u; rest_at < 2000u; rest_at += 600u) { fetch(20000u, 0u, 60000u, 80u, 1500u); fetch(20000u, 0u, 5000u, 19u, 1500u); }
    rest_at = 0u;
    for (uint32_t loss = 0u; loss < 24u; loss += 6u) { fetch(20000u, loss, 60000u, 80u, 1500u); fetch(20000u, loss, 5000u, 19u, 1500u); }
    greedy  = false;
    rest_at = 0u;
    test_refusals();
    test_many();
    test_leaving();
    test_down();
    test_ping_and_names();
    test_damage();
    test_cut_frames();
    test_beside();
    test_reset();
    printf("netwire: all checks passed\n");
    return 0;
}
