#ifndef APP_H
#define APP_H

/* The program's state. net.c moves bytes, app.c decides what they mean. */

#include "channel.h"
#include "lobby.h"
#include "rules.h"

#define MAX_PENDING 8
/* An incoming connection must say who it is within this time. */
#define HELLO_MS 5000
#define ANSWER_MS 30000
#define BEACON_MS 2000

typedef enum {
    STATE_NAME,    /* asking for our name */
    STATE_LOBBY,
    STATE_CALLING, /* we challenged someone */
    STATE_ASKED,   /* someone challenged us */
    /* The one who challenges sets the code (mastermind). */
    STATE_SECRET,
    STATE_AWAIT_GUESS,
    STATE_FEEDBACK,
    /* The one challenged breaks it (codebreaker). */
    STATE_AWAIT_READY,
    STATE_GUESS,
    STATE_AWAIT_FEEDBACK,
    STATE_AWAIT_REVEAL,

    STATE_OVER /* result or disconnection on screen */
} State;

/* A channel that is not the current game: unidentified or being shut down. */
typedef struct {
    bool open;
    bool closing; /* nothing more is read from it */
    bool shut;    /* TCP: our side of the connection is finished */
    long deadline;
    Channel channel;
} Link;

typedef struct {
    /* settings */
    bool udp_mode;
    int loss;
    uint16_t discovery_port;
    struct in_addr broadcast;

    /* sockets */
    int discovery_fd;
    int game_fd; /* TCP listener, or the UDP socket for all game traffic */
    uint16_t game_port;
    uint32_t instance;

    State state;
    bool quit;
    char name[NAME_LIMIT + 1];
    char opponent[NAME_LIMIT + 1];
    char notice[128];
    long deadline, next_beacon;

    Lobby lobby;
    Board board;
    bool mastermind;
    char secret[CODE_LENGTH + 1]; /* empty while the codebreaker plays */
    char guess[CODE_LENGTH + 1];

    Link game; /* the opponent, while there is one */
    Link pending[MAX_PENDING];
} App;

/* A line typed by the user. */
void app_input(App *app, const char *line, long now);
/* A line from the current opponent. */
void app_message(App *app, const char *line, long now);
/* The current opponent's channel has failed. */
void app_peer_lost(App *app);
/* The first message of an incoming channel. */
void app_incoming(App *app, Link *link, const char *line, long now);
void app_tick(App *app, long now);
/* Tells the opponent we are leaving. */
void app_leave(App *app, long now);

#endif
