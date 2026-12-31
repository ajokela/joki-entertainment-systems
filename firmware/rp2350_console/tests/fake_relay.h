/*
 * An imitation of the /net relay that jes_netwire.c talks to, with a clock of its own, delays and lost frames. It behaves like
 * jes16_dev_server.py of JES-68K where that matters: one byte in front of each frame, segments of 1400 bytes, at most 12600 on
 * the way, a window below 1400 counts as 1400, the oldest segment again after 350 ms without a word from us, and it
 * hangs up without a word when that happens 9 times before we confirm something new.
 *
 *   port 80  waits for a request, sends fr->page, and hangs up
 *   port 19  sends fr->page at once, and hangs up
 *   port 7   sends everything back, and hangs up after you
 *   port 9   counts what comes, and hangs up after you
 *   port 81  says no      port 82  says nothing      port 83  hangs up at once
 */
#ifndef FAKE_RELAY_H
#define FAKE_RELAY_H

#include "jes_netwire.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FR_FLOWS 16
#define FR_QUEUE 512
#define FR_ECHO  8192

typedef struct {
    bool     used, asked, fin_out, fin_in;
    uint16_t port, lport;
    uint32_t una, nxt, rcv, window, sent_us, tries, total, got_sum, got;
    uint32_t isn;
    uint8_t  echo[FR_ECHO];
} fr_flow_t;

typedef struct {
    const uint8_t *page;
    uint32_t       page_len;
    uint32_t       delay_us, loss;    /* One frame in `loss` is lost, 0 for none */
    uint32_t       room;              /* The window that we get, 0 for 16384 */
    bool           greedy;            /* It sends without looking at our window, and its FIN does not wait for our ACKs */
    uint32_t       now, seed;
    fr_flow_t      flow[FR_FLOWS];
    struct { uint32_t due, len; uint8_t p[1600]; } q[FR_QUEUE];
    uint32_t       head, count, bad;  /* bad: frames that a real network would not take */
    uint32_t       taken, sum;        /* What port 9 has got */
    uint32_t       frames, names, pings, resets, gave_up;
} fake_relay_t;

static uint32_t fr_rand(fake_relay_t *r) { r->seed = r->seed * 1664525u + 1013904223u; return r->seed >> 8; }
static uint32_t fr16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t fr32(const uint8_t *p) { return fr16(p) << 16 | fr16(p + 2); }
static void     fr_put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void     fr_put32(uint8_t *p, uint32_t v) { fr_put16(p, v >> 16); fr_put16(p + 2, v); }
static uint32_t fr_sum(uint32_t s, const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) s += (i & 1u) ? p[i] : (uint32_t)p[i] << 8;
    while (s >> 16) s = (s & 0xFFFFu) + (s >> 16);
    return s;
}

/* To the console: an IP packet around `n` bytes that are already at p + 35 */
static void fr_send(fake_relay_t *r, const uint8_t from[4], uint8_t proto, uint8_t *p, uint32_t n) {
    static const uint8_t to[4] = { 10, 0, 2, 15 };
    p[0] = 0;
    memcpy(p + 1, "\x02\x4A\x45\x53\x4D\x58\x02\x4A\x45\x53\x00\xFE\x08\x00", 14);
    uint8_t *h = p + 15;
    memset(h, 0, 20);
    h[0] = 0x45; h[8] = 56; h[9] = proto;
    fr_put16(h + 2, 20 + n);
    memcpy(h + 12, from, 4);
    memcpy(h + 16, to, 4);
    fr_put16(h + 10, ~fr_sum(0, h, 20));
    if (r->loss && fr_rand(r) % r->loss == 0) return;
    if (r->count == FR_QUEUE) { printf("FAIL fake relay: queue full\n"); exit(1); }
    const uint32_t i = (r->head + r->count++) % FR_QUEUE;
    r->q[i].due = r->now + r->delay_us;
    r->q[i].len = (35 + n < 61) ? 61 : 35 + n;
    memset(r->q[i].p, 0, 61);
    memcpy(r->q[i].p, p, 35 + n);
}

static void fr_tcp(fake_relay_t *r, const uint8_t ip[4], uint32_t port, uint32_t lport, uint8_t flags, uint32_t seq, uint32_t ack,
                   const uint8_t *data, uint32_t n) {
    uint8_t p[1600], *t = p + 35;
    memset(t, 0, 20);
    fr_put16(t, port);
    fr_put16(t + 2, lport);
    fr_put32(t + 4, seq);
    fr_put32(t + 8, ack);
    t[12] = 0x50; t[13] = flags;
    fr_put16(t + 14, r->room ? r->room : 16384);
    if (n) memcpy(t + 20, data, n);
    if (flags & 4) r->resets++;
    fr_send(r, ip, 6, p, 20 + n);
}

static const uint8_t k_fr_ip[4] = { 93, 184, 216, 34 };

static uint8_t fr_byte(const fake_relay_t *r, const fr_flow_t *f, uint32_t i) {
    return (f->port == 7) ? f->echo[i % FR_ECHO] : r->page[i];
}

static void fr_segment(fake_relay_t *r, fr_flow_t *f, uint32_t seq, uint8_t flags) {
    uint8_t d[1400];
    uint32_t n = f->isn + 1 + f->total - seq;
    if (n > 1400) n = 1400;
    for (uint32_t i = 0; i < n; i++) d[i] = fr_byte(r, f, seq - f->isn - 1 + i);
    fr_tcp(r, k_fr_ip, f->port, f->lport, flags, seq, f->rcv, d, n);
}

static void fr_output(fake_relay_t *r, fr_flow_t *f) {
    if (!f->used || f->port == 82) return;
    if (f->una == f->isn) { /* Our SYN has no answer yet */
        if (r->now - f->sent_us <= 350000) return;
        f->sent_us = r->now;
        if (++f->tries > 8) { f->used = false; r->gave_up++; return; }
        fr_tcp(r, k_fr_ip, f->port, f->lport, 0x12, f->isn, f->rcv, NULL, 0);
        return;
    }
    const uint32_t end = f->isn + 1 + f->total;
    const uint32_t window = r->greedy ? 60000 : (f->window < 1400) ? 1400 : (f->window > 12600) ? 12600 : f->window;
    while (f->nxt != end && !f->fin_out && f->nxt - f->una < window) {
        if (f->nxt == f->una) f->sent_us = r->now;
        fr_segment(r, f, f->nxt, 0x18);
        f->nxt += (end - f->nxt > 1400) ? 1400 : end - f->nxt;
    }
    const bool done = (f->port == 7 || f->port == 9) ? f->fin_in : (f->port == 80) ? f->asked : true;
    if (done && f->nxt == end && (f->una == f->nxt || r->greedy) && !f->fin_out) {
        f->fin_out = true;
        f->sent_us = r->now;
        fr_tcp(r, k_fr_ip, f->port, f->lport, 0x11, f->nxt, f->rcv, NULL, 0);
        f->nxt++;
    }
    if (f->una != f->nxt && r->now - f->sent_us > 350000) {
        f->sent_us = r->now;
        if (++f->tries > 8) { f->used = false; r->gave_up++; return; }
        if (f->una == end) fr_tcp(r, k_fr_ip, f->port, f->lport, 0x11, f->una, f->rcv, NULL, 0);
        else               fr_segment(r, f, f->una, 0x18);
    }
    if (f->fin_out && f->fin_in && f->una == f->nxt) f->used = false;
}

static void fr_tcp_in(fake_relay_t *r, const uint8_t *h, const uint8_t *t, uint32_t n) {
    const uint32_t head = (t[12] >> 4) * 4u, seq = fr32(t + 4), ack = fr32(t + 8);
    const uint8_t flags = t[13];
    uint8_t pseudo[12];
    memcpy(pseudo, h + 12, 8);
    pseudo[8] = 0; pseudo[9] = 6;
    fr_put16(pseudo + 10, n);
    if (head < 20 || head > n || fr_sum(fr_sum(0, pseudo, 12), t, n) != 0xFFFF) { r->bad++; return; }
    fr_flow_t *f = NULL, *none = NULL;
    for (int i = 0; i < FR_FLOWS; i++) {
        if (r->flow[i].used && r->flow[i].lport == fr16(t) && r->flow[i].port == fr16(t + 2)) f = &r->flow[i];
        else if (!r->flow[i].used) none = &r->flow[i];
    }
    if (!f) {
        if (flags & 4) return;
        if (!(flags & 2) || fr16(t + 2) == 81) {
            fr_tcp(r, h + 16, fr16(t + 2), fr16(t), 0x14, (flags & 16) ? ack : 0, seq + n - head + ((flags & 3) ? 1 : 0), NULL, 0);
            return;
        }
        if (!none) { printf("FAIL fake relay: too many connections\n"); exit(1); }
        f = none;
        memset(f, 0, sizeof(*f));
        f->used = true;
        f->port = (uint16_t)fr16(t + 2);
        f->lport = (uint16_t)fr16(t);
        f->isn = fr_rand(r) << 8;
        f->una = f->isn; f->nxt = f->isn + 1;
        f->rcv = seq + 1;
        f->window = fr16(t + 14);
        f->sent_us = r->now;
        f->total = (f->port == 19) ? r->page_len : 0;
        if (f->port != 82) fr_tcp(r, k_fr_ip, f->port, f->lport, 0x12, f->isn, f->rcv, NULL, 0);
        return;
    }
    if (flags & 4) { f->used = false; return; }
    if ((flags & 2) && f->port != 82) { fr_tcp(r, k_fr_ip, f->port, f->lport, 0x12, f->isn, f->rcv, NULL, 0); return; }
    if (flags & 16) {
        f->window = fr16(t + 14);
        f->sent_us = r->now;
        if (ack != f->una && ack - f->una <= f->nxt - f->una) { f->una = ack; f->tries = 0; }
    }
    n -= head;
    t += head;
    if (n > 1400 || (r->room && n && seq + n - f->rcv > r->room && (int32_t)(seq + n - f->rcv) > 0)) r->bad++;
    if (n) {
        if (seq == f->rcv && !f->fin_in) {
            for (uint32_t i = 0; i < n; i++) {
                if (f->port == 7) f->echo[f->total++ % FR_ECHO] = t[i];
                if (f->port == 9) { r->taken++; r->sum = r->sum * 31 + t[i]; }
                f->got = f->got << 8 | t[i];
                if (f->port == 80 && f->got == 0x0D0A0D0A && !f->asked) { f->asked = true; f->total = r->page_len; }
            }
            f->rcv += n;
        }
        fr_tcp(r, k_fr_ip, f->port, f->lport, 0x10, f->nxt, f->rcv, NULL, 0);
    }
    if ((flags & 1) && seq + n == f->rcv && !f->fin_in) { f->fin_in = true; f->rcv++; }
    if (flags & 1) fr_tcp(r, k_fr_ip, f->port, f->lport, 0x10, f->nxt, f->rcv, NULL, 0);
    fr_output(r, f);
}

/* From the console */
static void fr_frame(fake_relay_t *r, const uint8_t *p, uint32_t len) {
    const uint8_t *h = p + 15, *d = p + 35;
    r->frames++;
    if (len < 43 || p[0] != 0 || memcmp(p + 1, "\x02\x4A\x45\x53\x00\xFE", 6) || fr16(p + 13) != 0x0800 || h[0] != 0x45 ||
        fr16(h + 2) != len - 15 || fr_sum(0, h, 20) != 0xFFFF) { r->bad++; return; }
    if (r->loss && fr_rand(r) % r->loss == 0) return;
    const uint32_t n = len - 35;
    if (h[9] == 6) { fr_tcp_in(r, h, d, n); return; }
    uint8_t a[1600];
    if (h[9] == 1) {
        if (d[0] != 8 || fr_sum(0, d, n) != 0xFFFF) { r->bad++; return; }
        r->pings++;
        if (h[19] == 99) return; /* 1.2.3.99 is not there */
        memcpy(a + 35, d, n);
        a[35] = 0;
        fr_send(r, h + 16, 1, a, n);
        return;
    }
    if (h[9] != 17 || fr16(d + 2) != 53 || fr16(d + 4) != n) { r->bad++; return; }
    uint8_t pseudo[12];
    memcpy(pseudo, h + 12, 8);
    pseudo[8] = 0; pseudo[9] = 17;
    fr_put16(pseudo + 10, n);
    if (fr_sum(fr_sum(0, pseudo, 12), d, n) != 0xFFFF) { r->bad++; return; }
    r->names++;
    if (d[21] == 'q') return; /* No answer for these */
    /* "x..." does not exist; the others have an alias in front of the address */
    uint8_t *u = a + 35;
    memcpy(u, d, n);
    memcpy(u, d + 2, 2);
    memcpy(u + 2, d, 2);
    u[10] = 0x81; u[11] = (d[21] == 'x') ? 0x83 : 0x80;
    uint32_t m = n;
    if (d[21] != 'x') {
        static const uint8_t more[] = { 0xC0, 12, 0, 5, 0, 1, 0, 0, 0, 9, 0, 4, 1, 'w', 0xC0, 12, 0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 9, 0, 4, 93, 184, 216, 34 };
        u[15] = 2;
        memcpy(u + m, more, sizeof(more));
        m += sizeof(more);
    }
    fr_put16(u + 4, m);
    fr_put16(u + 6, 0);
    fr_send(r, h + 16, 17, a, m);
}

static void fr_run(fake_relay_t *r, jes_netwire_t *w, uint32_t now) {
    uint8_t p[JES_WIRE_FRAME];
    r->now = now;
    for (uint32_t n; (n = jes_wire_take(w, p)) != 0;) fr_frame(r, p, n);
    for (int i = 0; i < FR_FLOWS; i++) fr_output(r, &r->flow[i]);
    while (r->count && (int32_t)(now - r->q[r->head].due) >= 0) {
        jes_wire_give(w, r->q[r->head].p, r->q[r->head].len);
        r->head = (r->head + 1) % FR_QUEUE;
        r->count--;
    }
}

#endif /* FAKE_RELAY_H */
