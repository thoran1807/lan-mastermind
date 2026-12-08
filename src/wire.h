#ifndef WIRE_H
#define WIRE_H

/* Everything that crosses the network, and the checks applied on arrival. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NAME_LIMIT 31
/* Longest game message, without its newline or terminator. */
#define LINE_LIMIT 63

/*
 * Game messages are one line of text: a verb, then for some verbs one argument.
 * The same messages travel over TCP and over UDP.
 */
typedef enum {
    MSG_CHALLENGE, /* CHALLENGE <name> */
    MSG_ACCEPT,    /* ACCEPT */
    MSG_DECLINE,   /* DECLINE no|busy */
    MSG_READY,     /* READY: the secret has been chosen */
    MSG_GUESS,     /* GUESS <5 digits> */
    MSG_FEEDBACK,  /* FEEDBACK <5 of x o -> */
    MSG_REVEAL,    /* REVEAL <5 digits>: the game is over */
    MSG_PING,      /* PING: keepalive on TCP */
    MSG_BYE,       /* BYE: leaving */
    MSG_INVALID
} MessageType;

typedef struct {
    MessageType type;
    char arg[NAME_LIMIT + 1];
} Message;

Message message_parse(const char *line);
void message_format(char line[LINE_LIMIT + 1], MessageType type, const char *arg);

/*
 * Discovery beacon, broadcast over UDP. All integers are big-endian.
 *
 *   magic "MSTM" | version 1 | flags 1 | instance 4 | port 2 | length 1 | name
 */
#define BEACON_HEADER 13
#define BEACON_LIMIT (BEACON_HEADER + NAME_LIMIT)
#define BEACON_VERSION 1
#define BEACON_UDP 0x01

typedef struct {
    uint32_t instance; /* random per run, to recognise our own beacons */
    uint16_t port;     /* where this player takes challenges */
    bool udp_mode;
    char name[NAME_LIMIT + 1];
} Beacon;

size_t beacon_encode(const Beacon *beacon, uint8_t out[BEACON_LIMIT]);
bool beacon_decode(const uint8_t *data, size_t len, Beacon *beacon);

/*
 * Copies a player name, keeping printable ASCII only so that a name received
 * from the network cannot send escape sequences to the terminal. Returns false
 * if nothing is left.
 */
bool name_clean(char out[NAME_LIMIT + 1], const char *in, size_t len);

void put_u16(uint8_t *out, uint16_t value);
void put_u32(uint8_t *out, uint32_t value);
uint16_t get_u16(const uint8_t *in);
uint32_t get_u32(const uint8_t *in);

#endif
