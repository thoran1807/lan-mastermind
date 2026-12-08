/*
 * Rules, wire formats and the reliable layer, with no sockets involved. The
 * network is simulated, so loss and reordering are repeatable from a seed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "reliable.h"
#include "rules.h"
#include "wire.h"

static int failures;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__,       \
                    #condition);                                             \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void check_score(const char *secret, const char *guess, const char *want)
{
    char pegs[CODE_LENGTH + 1];
    score_to_pegs(score_guess(secret, guess), pegs);
    if (strcmp(pegs, want) != 0) {
        fprintf(stderr, "score(%s, %s) = %s, want %s\n", secret, guess, pegs, want);
        failures++;
    }
}

/* The textbook definition, written independently of the implementation. */
static Score slow_score(const char *secret, const char *guess)
{
    Score score = {0, 0};
    bool used_secret[CODE_LENGTH] = {0}, used_guess[CODE_LENGTH] = {0};
    for (int i = 0; i < CODE_LENGTH; i++) {
        if (secret[i] == guess[i]) {
            score.exact++;
            used_secret[i] = used_guess[i] = true;
        }
    }
    for (int g = 0; g < CODE_LENGTH; g++) {
        for (int s = 0; s < CODE_LENGTH && !used_guess[g]; s++) {
            if (!used_secret[s] && secret[s] == guess[g]) {
                score.partial++;
                used_secret[s] = used_guess[g] = true;
            }
        }
    }
    return score;
}

static void test_rules(void)
{
    check_score("12345", "12345", "xxxxx");
    check_score("12345", "54321", "xoooo");
    check_score("12345", "67890", "-----");
    check_score("11234", "11111", "xx---");
    check_score("12222", "21111", "oo---");
    check_score("00000", "00001", "xxxx-");

    srand(1);
    for (int round = 0; round < 200000; round++) {
        char secret[CODE_LENGTH + 1] = {0}, guess[CODE_LENGTH + 1] = {0};
        int digits = 2 + rand() % 9; /* few digits give many repeats */
        for (int i = 0; i < CODE_LENGTH; i++) {
            secret[i] = (char)('0' + rand() % digits);
            guess[i] = (char)('0' + rand() % digits);
        }
        CHECK(score_equal(score_guess(secret, guess), slow_score(secret, guess)));
    }

    CHECK(code_is_valid("09090"));
    CHECK(!code_is_valid("1234"));
    CHECK(!code_is_valid("123456"));
    CHECK(!code_is_valid("1234a"));
    CHECK(pegs_are_valid("ox---"));
    CHECK(!pegs_are_valid("ox--"));
    CHECK(!pegs_are_valid("OX---"));

    Board board = {0};
    board_add(&board, "11111", "x----");
    CHECK(!board_finished(&board));
    CHECK(board_honest(&board, "12345"));
    CHECK(!board_honest(&board, "99999"));
    board_add(&board, "12345", "xxxxx");
    CHECK(board_solved(&board) && board_finished(&board));
    Board full = {0};
    for (int i = 0; i < MAX_ATTEMPTS + 3; i++)
        board_add(&full, "00000", "-----");
    CHECK(full.count == MAX_ATTEMPTS && board_finished(&full) && !board_solved(&full));
}

static void test_wire(void)
{
    CHECK(message_parse("GUESS 12345").type == MSG_GUESS);
    CHECK(strcmp(message_parse("CHALLENGE John Smith").arg, "John Smith") == 0);
    CHECK(message_parse("FEEDBACK ox---").type == MSG_FEEDBACK);
    CHECK(message_parse("ACCEPT").type == MSG_ACCEPT);

    const char *bad[] = {
        "", " ", "GUESS", "GUESS ", "GUESS 1", "GUESS 123456", "GUESS abcde",
        "guess 12345", "GUESSS 12345", "ACCEPT now", "FEEDBACK xxxx?",
        "DECLINE maybe", "CHALLENGE ", "CHALLENGE \x1b[2J", "REVEAL",
        "CHALLENGE aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        CHECK(message_parse(bad[i]).type == MSG_INVALID);

    char name[NAME_LIMIT + 1];
    CHECK(name_clean(name, "  Bo\x1b[31mb  ", 11) && strchr(name, '\x1b') == NULL);
    CHECK(!name_clean(name, " \t\n", 3));

    Beacon sent = {.instance = 0xdeadbeef, .port = 4000, .udp_mode = true};
    strcpy(sent.name, "Ana Maria");
    uint8_t packet[BEACON_LIMIT];
    size_t len = beacon_encode(&sent, packet);
    Beacon got;
    CHECK(beacon_decode(packet, len, &got));
    CHECK(got.instance == sent.instance && got.port == 4000 && got.udp_mode);
    CHECK(strcmp(got.name, "Ana Maria") == 0);
    CHECK(!beacon_decode(packet, len - 1, &got));
    CHECK(!beacon_decode(packet, len + 1, &got));
    packet[0] = 'X';
    CHECK(!beacon_decode(packet, len, &got));

    /* Random bytes must never be read out of bounds. */
    for (int round = 0; round < 100000; round++) {
        size_t size = (size_t)(rand() % 50);
        uint8_t *junk = malloc(size ? size : 1);
        for (size_t i = 0; i < size; i++)
            junk[i] = (uint8_t)rand();
        if (size > 5 && rand() % 2)
            memcpy(junk, "MSTM\1", 5);
        beacon_decode(junk, size, &got);
        free(junk);
    }
}

/* A link that loses, duplicates and reorders datagrams. */
typedef struct {
    struct {
        uint8_t data[DATAGRAM_LIMIT];
        size_t len;
        int to;
    } queue[4096];
    size_t count;
    int loss, duplicate;
} Network;

typedef struct {
    Network *network;
    int other;
} Port;

static void transmit(void *context, const uint8_t *data, size_t len)
{
    const Port *port = context;
    Network *network = port->network;
    int copies = 1 + (rand() % 100 < network->duplicate);
    while (copies--) {
        if (rand() % 100 < network->loss || network->count == 4096)
            continue;
        memcpy(network->queue[network->count].data, data, len);
        network->queue[network->count].len = len;
        network->queue[network->count].to = port->other;
        network->count++;
    }
}

/* Sends numbered messages both ways and checks each side receives them all,
 * once, in order. Returns the number of retransmissions. */
static unsigned long exchange(unsigned seed, int loss, uint32_t first_seq)
{
    enum { MESSAGES = 60 };
    static Network network;
    memset(&network, 0, sizeof network);
    network.loss = loss;
    network.duplicate = 20;
    srand(seed);

    Reliable side[2];
    Port port[2] = {{&network, 1}, {&network, 0}};
    int sent[2] = {0}, received[2] = {0};
    for (int i = 0; i < 2; i++) {
        reliable_init(&side[i], 42, transmit, &port[i]);
        side[i].next_send = side[i].next_deliver = first_seq;
    }

    long now = 0;
    for (; now < 600000; now += 10) {
        for (int i = 0; i < 2; i++) {
            char message[LINE_LIMIT + 1];
            /* From 3 to 63 bytes, so between one and four chunks. */
            snprintf(message, sizeof message, "%02d %.*s", sent[i], sent[i] % 61,
                     "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ012345678");
            if (sent[i] < MESSAGES && reliable_send(&side[i], message, now))
                sent[i]++;
            reliable_tick(&side[i], now);
        }

        /* Deliver in random order, leaving some datagrams for later. */
        size_t deliveries = network.count ? (size_t)rand() % network.count + 1 : 0;
        while (deliveries--) {
            size_t pick = (size_t)rand() % network.count;
            int to = network.queue[pick].to;
            CHECK(reliable_receive(&side[to], network.queue[pick].data,
                                   network.queue[pick].len));
            network.queue[pick] = network.queue[--network.count];

            char message[LINE_LIMIT + 1];
            while (reliable_next(&side[to], message)) {
                char want[LINE_LIMIT + 1];
                snprintf(want, sizeof want, "%02d %.*s", received[to],
                         received[to] % 61,
                         "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ012345678");
                CHECK(strcmp(message, want) == 0);
                received[to]++;
            }
        }

        if (received[0] == MESSAGES && received[1] == MESSAGES &&
            reliable_idle(&side[0]) && reliable_idle(&side[1]))
            break;
    }
    CHECK(received[0] == MESSAGES && received[1] == MESSAGES);
    CHECK(reliable_idle(&side[0]) && reliable_idle(&side[1]));
    return side[0].resent + side[1].resent;
}

static void discard(void *context, const uint8_t *data, size_t len)
{
    (void)context;
    (void)data;
    (void)len;
}

static void test_reliable(void)
{
    for (unsigned seed = 1; seed <= 100; seed++)
        exchange(seed, (int)(seed % 6) * 10, 0);
    exchange(7, 30, UINT32_MAX - 20); /* sequence numbers wrap around */
    CHECK(exchange(3, 40, 0) > 0);

    Reliable r;
    reliable_init(&r, 9, discard, NULL);
    CHECK(!reliable_send(&r, "", 0));
    for (int i = 0; i < WINDOW; i++)
        CHECK(reliable_send(&r, "hello", 0));
    CHECK(!reliable_send(&r, "one too many", 0));

    /* Hostile datagrams, including well-formed headers with wild fields. */
    srand(5);
    for (int round = 0; round < 300000; round++) {
        size_t size = (size_t)(rand() % (DATAGRAM_LIMIT + 4));
        uint8_t *junk = malloc(size ? size : 1);
        for (size_t i = 0; i < size; i++)
            junk[i] = (uint8_t)(rand() % (rand() % 2 ? 256 : 6));
        if (size >= DATAGRAM_HEADER) {
            memcpy(junk, "MM", 2);
            junk[2] = (uint8_t)(1 + rand() % 3);
            put_u32(junk + 3, 9);
            junk[13] = (uint8_t)(size - DATAGRAM_HEADER);
        }
        reliable_receive(&r, junk, size);
        char message[LINE_LIMIT + 1];
        while (reliable_next(&r, message))
            CHECK(strlen(message) <= LINE_LIMIT);
        free(junk);
    }
}

int main(void)
{
    test_rules();
    test_wire();
    test_reliable();
    if (failures) {
        fprintf(stderr, "%d checks failed\n", failures);
        return 1;
    }
    puts("core tests passed");
    return 0;
}
