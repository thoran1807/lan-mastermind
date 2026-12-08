#include "net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "log.h"

uint32_t net_random(void)
{
    uint32_t value = 0;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0 || read(fd, &value, sizeof value) != sizeof value)
        value = (uint32_t)time(NULL) ^ ((uint32_t)getpid() << 16);
    if (fd >= 0)
        close(fd);
    return value;
}

static bool set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

/* A non-blocking socket bound to port, which may be 0 for any free one. */
static int bound_socket(int type, uint16_t port, bool shared)
{
    int fd = socket(AF_INET, type, 0);
    if (fd < 0)
        return -1;

    int on = 1;
    struct sockaddr_in address = {.sin_family = AF_INET,
                                  .sin_port = htons(port),
                                  .sin_addr.s_addr = htonl(INADDR_ANY)};
    if ((shared && setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on) < 0) ||
        bind(fd, (struct sockaddr *)&address, sizeof address) < 0 ||
        !set_nonblocking(fd)) {
        close(fd);
        return -1;
    }
    return fd;
}

bool net_open(App *app)
{
    /* Shared, so that several players can run on one machine. */
    app->discovery_fd = bound_socket(SOCK_DGRAM, app->discovery_port, true);
    int on = 1;
    if (app->discovery_fd < 0 || setsockopt(app->discovery_fd, SOL_SOCKET,
                                            SO_BROADCAST, &on, sizeof on) < 0) {
        perror("mastermind: discovery socket");
        return false;
    }

    app->game_fd = bound_socket(app->udp_mode ? SOCK_DGRAM : SOCK_STREAM, 0, false);
    struct sockaddr_in address;
    socklen_t len = sizeof address;
    if (app->game_fd < 0 ||
        (!app->udp_mode && listen(app->game_fd, MAX_PENDING) < 0) ||
        getsockname(app->game_fd, (struct sockaddr *)&address, &len) < 0) {
        perror("mastermind: game socket");
        return false;
    }
    app->game_port = ntohs(address.sin_port);
    app->instance = net_random();
    log_event("listening for challenges on %s port %u",
              app->udp_mode ? "UDP" : "TCP", app->game_port);
    return true;
}

void net_drop(Link *link)
{
    if (link->open)
        channel_close(&link->channel);
    link->open = false;
    link->closing = false;
    link->shut = false;
}

void net_close(App *app)
{
    net_drop(&app->game);
    for (int i = 0; i < MAX_PENDING; i++)
        net_drop(&app->pending[i]);
    close(app->discovery_fd);
    close(app->game_fd);
}

/* A free pending slot, discarding the oldest if all are taken. */
static Link *free_slot(App *app)
{
    Link *oldest = &app->pending[0];
    for (int i = 0; i < MAX_PENDING; i++) {
        if (!app->pending[i].open)
            return &app->pending[i];
        if (app->pending[i].deadline < oldest->deadline)
            oldest = &app->pending[i];
    }
    net_drop(oldest);
    return oldest;
}

bool net_dial(App *app, const Player *player, long now)
{
    net_drop(&app->game);
    if (app->udp_mode) {
        channel_udp(&app->game.channel, app->game_fd, &player->address,
                    net_random(), app->loss, now);
    } else {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        bool connected = false;
        if (fd >= 0 && set_nonblocking(fd)) {
            connected = connect(fd, (const struct sockaddr *)&player->address,
                                sizeof player->address) == 0;
        }
        if (fd < 0 || (!connected && errno != EINPROGRESS)) {
            if (fd >= 0)
                close(fd);
            return false;
        }
        channel_tcp(&app->game.channel, fd, &player->address, !connected, now);
    }
    app->game.open = true;
    return true;
}

/* Channels refer to themselves, so one is moved by rebuilding that pointer. */
static void move_link(Link *to, Link *from)
{
    *to = *from;
    if (to->channel.udp)
        to->channel.reliable.context = &to->channel;
    from->open = false;
}

void net_promote(App *app, Link *link)
{
    net_drop(&app->game);
    move_link(&app->game, link);
}

void net_retire(App *app, long now, long linger_ms)
{
    if (!app->game.open)
        return;
    Link *slot = free_slot(app);
    move_link(slot, &app->game);
    slot->closing = true;
    slot->deadline = now + linger_ms;
}

static void accept_connections(App *app, long now)
{
    for (int budget = MAX_PENDING; budget > 0; budget--) {
        struct sockaddr_in peer;
        socklen_t len = sizeof peer;
        int fd = accept(app->game_fd, (struct sockaddr *)&peer, &len);
        if (fd < 0)
            return;
        if (!set_nonblocking(fd)) {
            close(fd);
            continue;
        }
        Link *link = free_slot(app);
        channel_tcp(&link->channel, fd, &peer, false, now);
        link->open = true;
        link->deadline = now + HELLO_MS;
        log_event("connection from %s", inet_ntoa(peer.sin_addr));
    }
}

/* Hands everything a channel has received to whoever should read it. */
static void deliver(App *app, Link *link, long now)
{
    char line[LINE_LIMIT + 1];
    while (link->open && !link->closing && channel_receive(&link->channel, line)) {
        if (link == &app->game)
            app_message(app, line, now);
        else
            app_incoming(app, link, line, now);
    }
    if (!link->open || !channel_lost(&link->channel))
        return;
    if (link == &app->game)
        app_peer_lost(app);
    else
        net_drop(link);
}

static Link *find_udp_link(App *app, const struct sockaddr_in *from, uint32_t session)
{
    if (app->game.open && channel_matches(&app->game.channel, from, session))
        return &app->game;
    for (int i = 0; i < MAX_PENDING; i++)
        if (app->pending[i].open &&
            channel_matches(&app->pending[i].channel, from, session))
            return &app->pending[i];
    return NULL;
}

static void read_game_datagrams(App *app, long now)
{
    /* Bounded, so that a flood cannot starve the keyboard. */
    for (int budget = 64; budget > 0; budget--) {
        uint8_t data[DATAGRAM_LIMIT + 1];
        struct sockaddr_in from;
        socklen_t len = sizeof from;
        ssize_t n = recvfrom(app->game_fd, data, sizeof data, 0,
                             (struct sockaddr *)&from, &len);
        if (n < 0)
            return;

        int type;
        uint32_t session, seq;
        if (!datagram_inspect(data, (size_t)n, &type, &session, &seq))
            continue;
        log_event("udp received %s seq=%u from %s",
                  type == DATAGRAM_DATA  ? "DATA"
                  : type == DATAGRAM_ACK ? "ACK"
                                         : "PING",
                  (unsigned)seq, inet_ntoa(from.sin_addr));

        Link *link = find_udp_link(app, &from, session);
        if (link == NULL) {
            /* Only the first message of a new session can start one. */
            if (type != DATAGRAM_DATA || seq != 0)
                continue;
            link = free_slot(app);
            channel_udp(&link->channel, app->game_fd, &from, session, app->loss, now);
            link->open = true;
            link->deadline = now + HELLO_MS;
        }
        channel_datagram(&link->channel, data, (size_t)n, now);
        deliver(app, link, now);
    }
}

static void read_beacons(App *app, long now)
{
    for (int budget = 64; budget > 0; budget--) {
        uint8_t data[BEACON_LIMIT + 1];
        struct sockaddr_in from;
        socklen_t len = sizeof from;
        ssize_t n = recvfrom(app->discovery_fd, data, sizeof data, 0,
                             (struct sockaddr *)&from, &len);
        if (n < 0)
            return;

        Beacon beacon;
        if (!beacon_decode(data, (size_t)n, &beacon) ||
            beacon.instance == app->instance ||
            beacon.udp_mode != app->udp_mode)
            continue;
        if (lobby_update(&app->lobby, &beacon, &from, now))
            log_event("discovered \"%s\" at %s:%u", beacon.name,
                      inet_ntoa(from.sin_addr), beacon.port);
    }
}

static void send_beacon(App *app)
{
    Beacon beacon = {.instance = app->instance,
                     .port = app->game_port,
                     .udp_mode = app->udp_mode};
    strcpy(beacon.name, app->name);
    uint8_t data[BEACON_LIMIT];
    size_t len = beacon_encode(&beacon, data);

    struct sockaddr_in to = {.sin_family = AF_INET,
                             .sin_port = htons(app->discovery_port),
                             .sin_addr = app->broadcast};
    if (sendto(app->discovery_fd, data, len, 0, (struct sockaddr *)&to, sizeof to) < 0) {
        log_event("beacon not sent: %s", strerror(errno));
        if (app->state == STATE_LOBBY && !*app->notice)
            snprintf(app->notice, sizeof app->notice,
                     "Others cannot see you: %s", strerror(errno));
    } else {
        log_event("beacon sent");
    }
}

static void add_fd(struct pollfd *fds, int *count, int fd, short events)
{
    fds[*count] = (struct pollfd){.fd = fd, .events = events};
    (*count)++;
}

static short channel_events(const Channel *c)
{
    short events = 0;
    if (!c->eof && !c->connecting && !c->broken)
        events |= POLLIN;
    if (channel_wants_write(c))
        events |= POLLOUT;
    return events;
}

int net_poll_set(const App *app, struct pollfd *fds)
{
    int count = 0;
    add_fd(fds, &count, app->discovery_fd, POLLIN);
    add_fd(fds, &count, app->game_fd, POLLIN);
    if (app->udp_mode)
        return count;

    if (app->game.open)
        add_fd(fds, &count, app->game.channel.fd, channel_events(&app->game.channel));
    for (int i = 0; i < MAX_PENDING; i++)
        if (app->pending[i].open)
            add_fd(fds, &count, app->pending[i].channel.fd,
                   channel_events(&app->pending[i].channel));
    return count;
}

static short events_for(const struct pollfd *fds, int count, int fd)
{
    for (int i = 0; i < count; i++)
        if (fds[i].fd == fd)
            return fds[i].revents;
    return 0;
}

static void serve_tcp(App *app, Link *link, const struct pollfd *fds, int count,
                      long now)
{
    if (!link->open)
        return;
    short events = events_for(fds, count, link->channel.fd);
    if (events & (POLLOUT | POLLERR))
        channel_writable(&link->channel);
    if (events & (POLLIN | POLLHUP))
        channel_readable(&link->channel, now);
    if (link->closing)
        link->channel.in_len = 0; /* discard, but keep reading until it ends */
    if (events)
        deliver(app, link, now);
}

void net_dispatch(App *app, const struct pollfd *fds, int count, long now)
{
    if (events_for(fds, count, app->discovery_fd) & POLLIN)
        read_beacons(app, now);

    if (app->udp_mode) {
        if (events_for(fds, count, app->game_fd) & POLLIN)
            read_game_datagrams(app, now);
        return;
    }

    /* Existing channels first: accepting may reuse a closed descriptor. */
    serve_tcp(app, &app->game, fds, count, now);
    for (int i = 0; i < MAX_PENDING; i++)
        serve_tcp(app, &app->pending[i], fds, count, now);
    if (events_for(fds, count, app->game_fd) & POLLIN)
        accept_connections(app, now);
}

void net_tick(App *app, long now)
{
    bool advertising = app->state == STATE_LOBBY || app->state == STATE_CALLING ||
                       app->state == STATE_ASKED;
    if (advertising && now >= app->next_beacon) {
        send_beacon(app);
        app->next_beacon = now + BEACON_MS;
    }
    lobby_expire(&app->lobby, now);

    if (app->game.open) {
        channel_tick(&app->game.channel, now);
        deliver(app, &app->game, now);
    }
    for (int i = 0; i < MAX_PENDING; i++) {
        Link *link = &app->pending[i];
        if (!link->open)
            continue;
        if (link->shut)
            link->channel.last_ping = now; /* no keepalives after shutdown */
        channel_tick(&link->channel, now);
        /*
         * Closing a TCP socket with unread input resets the connection and can
         * destroy data the peer has not read yet. So finish our side first and
         * keep reading until the peer finishes too.
         */
        if (link->closing && !link->shut && !link->channel.udp &&
            channel_flushed(&link->channel)) {
            shutdown(link->channel.fd, SHUT_WR);
            link->shut = true;
        }
        if (now >= link->deadline || channel_lost(&link->channel))
            net_drop(link);
    }
}
