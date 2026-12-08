#include "channel.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "log.h"

static void reset(Channel *c, bool udp, int fd, const struct sockaddr_in *peer,
                  long now)
{
    memset(c, 0, sizeof *c);
    c->udp = udp;
    c->fd = fd;
    c->peer = *peer;
    c->last_heard = c->last_ping = now;
}

static void send_datagram(void *context, const uint8_t *data, size_t len)
{
    const Channel *c = context;
    bool dropped = c->loss > 0 && rand() % 100 < c->loss;
    log_event("udp send %s seq=%u chunk=%d%s",
              data[2] == DATAGRAM_DATA  ? "DATA"
              : data[2] == DATAGRAM_ACK ? "ACK"
                                        : "PING",
              (unsigned)get_u32(data + 7), data[11],
              dropped ? " (dropped by --loss)" : "");
    /* A failed send is the same as a lost datagram: it will be repeated. */
    if (!dropped)
        (void)sendto(c->fd, data, len, 0, (const struct sockaddr *)&c->peer,
                     sizeof c->peer);
}

void channel_tcp(Channel *c, int fd, const struct sockaddr_in *peer,
                 bool connecting, long now)
{
    reset(c, false, fd, peer, now);
    c->connecting = connecting;
}

void channel_udp(Channel *c, int fd, const struct sockaddr_in *peer,
                 uint32_t session, int loss, long now)
{
    reset(c, true, fd, peer, now);
    c->loss = loss;
    reliable_init(&c->reliable, session, send_datagram, c);
}

static void flush(Channel *c)
{
    while (!c->broken && !c->connecting && c->out_len > 0) {
        ssize_t n = send(c->fd, c->out, c->out_len, MSG_NOSIGNAL);
        if (n > 0) {
            c->out_len -= (size_t)n;
            memmove(c->out, c->out + n, c->out_len);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
                c->broken = true;
            return;
        }
    }
}

static bool queue_line(Channel *c, const char *line)
{
    size_t len = strlen(line);
    if (c->broken || c->out_len + len + 1 > sizeof c->out)
        return false;
    memcpy(c->out + c->out_len, line, len);
    c->out_len += len;
    c->out[c->out_len++] = '\n';
    flush(c);
    return !c->broken;
}

bool channel_send(Channel *c, const char *line, long now)
{
    log_event("send \"%s\"", line);
    bool ok = c->udp ? reliable_send(&c->reliable, line, now) : queue_line(c, line);
    if (!ok)
        c->broken = true;
    return ok;
}

/* Moves one complete line out of the TCP input buffer. */
static bool take_line(Channel *c, char line[LINE_LIMIT + 1])
{
    char *newline = memchr(c->in, '\n', c->in_len);
    if (newline == NULL) {
        if (c->in_len > LINE_LIMIT)
            c->broken = true;
        return false;
    }
    size_t len = (size_t)(newline - c->in);
    if (len > LINE_LIMIT || memchr(c->in, '\0', len) != NULL) {
        c->broken = true;
        return false;
    }
    memcpy(line, c->in, len);
    line[len] = '\0';
    c->in_len -= len + 1;
    memmove(c->in, newline + 1, c->in_len);
    return true;
}

bool channel_receive(Channel *c, char line[LINE_LIMIT + 1])
{
    for (;;) {
        if (c->broken)
            return false;
        if (!(c->udp ? reliable_next(&c->reliable, line) : take_line(c, line)))
            return false;
        if (strcmp(line, "PING") != 0) {
            log_event("received \"%s\"", line);
            return true;
        }
    }
}

void channel_readable(Channel *c, long now)
{
    while (!c->eof && !c->broken && c->in_len < sizeof c->in) {
        ssize_t n = recv(c->fd, c->in + c->in_len, sizeof c->in - c->in_len, 0);
        if (n > 0) {
            c->in_len += (size_t)n;
            c->last_heard = now;
        } else if (n == 0) {
            c->eof = true;
        } else if (errno != EINTR) {
            if (errno != EAGAIN && errno != EWOULDBLOCK)
                c->broken = true;
            return;
        }
    }
}

void channel_writable(Channel *c)
{
    if (c->connecting) {
        int error = 0;
        socklen_t len = sizeof error;
        if (getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &error, &len) < 0 || error != 0) {
            c->broken = true;
            return;
        }
        c->connecting = false;
    }
    flush(c);
}

void channel_datagram(Channel *c, const uint8_t *data, size_t len, long now)
{
    if (reliable_receive(&c->reliable, data, len))
        c->last_heard = now;
}

bool channel_matches(const Channel *c, const struct sockaddr_in *from,
                     uint32_t session)
{
    return c->udp && c->reliable.session == session &&
           c->peer.sin_addr.s_addr == from->sin_addr.s_addr &&
           c->peer.sin_port == from->sin_port;
}

void channel_tick(Channel *c, long now)
{
    if (now - c->last_heard > SILENCE_MS)
        c->broken = true;
    if (c->broken)
        return;

    if (c->udp)
        reliable_tick(&c->reliable, now);
    if (now - c->last_ping >= HEARTBEAT_MS) {
        c->last_ping = now;
        if (c->udp)
            reliable_ping(&c->reliable);
        else if (!c->connecting && c->out_len == 0)
            queue_line(c, "PING");
    }
}

bool channel_wants_write(const Channel *c)
{
    return !c->udp && !c->broken && (c->connecting || c->out_len > 0);
}

bool channel_flushed(const Channel *c)
{
    return c->udp ? reliable_idle(&c->reliable) : !c->connecting && c->out_len == 0;
}

bool channel_lost(const Channel *c)
{
    if (c->broken)
        return true;
    return !c->udp && c->eof && memchr(c->in, '\n', c->in_len) == NULL;
}

void channel_close(Channel *c)
{
    if (!c->udp && c->fd >= 0)
        close(c->fd);
    c->fd = -1;
}
