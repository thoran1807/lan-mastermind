#ifndef RELIABLE_H
#define RELIABLE_H

/*
 * Reliable, ordered, exactly-once messages over datagrams that may be lost,
 * duplicated or reordered. It performs no I/O and reads no clock: the caller
 * passes in datagrams and the time, and supplies the function that sends.
 *
 * Datagram layout, big-endian:
 *   magic "MM" | type 1 | session 4 | sequence 4 | index 1 | count 1 |
 *   length 1 | payload (at most CHUNK_SIZE)
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wire.h"

#define CHUNK_SIZE 16
#define RESEND_MS 100
#define WINDOW 8
#define MESSAGE_CHUNKS ((LINE_LIMIT + CHUNK_SIZE - 1) / CHUNK_SIZE)
#define DATAGRAM_HEADER 14
#define DATAGRAM_LIMIT (DATAGRAM_HEADER + CHUNK_SIZE)

enum { DATAGRAM_DATA = 1, DATAGRAM_ACK = 2, DATAGRAM_PING = 3 };

typedef void (*SendDatagram)(void *context, const uint8_t *data, size_t len);

typedef struct {
    uint32_t seq;
    uint8_t count; /* chunks in the message; 0 marks a free slot */
    uint8_t done;  /* bit per chunk: acknowledged, or received */
    size_t len;
    char data[LINE_LIMIT + 1];
    long sent_at[MESSAGE_CHUNKS];
} Slot;

typedef struct {
    uint32_t session;
    SendDatagram send;
    void *context;
    uint32_t next_send;    /* sequence number of the next new message */
    uint32_t next_deliver; /* sequence number the reader is waiting for */
    Slot out[WINDOW];
    Slot in[WINDOW];
    unsigned long resent;
} Reliable;

void reliable_init(Reliable *r, uint32_t session, SendDatagram send, void *context);

/* Transmits every chunk at once. False if the message is too long or the
 * window is full of unacknowledged messages. */
bool reliable_send(Reliable *r, const char *message, long now);
/* Retransmits chunks left unacknowledged for RESEND_MS. */
void reliable_tick(Reliable *r, long now);
/* Sends an unacknowledged keepalive. */
void reliable_ping(Reliable *r);

/* Returns false for a datagram that is malformed or from another session. */
bool reliable_receive(Reliable *r, const uint8_t *data, size_t len);
/* Takes the next message in order, if it is complete. */
bool reliable_next(Reliable *r, char message[LINE_LIMIT + 1]);
/* True once everything sent has been acknowledged. */
bool reliable_idle(const Reliable *r);

/* Reads the header of a datagram from an unknown sender. */
bool datagram_inspect(const uint8_t *data, size_t len, int *type,
                      uint32_t *session, uint32_t *seq);

#endif
