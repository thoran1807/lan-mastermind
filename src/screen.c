#include "screen.h"

#include <arpa/inet.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Clear to end of line, then move to the next. */
#define EOL "\033[K\r\n"

typedef struct {
    char *data;
    size_t len;
} Text;

static void add(Text *text, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static void add(Text *text, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(text->data + text->len, SCREEN_LIMIT - text->len, format, args);
    va_end(args);
    if (n > 0)
        text->len += (size_t)n < SCREEN_LIMIT - text->len
                         ? (size_t)n
                         : SCREEN_LIMIT - text->len - 1;
}

static void add_pegs(Text *text, const char *pegs, bool color)
{
    for (; *pegs; pegs++) {
        int shade = *pegs == 'x' ? 32 : *pegs == 'o' ? 33 : 31;
        if (color)
            add(text, "\033[1;%dm%c\033[0m", shade, *pegs);
        else
            add(text, "%c", *pegs);
    }
}

static void add_board(Text *text, const App *app, bool color)
{
    for (int i = 0; i < MAX_ATTEMPTS; i++) {
        if (i < app->board.count) {
            add(text, "  %s  ", app->board.guess[i]);
            add_pegs(text, app->board.pegs[i], color);
            add(text, EOL);
        } else {
            add(text, "  *****  *****" EOL);
        }
    }
    add(text, "  -----" EOL "  %s" EOL EOL, *app->secret ? app->secret : "*****");
    int left = MAX_ATTEMPTS - app->board.count;
    add(text, "%d attempt%s left" EOL, left, left == 1 ? "" : "s");
}

static void add_lobby(Text *text, const App *app, long now)
{
    add(text, "Players online" EOL);
    add(text, "%-4s %-31s %-15s %-6s %s" EOL, "ID", "Name", "IP Addr", "Port",
        "Last Seen");
    for (int i = 0; i < app->lobby.count; i++) {
        const Player *p = &app->lobby.players[i];
        add(text, "%-4d %-31s %-15s %-6u %ld s ago" EOL, p->id, p->name,
            inet_ntoa(p->address.sin_addr), ntohs(p->address.sin_port),
            (now - p->last_seen) / 1000);
    }
    if (app->lobby.count == 0)
        add(text, "(nobody yet)" EOL);
    add(text, "________________________________________________________________" EOL);
}

void screen_render(char out[SCREEN_LIMIT], const App *app, const char *typed,
                   bool color, long now)
{
    Text text = {.data = out};
    out[0] = '\0';
    const char *mode = app->udp_mode ? "UDP" : "TCP";
    bool playing = app->state >= STATE_SECRET;

    add(&text, "\033[H");
    if (app->state == STATE_NAME)
        add(&text, "MASTERMIND (%s)" EOL EOL, mode);
    else if (playing)
        add(&text, "MASTERMIND (%s)  %s vs %s: you %s the code" EOL EOL, mode,
            app->name, app->opponent, app->mastermind ? "set" : "break");
    else
        add(&text, "MASTERMIND (%s)  %s" EOL EOL, mode, app->name);

    if (playing)
        add_board(&text, app, color);
    else if (app->state != STATE_NAME)
        add_lobby(&text, app, now);

    if (*app->notice)
        add(&text, "%s" EOL, app->notice);

    switch (app->state) {
    case STATE_NAME:
        add(&text, "Enter your name: ");
        break;
    case STATE_LOBBY:
        add(&text, "Commands: challenge <ID>, quit" EOL "> ");
        break;
    case STATE_CALLING:
        add(&text, "Waiting for %s to answer. Type cancel to withdraw." EOL "> ",
            app->opponent);
        break;
    case STATE_ASKED:
        add(&text, "%s challenges you. Accept? (yes/no): ", app->opponent);
        break;
    case STATE_SECRET:
        add(&text, "Choose the secret code (5 digits): ");
        break;
    case STATE_AWAIT_GUESS:
        add(&text, "Waiting for %s to guess... ", app->opponent);
        break;
    case STATE_FEEDBACK: {
        char pegs[CODE_LENGTH + 1];
        score_to_pegs(score_guess(app->secret, app->guess), pegs);
        add(&text, "%s guessed %s. Your feedback (Enter for %s): ", app->opponent,
            app->guess, pegs);
        break;
    }
    case STATE_AWAIT_READY:
        add(&text, "Waiting for %s to choose a code... ", app->opponent);
        break;
    case STATE_GUESS:
        add(&text, "Your guess (5 digits): ");
        break;
    case STATE_AWAIT_FEEDBACK:
        add(&text, "Sent %s. Waiting for feedback... ", app->guess);
        break;
    case STATE_AWAIT_REVEAL:
        add(&text, "Waiting for the code to be revealed... ");
        break;
    case STATE_OVER:
        add(&text, strstr(app->notice, "Press enter") ? "> "
                                                      : "Press enter to go home. ");
        break;
    }
    add(&text, "%s\033[K\033[J", typed);
}
