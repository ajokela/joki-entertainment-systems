#ifndef JES_NETWIRE_H
#define JES_NETWIRE_H

#include "jes_netcard.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The wire of the network card in the web player. A web page can not open a TCP connection, so this makes Ethernet frames, and
 * the page carries them to the /net relay of JES-68K (tools/jes16_dev_server.py there). In front of each frame is one byte, the
 * number of the network card, always 0. The relay opens the real connections.
 *
 * It only does what a client of that relay needs: TCP connections that we open, ping, and the addresses of names. The relay keeps frames in order and
 * loses none, but it has one habit to know: it takes a window below 1400 for 1400, and gives up when 8 timeouts pass without a
 * word from us. So we hold back the acknowledgement when there is no room, and repeat the last one.
 */

#define JES_WIRE_CONNS 16u
#define JES_WIRE_TX    4096u
#define JES_WIRE_RX    16384u
#define JES_WIRE_MSS   1400u
#define JES_WIRE_FRAME (1u + 14u + 20u + 24u + JES_WIRE_MSS)
#define JES_WIRE_QUEUE 32u
#define JES_WIRE_NAME  96u

typedef struct {
    uint8_t  state;
    uint8_t  end;                   /* The name that the card uses, or JES_NET_NONE when the program has closed */
    bool     fin_out, fin_in;       /* Sent, received */
    bool     told;                  /* The card knows that this is the end */
    uint8_t  tries;
    uint8_t  ip[4];
    uint16_t port, lport;
    uint32_t una, nxt, window;      /* Ours: the oldest byte without an acknowledgement, the next one, what the relay takes */
    uint32_t rcv, acked;            /* Theirs: the next byte, and what we said about it */
    uint32_t tx_head, tx_count;     /* tx_head is byte `una` */
    uint32_t rx_head, rx_count;
    uint32_t sent_us, acked_us;
    uint8_t  tx[JES_WIRE_TX], rx[JES_WIRE_RX];
} jes_wire_conn_t;

typedef struct {
    jes_net_wire_t   face; /* For the card */
    jes_netcard_t   *card;
    uint32_t         now_us, seq, ip_id;
    jes_wire_conn_t  conn[JES_WIRE_CONNS];
    uint8_t          queue[JES_WIRE_QUEUE][JES_WIRE_FRAME]; /* To the relay */
    uint16_t         queue_len[JES_WIRE_QUEUE];
    uint32_t         queue_head, queue_count;
    uint32_t         ping_us, ping_ms;
    uint16_t         ping_seq;
    uint8_t          ping_ip[4], ping_ttl;
    bool             ping_wait, ping_here;
    uint32_t         find_us;
    uint16_t         find_id;
    uint8_t          find_name[JES_WIRE_NAME + 2u], find_len, find_tries, find_ip[4];
    uint8_t          find_state; /* As the card answers it, see jes_netcard.h */
} jes_netwire_t;

void     jes_wire_init(jes_netwire_t *w, jes_netcard_t *card);
void     jes_wire_poll(jes_netwire_t *w, uint32_t now_us);

/* Is there a reason to be connected to the relay? */
bool     jes_wire_wanted(const jes_netwire_t *w);
/* The relay can not be reached, or has hung up: every connection ends */
void     jes_wire_down(jes_netwire_t *w);
/* The next frame for the relay, 0 for none. `out` holds JES_WIRE_FRAME bytes. */
uint32_t jes_wire_take(jes_netwire_t *w, uint8_t *out);
/* A frame from the relay */
void     jes_wire_give(jes_netwire_t *w, const uint8_t *p, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* JES_NETWIRE_H */
