#ifndef NET_H
#define NET_H

/* Sockets, and the routing of what arrives on them. */

#include <poll.h>

#include "app.h"

#define NET_MAX_FDS (3 + MAX_PENDING + 1)

/* Opens the discovery and game sockets. Reports failures itself. */
bool net_open(App *app);
void net_close(App *app);

/* Starts a channel to a player in app->game. */
bool net_dial(App *app, const Player *player, long now);
/* Makes an incoming channel the current game. */
void net_promote(App *app, Link *link);
/* Lets app->game finish sending, then closes it in the background. */
void net_retire(App *app, long now, long linger_ms);
void net_drop(Link *link);

int net_poll_set(const App *app, struct pollfd *fds);
void net_dispatch(App *app, const struct pollfd *fds, int count, long now);
/* Beacons, timeouts, keepalives and retransmissions. */
void net_tick(App *app, long now);

uint32_t net_random(void);

#endif
