#include "jes_netwire.h"
#include <string.h>

enum { FREE = 0, CALLING, OPEN, CLOSING, DEAD }; /* DEAD: nothing more to send, but the card has not taken all bytes yet */

#define FIN 0x01u
#define SYN 0x02u
#define RST 0x04u
#define PSH 0x08u
#define ACK 0x10u

#define MS(x)        ((x) * 1000u)
#define RETRY        MS(3000u)
#define TRIES        5u
#define KEEP_WAITING MS(200u)
#define MIN_ROOM     (2u * JES_WIRE_MSS) /* The relay sends this much whatever we say */

static const uint8_t k_ip[4]     = { 10u, 0u, 2u, 15u };
static const uint8_t k_mac[6]    = { 0x02, 0x4A, 0x45, 0x53, 0x4D, 0x58 };
static const uint8_t k_gw_mac[6] = { 0x02, 0x4A, 0x45, 0x53, 0x00, 0xFE };

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v); }
static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t get32(const uint8_t *p) { return get16(p) << 16 | get16(p + 2); }

static uint32_t sum(uint32_t s, const uint8_t *p, uint32_t len) {
    for (uint32_t i = 0; i + 1u < len; i += 2u) s += get16(p + i);
    if (len & 1u) s += (uint32_t)p[len - 1u] << 8;
    return s;
}
static uint32_t fold(uint32_t s) {
    while (s >> 16) s = (s & 0xFFFFu) + (s >> 16);
    return ~s & 0xFFFFu;
}

/* ============================================================================
 * Frames
 * ============================================================================ */

static uint8_t *new_frame(jes_netwire_t *w) { /* The place for what follows the IP header, or NULL */
    if (w->queue_count == JES_WIRE_QUEUE) return NULL;
    return w->queue[(w->queue_head + w->queue_count) % JES_WIRE_QUEUE] + 35;
}

static void send_frame(jes_netwire_t *w, const uint8_t ip[4], uint8_t proto, uint32_t len) {
    const uint32_t q = (w->queue_head + w->queue_count) % JES_WIRE_QUEUE;
    uint8_t *f = w->queue[q], *h = f + 15;
    f[0] = 0u;
    memcpy(f + 1, k_gw_mac, 6);
    memcpy(f + 7, k_mac, 6);
    put16(f + 13, 0x0800u);
    memset(h, 0, 20);
    h[0] = 0x45u;
    put16(h + 2, 20u + len);
    put16(h + 4, ++w->ip_id);
    h[6] = 0x40u;
    h[8] = 64u;
    h[9] = proto;
    memcpy(h + 12, k_ip, 4);
    memcpy(h + 16, ip, 4);
    put16(h + 10, fold(sum(0u, h, 20u)));
    w->queue_len[q] = (uint16_t)(35u + len);
    w->queue_count++;
}

static uint32_t room(const jes_wire_conn_t *c) { return JES_WIRE_RX - c->rx_count; }

/* One TCP segment. `at` counts from the oldest byte in the buffer. */
static bool segment(jes_netwire_t *w, jes_wire_conn_t *c, uint8_t flags, uint32_t seq, uint32_t at, uint32_t len) {
    uint8_t *t = new_frame(w);
    if (!t) return false;
    const uint32_t options = (flags & SYN) ? 4u : 0u, size = 20u + options + len;
    memset(t, 0, 20u + options);
    put16(t, c->lport);
    put16(t + 2, c->port);
    put32(t + 4, seq);
    if (flags & ACK) put32(t + 8, c->acked);
    t[12] = (uint8_t)((20u + options) << 2);
    t[13] = flags;
    put16(t + 14, (room(c) >= MIN_ROOM) ? room(c) - JES_WIRE_MSS : 0u);
    if (options) { t[20] = 2u; t[21] = 4u; put16(t + 22, JES_WIRE_MSS); }
    for (uint32_t i = 0; i < len; i++) t[20u + options + i] = c->tx[(c->tx_head + at + i) % JES_WIRE_TX];
    uint32_t s = 6u + size;
    s = sum(s, k_ip, 4u);
    s = sum(s, c->ip, 4u);
    put16(t + 16, fold(sum(s, t, size)));
    send_frame(w, c->ip, 6u, size);
    if (flags & ACK) c->acked_us = w->now_us;
    return true;
}

/* ============================================================================
 * TCP
 * ============================================================================ */

static jes_wire_conn_t *of_end(jes_netwire_t *w, uint8_t end) {
    for (uint32_t i = 0; i < JES_WIRE_CONNS; i++) {
        if (w->conn[i].state != FREE && w->conn[i].end == end) return &w->conn[i];
    }
    return NULL;
}

/* Send what the relay has room for, and then the end */
static void output(jes_netwire_t *w, jes_wire_conn_t *c) {
    if ((c->state != OPEN && c->state != CLOSING) || c->fin_out) return;
    for (;;) {
        const uint32_t out = c->nxt - c->una;
        uint32_t len = c->tx_count - out;
        if (len == 0u || out >= c->window) break;
        if (len > c->window - out) len = c->window - out;
        if (len > JES_WIRE_MSS) len = JES_WIRE_MSS;
        if (!segment(w, c, ACK | PSH, c->nxt, out, len)) return;
        if (out == 0u) c->sent_us = w->now_us;
        c->nxt += len;
    }
    if (c->state == CLOSING && c->nxt - c->una == c->tx_count && segment(w, c, ACK | FIN, c->nxt, 0u, 0u)) {
        if (c->nxt == c->una) c->sent_us = w->now_us;
        c->fin_out = true;
        c->nxt++;
    }
}

/* Say what has arrived, but only if there is room for what comes after that */
static void acknowledge(jes_netwire_t *w, jes_wire_conn_t *c, bool again) {
    if (room(c) >= MIN_ROOM && c->acked != c->rcv) {
        c->acked = c->rcv;
        again    = true;
    }
    if (again) (void)segment(w, c, ACK, c->nxt, 0u, 0u);
}

/* Give the card what it has room for, and then the end */
static void deliver(jes_netwire_t *w, jes_wire_conn_t *c) {
    if (c->end == JES_NET_NONE) c->rx_count = 0u;
    while (c->rx_count != 0u) {
        const uint32_t to_wrap = JES_WIRE_RX - c->rx_head;
        const uint32_t len = jes_net_received(w->card, c->end, &c->rx[c->rx_head], (c->rx_count < to_wrap) ? c->rx_count : to_wrap);
        if (len == 0u) return;
        c->rx_head   = (c->rx_head + len) % JES_WIRE_RX;
        c->rx_count -= len;
    }
    if (c->fin_in && !c->told) {
        c->told = true;
        if (c->end != JES_NET_NONE) jes_net_ended(w->card, c->end);
    }
}

/* The other side does not answer any more */
static void lost(jes_netwire_t *w, jes_wire_conn_t *c) {
    const uint8_t end = c->end;
    if (c->state == CALLING) {
        c->state = FREE;
        if (end != JES_NET_NONE) jes_net_opened(w->card, end, false);
        return;
    }
    c->fin_in = true;
    c->state  = (end == JES_NET_NONE) ? FREE : DEAD;
    deliver(w, c);
}

static void tcp_in(jes_netwire_t *w, const uint8_t *ip, const uint8_t *t, uint32_t len) {
    const uint32_t head = (uint32_t)(t[12] >> 4) * 4u, seq = get32(t + 4), ack = get32(t + 8);
    const uint8_t  flags = t[13];
    if (head < 20u || head > len) return;
    jes_wire_conn_t *c = NULL;
    for (uint32_t i = 0; i < JES_WIRE_CONNS && !c; i++) {
        jes_wire_conn_t *x = &w->conn[i];
        if (x->state != FREE && x->state != DEAD && x->port == get16(t) && x->lport == get16(t + 2) && memcmp(x->ip, ip, 4) == 0) c = x;
    }
    if (!c) return;
    if (flags & RST) { lost(w, c); return; }

    if (c->state == CALLING) {
        if ((flags & (SYN | ACK)) != (SYN | ACK) || ack != c->nxt) return;
        c->state  = OPEN;
        c->una    = ack;
        c->window = get16(t + 14);
        c->rcv    = c->acked = seq + 1u;
        c->tries  = 0u;
        (void)segment(w, c, ACK, c->nxt, 0u, 0u);
        jes_net_opened(w->card, c->end, true);
        return;
    }
    if (flags & ACK) {
        uint32_t n = ack - c->una;
        c->window = get16(t + 14);
        if (n != 0u && n <= c->nxt - c->una) {
            c->una     = ack;
            c->sent_us = w->now_us;
            c->tries   = 0u;
            if (n > c->tx_count) n = c->tx_count; /* The rest is our FIN */
            c->tx_head   = (c->tx_head + n) % JES_WIRE_TX;
            c->tx_count -= n;
        }
        output(w, c);
    }

    t   += head;
    len -= head;
    bool again = (flags & SYN) != 0u; /* It has not heard our answer to its SYN */
    if (len != 0u) {
        if (c->end == JES_NET_NONE) { /* Nobody reads this any more */
            (void)segment(w, c, RST | ACK, c->nxt, 0u, 0u);
            c->state = FREE;
            return;
        }
        if (seq == c->rcv && !c->fin_in && len <= room(c)) {
            for (uint32_t i = 0; i < len; i++) c->rx[(c->rx_head + c->rx_count + i) % JES_WIRE_RX] = t[i];
            c->rx_count += len;
            c->rcv      += len;
        } else {
            again = true;
        }
    }
    if ((flags & FIN) && seq + len == c->rcv && !c->fin_in) {
        c->rcv++;
        c->fin_in = true;
    } else if ((flags & FIN) && c->fin_in) {
        again = true;
    }
    deliver(w, c);
    acknowledge(w, c, again);
    if (c->state == CLOSING && c->fin_in && c->fin_out && c->una == c->nxt) c->state = FREE;
}

/* ============================================================================
 * For the card
 * ============================================================================ */

static bool wire_open(void *user, uint8_t end, const uint8_t ip[4], uint16_t port, uint16_t lport) {
    jes_netwire_t *w = (jes_netwire_t *)user;
    for (uint32_t i = 0; i < JES_WIRE_CONNS; i++) { /* The relay must not take this for a connection that just ended */
        const jes_wire_conn_t *c = &w->conn[i];
        if (c->state != FREE && c->lport == lport && c->port == port && memcmp(c->ip, ip, 4) == 0) return false;
    }
    for (uint32_t i = 0; i < JES_WIRE_CONNS; i++) {
        jes_wire_conn_t *c = &w->conn[i];
        if (c->state != FREE) continue;
        memset(c, 0, offsetof(jes_wire_conn_t, tx));
        c->state = CALLING;
        c->end   = end;
        memcpy(c->ip, ip, 4);
        c->port  = port;
        c->lport = lport;
        w->seq  += 0x10001u + w->now_us;
        c->una   = w->seq;
        c->nxt   = w->seq + 1u;
        c->sent_us = w->now_us;
        (void)segment(w, c, SYN, c->una, 0u, 0u);
        return true;
    }
    return false;
}

static bool wire_send(void *user, uint8_t end, const uint8_t *p, uint32_t len) {
    jes_netwire_t   *w = (jes_netwire_t *)user;
    jes_wire_conn_t *c = of_end(w, end);
    if (!c || c->state != OPEN || c->tx_count + len > JES_WIRE_TX) return false;
    for (uint32_t i = 0; i < len; i++) c->tx[(c->tx_head + c->tx_count + i) % JES_WIRE_TX] = p[i];
    c->tx_count += len;
    output(w, c);
    return true;
}

static void wire_close(void *user, uint8_t end) {
    jes_netwire_t   *w = (jes_netwire_t *)user;
    jes_wire_conn_t *c = of_end(w, end);
    if (!c) return;
    c->end = JES_NET_NONE;
    if (c->state == OPEN && c->rx_count == 0u) {
        c->state = CLOSING;
        output(w, c);
        if (c->nxt == c->una) c->sent_us = w->now_us;
        return;
    }
    if (c->state != DEAD) (void)segment(w, c, RST | ACK, c->nxt, 0u, 0u); /* Also when there are bytes that nobody has read */
    c->state = FREE;
}

static void wire_ping(void *user, const uint8_t ip[4]) {
    jes_netwire_t *w = (jes_netwire_t *)user;
    uint8_t *p = new_frame(w);
    w->ping_here = false;
    w->ping_wait = p != NULL;
    w->ping_us   = w->now_us;
    memcpy(w->ping_ip, ip, 4);
    if (!p) return;
    memset(p, 0, 64);
    p[0] = 8u;
    put16(p + 4, 0x4A45u);
    put16(p + 6, ++w->ping_seq);
    for (uint32_t i = 8u; i < 64u; i++) p[i] = (uint8_t)i;
    put16(p + 2, fold(sum(0u, p, 64u)));
    send_frame(w, ip, 1u, 64u);
}

static bool wire_pong(void *user, uint32_t *ms, uint8_t *ttl) {
    const jes_netwire_t *w = (const jes_netwire_t *)user;
    *ms  = w->ping_here ? w->ping_ms : 0u;
    *ttl = w->ping_here ? w->ping_ttl : 0u;
    return w->ping_here;
}

/* ============================================================================
 * Names
 * ============================================================================ */

static void ask(jes_netwire_t *w) {
    static const uint8_t k_dns[4] = { 1u, 1u, 1u, 1u }; /* The relay answers whatever the address is */
    w->find_us = w->now_us;
    uint8_t *u = new_frame(w);
    if (!u) return;
    const uint32_t size = 8u + 12u + w->find_len + 4u;
    memset(u, 0, size);
    put16(u, 0xC000u + (w->find_id & 0xFFFu));
    put16(u + 2, 53u);
    put16(u + 4, size);
    put16(u + 8, w->find_id);
    u[10] = 1u; /* Please ask others */
    u[13] = 1u; /* One question: */
    memcpy(u + 20, w->find_name, w->find_len);
    u[20u + w->find_len + 1u] = 1u; /* Type A, */
    u[20u + w->find_len + 3u] = 1u; /* Internet */
    uint32_t s = 17u + size;
    s = sum(s, k_ip, 4u);
    s = sum(s, k_dns, 4u);
    s = fold(sum(s, u, size));
    put16(u + 6, s ? s : 0xFFFFu);
    send_frame(w, k_dns, 17u, size);
}

static void wire_find(void *user, const uint8_t *name, uint32_t len) {
    jes_netwire_t *w = (jes_netwire_t *)user;
    w->find_state = 2u;
    if (len != 0u && name[len - 1u] == '.') len--;
    if (len == 0u || len > JES_WIRE_NAME) return;
    uint32_t dot = 0u; /* "jes.quest" becomes 3 j e s 5 q u e s t 0 */
    for (uint32_t i = 0; i <= len; i++) {
        if (i != len && name[i] != '.') { w->find_name[i + 1u] = name[i]; continue; }
        if (i == dot || i - dot > 63u) return;
        w->find_name[dot] = (uint8_t)(i - dot);
        dot = i + 1u;
    }
    w->find_name[len + 1u] = 0u;
    w->find_len   = (uint8_t)(len + 2u);
    w->find_state = 0u;
    w->find_tries = 1u;
    w->find_id++;
    ask(w);
}

static uint8_t wire_found(void *user, uint8_t ip[4]) {
    const jes_netwire_t *w = (const jes_netwire_t *)user;
    memcpy(ip, w->find_ip, 4);
    return w->find_state;
}

static uint32_t skip_name(const uint8_t *p, uint32_t at, uint32_t len) {
    while (at < len && p[at] != 0u) {
        if (p[at] >= 0xC0u) return at + 2u; /* The rest is somewhere else */
        at += 1u + p[at];
    }
    return at + 1u;
}

static void names_in(jes_netwire_t *w, const uint8_t *p, uint32_t len) {
    if (w->find_state != 0u || w->find_len == 0u || len < 12u || get16(p) != w->find_id || !(p[2] & 0x80u)) return;
    w->find_state = 2u;
    if (p[3] & 15u) return;
    uint32_t at = 12u;
    for (uint32_t q = get16(p + 4); q != 0u && at < len; q--) at = skip_name(p, at, len) + 4u;
    for (uint32_t a = get16(p + 6); a != 0u; a--) {
        at = skip_name(p, at, len);
        if (at + 10u > len) return;
        const uint32_t type = get16(p + at), size = get16(p + at + 8u);
        at += 10u;
        if (at + size > len) return;
        if (type == 1u && size == 4u) {
            memcpy(w->find_ip, p + at, 4);
            w->find_state = 1u;
            return;
        }
        at += size;
    }
}

/* ============================================================================
 * For the player
 * ============================================================================ */

void jes_wire_init(jes_netwire_t *w, jes_netcard_t *card) {
    memset(w, 0, sizeof(*w));
    w->card = card;
    w->face = (jes_net_wire_t){ .user = w, .open = wire_open, .send = wire_send, .close = wire_close, .ping = wire_ping, .pong = wire_pong,
                                 .find = wire_find, .found = wire_found };
    memcpy(w->face.ip, k_ip, 4);
    w->find_state = 2u;
    jes_net_set_wire(card, &w->face);
}

void jes_wire_poll(jes_netwire_t *w, uint32_t now_us) {
    w->now_us = now_us;
    if (w->ping_wait && now_us - w->ping_us > MS(10000u)) w->ping_wait = false;
    if (w->find_state == 0u && now_us - w->find_us > RETRY) {
        if (w->find_tries++ < TRIES) ask(w);
        else w->find_state = 3u;
    }
    for (uint32_t i = 0; i < JES_WIRE_CONNS; i++) {
        jes_wire_conn_t *c = &w->conn[i];
        if (c->state == FREE) continue;
        deliver(w, c);
        if (c->state == DEAD) continue;
        if (c->state != CALLING) {
            acknowledge(w, c, c->acked != c->rcv && now_us - c->acked_us > KEEP_WAITING);
            output(w, c);
        }
        const bool waits = c->una != c->nxt || c->state == CLOSING;
        if (!waits || now_us - c->sent_us < RETRY) continue;
        c->sent_us = now_us;
        if (++c->tries >= TRIES) {
            (void)segment(w, c, RST | ACK, c->nxt, 0u, 0u);
            lost(w, c);
        } else if (c->state == CALLING) {
            (void)segment(w, c, SYN, c->una, 0u, 0u);
        } else if (c->una != c->nxt) { /* All of it again */
            c->nxt     = c->una;
            c->fin_out = false;
            output(w, c);
        }
    }
}

bool jes_wire_wanted(const jes_netwire_t *w) {
    if (w->queue_count != 0u || w->ping_wait || w->find_state == 0u) return true;
    for (uint32_t i = 0; i < JES_WIRE_CONNS; i++) {
        if (w->conn[i].state != FREE && w->conn[i].state != DEAD) return true;
    }
    return false;
}

void jes_wire_down(jes_netwire_t *w) {
    w->queue_count = 0u;
    w->ping_wait   = false;
    w->find_state  = (w->find_state == 0u) ? 3u : w->find_state;
    for (uint32_t i = 0; i < JES_WIRE_CONNS; i++) {
        if (w->conn[i].state != FREE && w->conn[i].state != DEAD) lost(w, &w->conn[i]);
    }
}

uint32_t jes_wire_take(jes_netwire_t *w, uint8_t *out) {
    if (w->queue_count == 0u) return 0u;
    const uint32_t len = w->queue_len[w->queue_head];
    memcpy(out, w->queue[w->queue_head], len);
    w->queue_head = (w->queue_head + 1u) % JES_WIRE_QUEUE;
    w->queue_count--;
    return len;
}

void jes_wire_give(jes_netwire_t *w, const uint8_t *p, uint32_t len) {
    if (len < 35u || get16(p + 13) != 0x0800u) return;
    const uint8_t *h = p + 15;
    const uint32_t head = (h[0] & 15u) * 4u, size = get16(h + 2);
    if (h[0] >> 4 != 4u || head < 20u || size < head || size > len - 15u || memcmp(h + 16, k_ip, 4) != 0) return;
    const uint8_t *d = h + head;
    const uint32_t n = size - head;
    if (h[9] == 6u && n >= 20u) {
        tcp_in(w, h + 12, d, n);
    } else if (h[9] == 17u && n >= 8u && get16(d) == 53u) {
        names_in(w, d + 8, n - 8u);
    } else if (h[9] == 1u && n >= 8u && d[0] == 0u && get16(d + 4) == 0x4A45u && get16(d + 6) == w->ping_seq && w->ping_wait) {
        w->ping_wait = false;
        w->ping_here = true;
        w->ping_ms   = (w->now_us - w->ping_us) / 1000u;
        w->ping_ttl  = h[8];
    }
}
