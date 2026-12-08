#ifndef LOBBY_H
#define LOBBY_H

/* The players heard recently. */

#include <netinet/in.h>

#include "wire.h"

#define MAX_PLAYERS 32
#define PLAYER_TIMEOUT_MS 5000

typedef struct {
    int id; /* never reused, so "challenge 2" cannot change meaning */
    uint32_t instance;
    struct sockaddr_in address; /* source address and advertised port */
    char name[NAME_LIMIT + 1];
    long last_seen;
} Player;

typedef struct {
    Player players[MAX_PLAYERS]; /* in order of arrival */
    int count;
    int last_id;
} Lobby;

/* Adds or refreshes the sender of a beacon. True if the player is new. */
bool lobby_update(Lobby *lobby, const Beacon *beacon,
                  const struct sockaddr_in *from, long now);
void lobby_expire(Lobby *lobby, long now);
const Player *lobby_find(const Lobby *lobby, int id);

#endif
