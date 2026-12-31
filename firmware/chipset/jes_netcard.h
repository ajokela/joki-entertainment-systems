#ifndef JES_NETCARD_H
#define JES_NETCARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The network card of Micronix 2.0. The Z80 sees two ports and an interrupt line, and the card does all of TCP/IP. What goes
 * through the ports is in src/micronix/sys/NET.md of github.com/cm68/micronix (Curt Mayer, Apache 2.0).
 *
 * A connection to 127.0.0.1 ends at a program on the same machine. For all other addresses the card needs a wire, which is
 * somebody who can do TCP: jes_netwire.h in the web player. Without a wire every other address refuses. There is no UDP: only
 * the network disk would use it.
 *
 * Four commands are ours. 0x20 with an address sends one echo request, and 0x21 asks about it. The answer is 0 (none yet) or 1,
 * the time in ms (two bytes, the low one first), and the TTL. 0x22 with a name looks up its address, and 0x23 asks for it. The
 * answer is 0 (not yet), 1 (here it is), 2 (no such name) or 3 (nobody answers), and the address.
 */

#define JES_NET_SOCKETS  8u
#define JES_NET_ENDS     (2u * JES_NET_SOCKETS) /* Each socket has one end of a connection, and one can wait at a listener */
#define JES_NET_BUFFER   8192u                  /* Received bytes that nobody has read yet, for each end */
#define JES_NET_FIFO     4096u
#define JES_NET_PAYLOAD  1024u
#define JES_NET_MEM_SIZE (JES_NET_ENDS * JES_NET_BUFFER + JES_NET_FIFO + 4096u)

#define JES_NET_NONE     0xFFu

typedef struct {
    uint16_t head, count; /* In its buffer */
    uint16_t lport, rport;
    uint8_t  peer;        /* The other end, or JES_NET_NONE when that one has closed */
    uint8_t  socket;      /* Who has it, or JES_NET_NONE while it waits at a listener */
    uint8_t  ip[4];       /* Of the other side */
    bool     used;
    bool     wired;       /* The other side is behind the wire, */
    bool     gone;        /* and has closed */
    bool     told;        /* The Z80 knows that there is something to read */
} jes_net_end_t;

typedef struct {
    uint8_t  state;
    uint8_t  end;         /* Its connection. For a listener the one that waits. */
    uint16_t lport;
} jes_net_socket_t;

/* What the card asks of the wire. `end` is the name of the connection for both. */
typedef struct {
    void   *user;
    uint8_t ip[4];                                                                          /* Our address */
    bool  (*open)(void *user, uint8_t end, const uint8_t ip[4], uint16_t port, uint16_t lport); /* jes_net_opened() follows */
    bool  (*send)(void *user, uint8_t end, const uint8_t *p, uint32_t len);                 /* All of it, or false */
    void  (*close)(void *user, uint8_t end);                                                /* Sends what is left */
    void  (*ping)(void *user, const uint8_t ip[4]);
    bool  (*pong)(void *user, uint32_t *ms, uint8_t *ttl);
    void  (*find)(void *user, const uint8_t *name, uint32_t len);
    uint8_t (*found)(void *user, uint8_t ip[4]);
} jes_net_wire_t;

typedef struct {
    uint8_t         *mem; /* JES_NET_MEM_SIZE */
    const jes_net_wire_t *wire;
    jes_net_socket_t socket[JES_NET_SOCKETS];
    jes_net_end_t    end[JES_NET_ENDS];
    uint32_t         fifo_head, fifo_count; /* To the Z80 */
    uint32_t         got;                   /* Bytes of the frame that the Z80 is sending */
    uint8_t          header[4];
    uint16_t         next_port;
    bool             joined;
    uint8_t          conf[1u + 32u + 1u + 63u], conf_len; /* What netconf has stored: the name of a WLAN and its password */
} jes_netcard_t;

void jes_net_init(jes_netcard_t *n, uint8_t *mem);
/* As after power on, but the card remembers what netconf has stored */
void jes_net_reset(jes_netcard_t *n);

uint8_t jes_net_status(const jes_netcard_t *n);
uint8_t jes_net_read(jes_netcard_t *n);
void    jes_net_write(jes_netcard_t *n, uint8_t v);

/* The wire, or NULL. It then calls: */
void     jes_net_set_wire(jes_netcard_t *n, const jes_net_wire_t *wire);
void     jes_net_opened(jes_netcard_t *n, uint8_t end, bool ok);
uint32_t jes_net_received(jes_netcard_t *n, uint8_t end, const uint8_t *p, uint32_t len); /* Says how much had room */
void     jes_net_ended(jes_netcard_t *n, uint8_t end);                                    /* After the last byte */

/* The interrupt line */
static inline bool jes_net_wants(const jes_netcard_t *n) { return n->fifo_count != 0u; }

#ifdef __cplusplus
}
#endif

#endif /* JES_NETCARD_H */
