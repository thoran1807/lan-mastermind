#ifndef CHANNEL_H
#define CHANNEL_H

/*
 * A connection to one player carrying lines of text, over either TCP or the
 * reliable UDP layer. Nothing here blocks.
 */

#include <netinet/in.h>

#include "reliable.h"

#define HEARTBEAT_MS 1000
/* A peer that has said nothing for this long is gone. */
#define SILENCE_MS 6000

typedef struct {
    bool udp;
    int fd; /* the TCP connection, or the shared UDP socket */
    struct sockaddr_in peer;

    /* TCP */
    bool connecting, eof;
    char in[256], out[512];
    size_t in_len, out_len;

    /* UDP */
    Reliable reliable;
    int loss; /* percentage of datagrams to drop, for demonstration */

    bool broken;
    long last_heard, last_ping;
} Channel;

/* Takes ownership of a non-blocking TCP socket. */
void channel_tcp(Channel *c, int fd, const struct sockaddr_in *peer,
                 bool connecting, long now);
/* The socket stays with the caller. */
void channel_udp(Channel *c, int fd, const struct sockaddr_in *peer,
                 uint32_t session, int loss, long now);

bool channel_send(Channel *c, const char *line, long now);
/* Takes the next line that has arrived. Keepalives are consumed silently. */
bool channel_receive(Channel *c, char line[LINE_LIMIT + 1]);

void channel_readable(Channel *c, long now); /* TCP */
void channel_writable(Channel *c);           /* TCP */
void channel_datagram(Channel *c, const uint8_t *data, size_t len, long now);
/* Whether a datagram from this address and session belongs to the channel. */
bool channel_matches(const Channel *c, const struct sockaddr_in *from,
                     uint32_t session);

/* Keepalives, retransmissions and the silence timeout. */
void channel_tick(Channel *c, long now);
bool channel_wants_write(const Channel *c);
/* Everything sent has left, and on UDP has been acknowledged. */
bool channel_flushed(const Channel *c);
/* True once the peer is gone and all it sent has been read. */
bool channel_lost(const Channel *c);
void channel_close(Channel *c);

#endif
