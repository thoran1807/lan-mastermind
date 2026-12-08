#include "wire.h"

#include <stdio.h>
#include <string.h>

#include "rules.h"

static const char *const verbs[] = {
    [MSG_CHALLENGE] = "CHALLENGE", [MSG_ACCEPT] = "ACCEPT",
    [MSG_DECLINE] = "DECLINE",     [MSG_READY] = "READY",
    [MSG_GUESS] = "GUESS",         [MSG_FEEDBACK] = "FEEDBACK",
    [MSG_REVEAL] = "REVEAL",       [MSG_PING] = "PING",
    [MSG_BYE] = "BYE",
};

static bool argument_is_valid(MessageType type, const char *arg)
{
    switch (type) {
    case MSG_CHALLENGE: {
        char name[NAME_LIMIT + 1];
        return strlen(arg) <= NAME_LIMIT && name_clean(name, arg, strlen(arg)) &&
               strcmp(name, arg) == 0;
    }
    case MSG_DECLINE:
        return strcmp(arg, "no") == 0 || strcmp(arg, "busy") == 0;
    case MSG_GUESS:
    case MSG_REVEAL:
        return code_is_valid(arg);
    case MSG_FEEDBACK:
        return pegs_are_valid(arg);
    default:
        return *arg == '\0';
    }
}

Message message_parse(const char *line)
{
    Message message = {.type = MSG_INVALID};
    size_t verb_len = strcspn(line, " ");
    const char *arg = line[verb_len] ? line + verb_len + 1 : "";
    if (strlen(arg) > NAME_LIMIT || (line[verb_len] && !*arg))
        return message;

    for (int type = 0; type < MSG_INVALID; type++) {
        if (strlen(verbs[type]) == verb_len &&
            strncmp(line, verbs[type], verb_len) == 0 &&
            argument_is_valid((MessageType)type, arg)) {
            message.type = (MessageType)type;
            strcpy(message.arg, arg);
            break;
        }
    }
    return message;
}

void message_format(char line[LINE_LIMIT + 1], MessageType type, const char *arg)
{
    snprintf(line, LINE_LIMIT + 1, "%s%s%s", verbs[type], arg ? " " : "",
             arg ? arg : "");
}

bool name_clean(char out[NAME_LIMIT + 1], const char *in, size_t len)
{
    size_t used = 0;
    for (size_t i = 0; i < len && used < NAME_LIMIT; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c >= 0x20 && c < 0x7f && !(c == ' ' && used == 0))
            out[used++] = (char)c;
    }
    while (used > 0 && out[used - 1] == ' ')
        used--;
    out[used] = '\0';
    return used > 0;
}

void put_u16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)(value >> 8);
    out[1] = (uint8_t)value;
}

void put_u32(uint8_t *out, uint32_t value)
{
    put_u16(out, (uint16_t)(value >> 16));
    put_u16(out + 2, (uint16_t)value);
}

uint16_t get_u16(const uint8_t *in)
{
    return (uint16_t)((in[0] << 8) | in[1]);
}

uint32_t get_u32(const uint8_t *in)
{
    return ((uint32_t)get_u16(in) << 16) | get_u16(in + 2);
}

size_t beacon_encode(const Beacon *beacon, uint8_t out[BEACON_LIMIT])
{
    size_t len = strlen(beacon->name);
    memcpy(out, "MSTM", 4);
    out[4] = BEACON_VERSION;
    out[5] = beacon->udp_mode ? BEACON_UDP : 0;
    put_u32(out + 6, beacon->instance);
    put_u16(out + 10, beacon->port);
    out[12] = (uint8_t)len;
    memcpy(out + BEACON_HEADER, beacon->name, len);
    return BEACON_HEADER + len;
}

bool beacon_decode(const uint8_t *data, size_t len, Beacon *beacon)
{
    if (len < BEACON_HEADER || memcmp(data, "MSTM", 4) != 0 ||
        data[4] != BEACON_VERSION)
        return false;
    size_t name_len = data[12];
    if (name_len > NAME_LIMIT || len != BEACON_HEADER + name_len)
        return false;

    beacon->udp_mode = data[5] & BEACON_UDP;
    beacon->instance = get_u32(data + 6);
    beacon->port = get_u16(data + 10);
    return beacon->port != 0 &&
           name_clean(beacon->name, (const char *)data + BEACON_HEADER, name_len);
}
