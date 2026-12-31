#include "jes_netcard.h"
#include <string.h>

#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#include "pico.h"
#endif
#ifndef __not_in_flash_func
#define __not_in_flash_func(fn) fn
#endif
#ifndef __noinline
#define __noinline __attribute__((noinline))
#endif

/* Status port */
#define RX_READY 0x01u
#define TX_READY 0x02u
#define CARD_UP  0x04u

/* Frames from the Z80: type, socket, length (two bytes, the low one first), then that many bytes */
enum { DO_RECV = 0, DO_OPEN, DO_CLOSE, DO_BIND, DO_CONNECT, DO_LISTEN, DO_SEND, DO_STATUS, DO_JOIN, DO_GETCONF, DO_SETCONF,
       DO_ACCEPT, DO_SOCKSTAT, DO_PING = 0x20, DO_PONG, DO_FIND, DO_FOUND };
#define THE_CARD 0xFFu /* Instead of a socket */

/* Frames to the Z80 */
#define SAY_ACK   0x80u
#define SAY_DATA  0x81u
#define SAY_EVENT 0x82u

enum { CLOSED = 0, UDP, IDLE, LISTENING, CONNECTING, OPEN };                                             /* State of a socket */
enum { OK = 0, NO_SOCKET, BAD_STATE, NO_MEMORY, REFUSED, TIMEOUT, IS_CLOSED, NOTHING_YET };              /* In an ACK */
enum { CONNECTED = 1, HAS_CLOSED, RESET, READY };                                                        /* In an EVENT */

static const uint8_t k_self[4] = { 127u, 0u, 0u, 1u };

static inline uint8_t *fifo(jes_netcard_t *n)    { return n->mem + JES_NET_ENDS * JES_NET_BUFFER; }
static inline uint8_t *payload(jes_netcard_t *n) { return fifo(n) + JES_NET_FIFO; }
static inline uint8_t *buffer(jes_netcard_t *n, uint32_t end) { return n->mem + end * JES_NET_BUFFER; }

/* ============================================================================
 * To the Z80
 * ============================================================================ */

static void fifo_put(jes_netcard_t *n, uint8_t v) {
    fifo(n)[(n->fifo_head + n->fifo_count) % JES_NET_FIFO] = v;
    n->fifo_count++;
}

/* A frame goes in as a whole or not at all */
static bool frame_head(jes_netcard_t *n, uint8_t type, uint8_t socket, uint32_t len) {
    if (n->fifo_count + 4u + len > JES_NET_FIFO) return false;
    fifo_put(n, type);
    fifo_put(n, socket);
    fifo_put(n, (uint8_t)len);
    fifo_put(n, (uint8_t)(len >> 8));
    return true;
}

static void frame(jes_netcard_t *n, uint8_t type, uint8_t socket, const uint8_t *p, uint32_t len) {
    if (!frame_head(n, type, socket, len)) return;
    for (uint32_t i = 0; i < len; i++) fifo_put(n, p[i]);
}

static void ack(jes_netcard_t *n, uint8_t socket, uint8_t how) { frame(n, SAY_ACK, socket, &how, 1u); }

static void event(jes_netcard_t *n, uint8_t socket, uint8_t what) { frame(n, SAY_EVENT, socket, &what, 1u); }

static void event_connected(jes_netcard_t *n, uint8_t socket, const uint8_t ip[4], uint16_t port) {
    const uint8_t p[7] = { CONNECTED, ip[0], ip[1], ip[2], ip[3], (uint8_t)(port >> 8), (uint8_t)port };
    frame(n, SAY_EVENT, socket, p, sizeof(p));
}

static bool ended(const jes_net_end_t *end) { return end->wired ? end->gone : end->peer == JES_NET_NONE; }

/* Something to read, or the other side has closed. Once is enough until the Z80 has read. */
static void tell(jes_netcard_t *n, uint32_t e) {
    jes_net_end_t *end = &n->end[e];
    if (end->socket == JES_NET_NONE || end->told) return;
    if (end->count == 0u && !ended(end)) return;
    end->told = true;
    event(n, end->socket, READY);
}

/* ============================================================================
 * Connections
 * ============================================================================ */

static uint32_t new_end(jes_netcard_t *n, uint8_t socket, uint16_t lport, uint16_t rport) {
    uint32_t e = 0u;
    while (n->end[e].used) e++; /* One is always free: a socket has one, and at most as many wait */
    n->end[e] = (jes_net_end_t){ .lport = lport, .rport = rport, .peer = JES_NET_NONE, .socket = socket, .used = true };
    memcpy(n->end[e].ip, k_self, sizeof(k_self));
    return e;
}

static void drop_end(jes_netcard_t *n, uint32_t e) {
    if (e == JES_NET_NONE) return;
    const uint8_t peer = n->end[e].peer;
    n->end[e].used = false;
    if (n->end[e].wired) n->wire->close(n->wire->user, (uint8_t)e);
    if (peer != JES_NET_NONE) {
        n->end[peer].peer = JES_NET_NONE;
        tell(n, peer);
    }
}

/* The port that a program gets when it does not ask for one */
static uint16_t free_port(jes_netcard_t *n) {
    for (;;) {
        const uint16_t port = n->next_port;
        bool taken = false;
        n->next_port = (port == 0xFFFFu) ? 40001u : (uint16_t)(port + 1u);
        for (uint32_t i = 0; i < JES_NET_SOCKETS; i++) taken |= n->socket[i].lport == port;
        for (uint32_t i = 0; i < JES_NET_ENDS; i++) taken |= n->end[i].used && (n->end[i].lport == port || n->end[i].rport == port);
        if (!taken) return port;
    }
}

static void do_connect(jes_netcard_t *n, uint8_t s, const uint8_t *p) {
    jes_net_socket_t *me = &n->socket[s];
    const uint16_t port = (uint16_t)(p[4] << 8 | p[5]);
    ack(n, s, OK); /* The answer comes as an event */
    const bool self = p[0] == 127u || (n->wire && memcmp(p, n->wire->ip, 4) == 0);
    if (!self && n->wire) {
        if (me->lport == 0u) me->lport = free_port(n);
        const uint32_t e = new_end(n, s, me->lport, port);
        n->end[e].wired = true;
        memcpy(n->end[e].ip, p, 4);
        me->state = CONNECTING;
        me->end   = (uint8_t)e;
        if (!n->wire->open(n->wire->user, (uint8_t)e, p, port, me->lport)) jes_net_opened(n, (uint8_t)e, false);
        return;
    }
    for (uint8_t i = 0; i < JES_NET_SOCKETS && self; i++) {
        jes_net_socket_t *to = &n->socket[i];
        if (to->state != LISTENING || to->lport != port || to->end != JES_NET_NONE) continue;
        if (me->lport == 0u) me->lport = free_port(n);
        const uint32_t mine = new_end(n, s, me->lport, port), other = new_end(n, JES_NET_NONE, port, me->lport);
        n->end[mine].peer  = (uint8_t)other;
        n->end[other].peer = (uint8_t)mine;
        me->state = OPEN;
        me->end   = (uint8_t)mine;
        to->end   = (uint8_t)other;
        event_connected(n, i, k_self, me->lport);
        event_connected(n, s, k_self, port);
        return;
    }
    event(n, s, RESET); /* The socket stays with its program until that closes it. Else an accept could get it. */
}

/* The one that waits gets a socket of its own */
static void do_accept(jes_netcard_t *n, uint8_t s) {
    jes_net_socket_t *from = &n->socket[s];
    if (from->state != LISTENING)  { ack(n, s, BAD_STATE); return; }
    if (from->end == JES_NET_NONE) { ack(n, s, NOTHING_YET); return; }
    uint8_t to = 0u;
    while (to < JES_NET_SOCKETS && n->socket[to].state != CLOSED) to++;
    if (to == JES_NET_SOCKETS) { ack(n, s, NO_MEMORY); return; }
    const uint8_t e = from->end;
    n->socket[to] = (jes_net_socket_t){ .state = OPEN, .end = e, .lport = from->lport };
    n->end[e].socket = to;
    from->end = JES_NET_NONE;
    const uint8_t p[2] = { OK, to };
    frame(n, SAY_ACK, s, p, sizeof(p));
    tell(n, e);
}

static void do_send(jes_netcard_t *n, uint8_t s, const uint8_t *p, uint32_t len) {
    const jes_net_socket_t *me = &n->socket[s];
    if (me->state != OPEN) { ack(n, s, BAD_STATE); return; }
    if (ended(&n->end[me->end])) { ack(n, s, IS_CLOSED); return; }
    if (n->end[me->end].wired) { ack(n, s, n->wire->send(n->wire->user, me->end, p, len) ? OK : NO_MEMORY); return; }
    const uint8_t peer = n->end[me->end].peer;
    jes_net_end_t *to = &n->end[peer];
    if (to->count + len > JES_NET_BUFFER) { ack(n, s, NO_MEMORY); return; } /* The program tries again later */
    uint8_t *buf = buffer(n, peer);
    for (uint32_t i = 0; i < len; i++) buf[(to->head + to->count + i) % JES_NET_BUFFER] = p[i];
    to->count = (uint16_t)(to->count + len);
    ack(n, s, OK);
    tell(n, peer);
}

static void do_recv(jes_netcard_t *n, uint8_t s, uint32_t most) {
    const jes_net_socket_t *me = &n->socket[s];
    if (me->state != OPEN) { ack(n, s, (me->state == CLOSED) ? NO_SOCKET : NOTHING_YET); return; }
    jes_net_end_t *end = &n->end[me->end];
    end->told = false;
    if (end->count == 0u) {
        ack(n, s, ended(end) ? IS_CLOSED : NOTHING_YET);
        return;
    }
    if (most == 0u || most > JES_NET_PAYLOAD) most = JES_NET_PAYLOAD;
    const uint32_t len = (end->count < most) ? end->count : most;
    if (!frame_head(n, SAY_DATA, s, len)) return;
    const uint8_t *buf = buffer(n, me->end);
    for (uint32_t i = 0; i < len; i++) fifo_put(n, buf[(end->head + i) % JES_NET_BUFFER]);
    end->head  = (uint16_t)((end->head + len) % JES_NET_BUFFER);
    end->count = (uint16_t)(end->count - len);
    tell(n, me->end);
}

/* ============================================================================
 * Commands
 * ============================================================================ */

static void do_status(jes_netcard_t *n, uint8_t s) {
    const jes_net_socket_t *me = &n->socket[s];
    const uint32_t count = (me->state == OPEN) ? n->end[me->end].count : 0u;
    const uint8_t p[5] = { me->state, (uint8_t)count, (uint8_t)(count >> 8), 0u, 0u };
    frame(n, SAY_ACK, s, p, sizeof(p));
}

/* What netstat shows: state, own port, address and port of the other side */
static void do_sockstat(jes_netcard_t *n) {
    uint8_t p[JES_NET_SOCKETS * 9u];
    uint32_t len = 0u;
    for (uint32_t i = 0; i < JES_NET_SOCKETS; i++) {
        const jes_net_socket_t *s = &n->socket[i];
        if (s->state != LISTENING && s->state != OPEN) continue;
        const uint16_t rport = (s->state == OPEN) ? n->end[s->end].rport : 0u;
        p[len] = s->state;
        p[len + 1u] = (uint8_t)(s->lport >> 8);
        p[len + 2u] = (uint8_t)s->lport;
        for (uint32_t k = 0; k < 4u; k++) p[len + 3u + k] = (s->state == OPEN) ? n->end[s->end].ip[k] : 0u;
        p[len + 7u] = (uint8_t)(rport >> 8);
        p[len + 8u] = (uint8_t)rport;
        len += 9u;
    }
    frame(n, SAY_ACK, THE_CARD, p, len);
}

/* Length and name of the network, length and password */
static void do_setconf(jes_netcard_t *n, const uint8_t *p, uint32_t len) {
    if (len < 2u || p[0] < 1u || p[0] > 32u || len < p[0] + 2u || p[1u + p[0]] > 63u || len < p[0] + 2u + p[1u + p[0]]) {
        ack(n, THE_CARD, BAD_STATE);
        return;
    }
    n->conf_len = (uint8_t)(p[0] + 2u + p[1u + p[0]]);
    memcpy(n->conf, p, n->conf_len);
    ack(n, THE_CARD, OK);
}

static void card_command(jes_netcard_t *n, uint8_t type, const uint8_t *p, uint32_t len) {
    switch (type) {
        case DO_JOIN:
            n->joined = true;
            frame(n, SAY_ACK, THE_CARD, n->wire ? n->wire->ip : k_self, 4u);
            break;
        case DO_GETCONF:  frame(n, SAY_ACK, THE_CARD, n->conf, n->conf_len); break;
        case DO_SETCONF:  do_setconf(n, p, len); break;
        case DO_SOCKSTAT: do_sockstat(n); break;
        case DO_PING:
            if (n->wire) n->wire->ping(n->wire->user, p);
            ack(n, THE_CARD, n->wire ? OK : REFUSED);
            break;
        case DO_PONG: {
            uint32_t ms = 0u;
            uint8_t  ttl = 0u;
            const uint8_t there = n->wire && n->wire->pong(n->wire->user, &ms, &ttl);
            const uint8_t a[4] = { there, (uint8_t)ms, (uint8_t)(ms >> 8), ttl };
            frame(n, SAY_ACK, THE_CARD, a, sizeof(a));
            break;
        }
        case DO_FIND:
            if (n->wire) n->wire->find(n->wire->user, p, len);
            ack(n, THE_CARD, n->wire ? OK : REFUSED);
            break;
        case DO_FOUND: {
            uint8_t a[5] = { 3u };
            if (n->wire) a[0] = n->wire->found(n->wire->user, a + 1);
            frame(n, SAY_ACK, THE_CARD, a, sizeof(a));
            break;
        }
        default:          ack(n, THE_CARD, BAD_STATE); break;
    }
}

/* Rare, so it stays out of the fast memory of the console */
static __noinline void command(jes_netcard_t *n) {
    const uint8_t  type = n->header[0], s = n->header[1];
    const uint32_t len  = n->header[2] | (uint32_t)n->header[3] << 8;
    const uint8_t *p    = payload(n);
    static const uint8_t k_least[] = { [DO_OPEN] = 1u, [DO_BIND] = 2u, [DO_CONNECT] = 6u, [DO_PING] = 4u, [DO_FIND] = 1u, [DO_FOUND] = 0u };
    if (len > JES_NET_PAYLOAD)                             { ack(n, s, NO_MEMORY); return; }
    if (type > DO_FOUND || len < k_least[type])            { ack(n, s, BAD_STATE); return; }
    if (s == THE_CARD || type == DO_JOIN || type == DO_GETCONF || type == DO_SETCONF || type == DO_SOCKSTAT || type >= DO_PING) {
        card_command(n, type, p, len);
        return;
    }
    if (s >= JES_NET_SOCKETS)                              { ack(n, s, NO_SOCKET); return; }
    jes_net_socket_t *me = &n->socket[s];
    switch (type) {
        case DO_OPEN:
            if (me->state != CLOSED) { ack(n, s, BAD_STATE); break; }
            if (p[0] == 0u)          { ack(n, s, NO_MEMORY); break; } /* UDP */
            *me = (jes_net_socket_t){ .state = IDLE, .end = JES_NET_NONE };
            ack(n, s, OK);
            break;
        case DO_CLOSE:
            drop_end(n, me->end);
            *me = (jes_net_socket_t){ .state = CLOSED, .end = JES_NET_NONE };
            ack(n, s, OK);
            break;
        case DO_BIND:
            if (me->state != IDLE) { ack(n, s, (me->state == CLOSED) ? NO_SOCKET : BAD_STATE); break; }
            me->lport = (uint16_t)(p[0] << 8 | p[1]);
            ack(n, s, OK);
            break;
        case DO_CONNECT:
            if (me->state != IDLE) ack(n, s, (me->state == CLOSED) ? NO_SOCKET : BAD_STATE);
            else                   do_connect(n, s, p);
            break;
        case DO_LISTEN: {
            bool taken = false;
            for (uint32_t i = 0; i < JES_NET_SOCKETS; i++) {
                taken |= i != s && n->socket[i].state == LISTENING && n->socket[i].lport == me->lport;
            }
            if (me->state == LISTENING)                        ack(n, s, OK);
            else if (me->state == CLOSED)                      ack(n, s, NO_SOCKET);
            else if (me->state != IDLE || me->lport == 0u || taken) ack(n, s, BAD_STATE);
            else { me->state = LISTENING; ack(n, s, OK); }
            break;
        }
        case DO_ACCEPT: do_accept(n, s); break;
        case DO_SEND:   do_send(n, s, p, len); break;
        case DO_RECV:   do_recv(n, s, (len >= 2u) ? p[0] | (uint32_t)p[1] << 8 : 0u); break;
        case DO_STATUS: do_status(n, s); break;
        default:        ack(n, s, BAD_STATE); break;
    }
}

/* ============================================================================
 * From the wire
 * ============================================================================ */

void jes_net_set_wire(jes_netcard_t *n, const jes_net_wire_t *wire) { n->wire = wire; }

void jes_net_opened(jes_netcard_t *n, uint8_t e, bool ok) {
    jes_net_end_t *end = &n->end[e];
    if (!end->used || !end->wired || end->socket == JES_NET_NONE) return;
    jes_net_socket_t *me = &n->socket[end->socket];
    if (me->state != CONNECTING) return;
    if (ok) {
        me->state = OPEN;
        event_connected(n, end->socket, end->ip, end->rport);
    } else {
        me->state = IDLE; /* The socket stays with its program, as in do_connect() */
        me->end   = JES_NET_NONE;
        end->used = false;
        event(n, end->socket, RESET);
    }
}

uint32_t jes_net_received(jes_netcard_t *n, uint8_t e, const uint8_t *p, uint32_t len) {
    jes_net_end_t *end = &n->end[e];
    if (!end->used || !end->wired) return len;
    if (len > JES_NET_BUFFER - end->count) len = JES_NET_BUFFER - end->count;
    uint8_t *buf = buffer(n, e);
    for (uint32_t i = 0; i < len; i++) buf[(end->head + end->count + i) % JES_NET_BUFFER] = p[i];
    end->count = (uint16_t)(end->count + len);
    tell(n, e);
    return len;
}

void jes_net_ended(jes_netcard_t *n, uint8_t e) {
    if (!n->end[e].used || !n->end[e].wired) return;
    n->end[e].gone = true;
    tell(n, e);
}

/* ============================================================================
 * The two ports
 * ============================================================================ */

uint8_t __not_in_flash_func(jes_net_status)(const jes_netcard_t *n) {
    return (uint8_t)((n->fifo_count != 0u ? RX_READY : 0u) | TX_READY | (n->joined ? CARD_UP : 0u));
}

uint8_t __not_in_flash_func(jes_net_read)(jes_netcard_t *n) {
    if (n->fifo_count == 0u) return 0u;
    const uint8_t v = n->mem[JES_NET_ENDS * JES_NET_BUFFER + n->fifo_head];
    n->fifo_head = (n->fifo_head + 1u) % JES_NET_FIFO;
    n->fifo_count--;
    return v;
}

void __not_in_flash_func(jes_net_write)(jes_netcard_t *n, uint8_t v) {
    if (n->got < 4u) {
        n->header[n->got] = v;
    } else if (n->got - 4u < JES_NET_PAYLOAD) {
        n->mem[JES_NET_ENDS * JES_NET_BUFFER + JES_NET_FIFO + n->got - 4u] = v;
    } /* A frame that is too long is read to its end, and then refused */
    n->got++;
    if (n->got >= 4u && n->got == 4u + (n->header[2] | (uint32_t)n->header[3] << 8)) {
        n->got = 0u;
        command(n);
    }
}

void jes_net_init(jes_netcard_t *n, uint8_t *mem) {
    memset(n, 0, sizeof(*n));
    n->mem      = mem;
    n->conf_len = 2u; /* No name, no password */
    jes_net_reset(n);
}

void jes_net_reset(jes_netcard_t *n) {
    for (uint32_t e = 0; e < JES_NET_ENDS; e++) {
        if (n->end[e].used && n->end[e].wired) n->wire->close(n->wire->user, (uint8_t)e);
    }
    memset(n->end, 0, sizeof(n->end));
    for (uint32_t i = 0; i < JES_NET_SOCKETS; i++) n->socket[i] = (jes_net_socket_t){ .state = CLOSED, .end = JES_NET_NONE };
    n->fifo_head = n->fifo_count = n->got = 0u;
    n->next_port = 40001u;
    n->joined    = false;
}
