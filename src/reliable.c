#include "reliable.h"

#include <string.h>

static void write_header(uint8_t *out, int type, uint32_t session, uint32_t seq,
                         int index, int count, size_t len)
{
    out[0] = 'M';
    out[1] = 'M';
    out[2] = (uint8_t)type;
    put_u32(out + 3, session);
    put_u32(out + 7, seq);
    out[11] = (uint8_t)index;
    out[12] = (uint8_t)count;
    out[13] = (uint8_t)len;
}

bool datagram_inspect(const uint8_t *data, size_t len, int *type,
                      uint32_t *session, uint32_t *seq)
{
    if (len < DATAGRAM_HEADER || len > DATAGRAM_LIMIT || data[0] != 'M' ||
        data[1] != 'M' || len != (size_t)DATAGRAM_HEADER + data[13])
        return false;
    *type = data[2];
    *session = get_u32(data + 3);
    *seq = get_u32(data + 7);
    return true;
}

void reliable_init(Reliable *r, uint32_t session, SendDatagram send, void *context)
{
    memset(r, 0, sizeof *r);
    r->session = session;
    r->send = send;
    r->context = context;
}

static void send_chunk(Reliable *r, Slot *slot, int index, long now)
{
    uint8_t datagram[DATAGRAM_LIMIT];
    size_t offset = (size_t)index * CHUNK_SIZE;
    size_t len = slot->len - offset < CHUNK_SIZE ? slot->len - offset : CHUNK_SIZE;
    write_header(datagram, DATAGRAM_DATA, r->session, slot->seq, index, slot->count,
                 len);
    memcpy(datagram + DATAGRAM_HEADER, slot->data + offset, len);
    slot->sent_at[index] = now;
    r->send(r->context, datagram, DATAGRAM_HEADER + len);
}

static void send_control(Reliable *r, int type, uint32_t seq, int index)
{
    uint8_t datagram[DATAGRAM_HEADER];
    write_header(datagram, type, r->session, seq, index, 0, 0);
    r->send(r->context, datagram, sizeof datagram);
}

bool reliable_send(Reliable *r, const char *message, long now)
{
    size_t len = strlen(message);
    Slot *slot = &r->out[r->next_send % WINDOW];
    if (len == 0 || len > LINE_LIMIT || slot->count != 0)
        return false;

    slot->seq = r->next_send++;
    slot->count = (uint8_t)((len + CHUNK_SIZE - 1) / CHUNK_SIZE);
    slot->done = 0;
    slot->len = len;
    memcpy(slot->data, message, len);

    /* Pipelined: no chunk waits for the previous one to be acknowledged. */
    for (int i = 0; i < slot->count; i++)
        send_chunk(r, slot, i, now);
    return true;
}

void reliable_tick(Reliable *r, long now)
{
    for (int s = 0; s < WINDOW; s++) {
        Slot *slot = &r->out[s];
        for (int i = 0; i < slot->count; i++) {
            if (!(slot->done & (1u << i)) && now - slot->sent_at[i] >= RESEND_MS) {
                r->resent++;
                send_chunk(r, slot, i, now);
            }
        }
    }
}

void reliable_ping(Reliable *r)
{
    send_control(r, DATAGRAM_PING, 0, 0);
}

static void take_ack(Reliable *r, uint32_t seq, int index)
{
    Slot *slot = &r->out[seq % WINDOW];
    if (slot->count == 0 || slot->seq != seq || index >= slot->count)
        return;
    slot->done |= (uint8_t)(1u << index);
    if (slot->done == (1u << slot->count) - 1)
        slot->count = 0;
}

static bool take_data(Reliable *r, uint32_t seq, int index, int count,
                      const uint8_t *payload, size_t len)
{
    /* Every chunk but the last is full, so offsets follow from the index. */
    if (count < 1 || count > MESSAGE_CHUNKS || index >= count || len == 0 ||
        (index < count - 1 && len != CHUNK_SIZE) ||
        (size_t)index * CHUNK_SIZE + len > LINE_LIMIT)
        return false;

    /* Signed difference, so that sequence numbers may wrap around. */
    int32_t ahead = (int32_t)(seq - r->next_deliver);
    if (ahead >= WINDOW)
        return true; /* no room yet: leave it unacknowledged */

    if (ahead >= 0) {
        Slot *slot = &r->in[seq % WINDOW];
        if (slot->count == 0) {
            slot->seq = seq;
            slot->count = (uint8_t)count;
            slot->done = 0;
            slot->len = 0;
        }
        if (slot->count != count)
            return false;
        memcpy(slot->data + (size_t)index * CHUNK_SIZE, payload, len);
        slot->done |= (uint8_t)(1u << index);
        if (index == count - 1)
            slot->len = (size_t)index * CHUNK_SIZE + len;
    }

    /* Duplicates are acknowledged too: the first ACK may have been lost. */
    send_control(r, DATAGRAM_ACK, seq, index);
    return true;
}

bool reliable_receive(Reliable *r, const uint8_t *data, size_t len)
{
    int type;
    uint32_t session, seq;
    if (!datagram_inspect(data, len, &type, &session, &seq) || session != r->session)
        return false;

    switch (type) {
    case DATAGRAM_DATA:
        return take_data(r, seq, data[11], data[12], data + DATAGRAM_HEADER,
                         data[13]);
    case DATAGRAM_ACK:
        take_ack(r, seq, data[11]);
        return true;
    case DATAGRAM_PING:
        return true;
    default:
        return false;
    }
}

bool reliable_next(Reliable *r, char message[LINE_LIMIT + 1])
{
    Slot *slot = &r->in[r->next_deliver % WINDOW];
    if (slot->count == 0 || slot->done != (1u << slot->count) - 1)
        return false;
    memcpy(message, slot->data, slot->len);
    message[slot->len] = '\0';
    slot->count = 0;
    r->next_deliver++;
    return true;
}

bool reliable_idle(const Reliable *r)
{
    for (int s = 0; s < WINDOW; s++)
        if (r->out[s].count != 0)
            return false;
    return true;
}
