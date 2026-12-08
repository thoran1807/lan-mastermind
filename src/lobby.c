#include "lobby.h"

#include <arpa/inet.h>
#include <string.h>

bool lobby_update(Lobby *lobby, const Beacon *beacon,
                  const struct sockaddr_in *from, long now)
{
    Player *player = NULL;
    for (int i = 0; i < lobby->count; i++) {
        Player *p = &lobby->players[i];
        if (p->instance == beacon->instance &&
            p->address.sin_addr.s_addr == from->sin_addr.s_addr)
            player = p;
    }

    bool is_new = player == NULL;
    if (is_new) {
        if (lobby->count == MAX_PLAYERS)
            return false;
        player = &lobby->players[lobby->count++];
        player->id = ++lobby->last_id;
        player->instance = beacon->instance;
    }
    /* The address is the packet's source: a beacon cannot claim another. */
    player->address = *from;
    player->address.sin_port = htons(beacon->port);
    strcpy(player->name, beacon->name);
    player->last_seen = now;
    return is_new;
}

void lobby_expire(Lobby *lobby, long now)
{
    int kept = 0;
    for (int i = 0; i < lobby->count; i++)
        if (now - lobby->players[i].last_seen < PLAYER_TIMEOUT_MS)
            lobby->players[kept++] = lobby->players[i];
    lobby->count = kept;
}

const Player *lobby_find(const Lobby *lobby, int id)
{
    for (int i = 0; i < lobby->count; i++)
        if (lobby->players[i].id == id)
            return &lobby->players[i];
    return NULL;
}
