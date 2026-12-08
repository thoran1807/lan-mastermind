#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "net.h"

/* How long a retired channel stays to finish delivering. */
#define LINGER_MS 2000

static void say(App *app, MessageType type, const char *arg, long now)
{
    char line[LINE_LIMIT + 1];
    message_format(line, type, arg);
    /* A failure marks the channel broken, which net.c then reports. */
    (void)channel_send(&app->game.channel, line, now);
}

static void notify(App *app, const char *text)
{
    snprintf(app->notice, sizeof app->notice, "%s", text);
}

/* notice formatted around the opponent's name */
static void notify_opponent(App *app, const char *format)
{
    snprintf(app->notice, sizeof app->notice, format, app->opponent);
}

static void enter_lobby(App *app, long now)
{
    app->state = STATE_LOBBY;
    app->next_beacon = now;
}

static void start_game(App *app, bool mastermind)
{
    app->mastermind = mastermind;
    memset(&app->board, 0, sizeof app->board);
    app->secret[0] = '\0';
    app->guess[0] = '\0';
    app->state = mastermind ? STATE_SECRET : STATE_AWAIT_READY;
}

static void challenge(App *app, const char *argument, long now)
{
    char *end;
    long id = strtol(argument, &end, 10);
    const Player *player =
        *argument && !*end && id > 0 && id <= app->lobby.last_id
            ? lobby_find(&app->lobby, (int)id)
            : NULL;
    if (player == NULL) {
        notify(app, "No player with that ID.");
        return;
    }
    strcpy(app->opponent, player->name);
    if (!net_dial(app, player, now)) {
        notify_opponent(app, "Could not connect to %s.");
        return;
    }
    say(app, MSG_CHALLENGE, app->name, now);
    app->state = STATE_CALLING;
    app->deadline = now + ANSWER_MS + HELLO_MS;
    notify(app, "");
}

static void give_feedback(App *app, const char *typed, long now)
{
    Score truth = score_guess(app->secret, app->guess);
    char pegs[CODE_LENGTH + 1];
    score_to_pegs(truth, pegs);

    if (*typed) {
        if (!pegs_are_valid(typed)) {
            notify(app, "Feedback is 5 characters from x, o and -.");
            return;
        }
        if (!score_equal(score_of_pegs(typed), truth)) {
            snprintf(app->notice, sizeof app->notice,
                     "That does not match your code. This guess scores %s.", pegs);
            return;
        }
        memcpy(pegs, typed, sizeof pegs);
    }

    board_add(&app->board, app->guess, pegs);
    say(app, MSG_FEEDBACK, pegs, now);
    notify(app, "");
    if (!board_finished(&app->board)) {
        app->state = STATE_AWAIT_GUESS;
        return;
    }
    say(app, MSG_REVEAL, app->secret, now);
    app->state = STATE_OVER;
    notify_opponent(app, board_solved(&app->board)
                             ? "%s cracked your code. You lose."
                             : "%s ran out of attempts. You win!");
    net_retire(app, now, SILENCE_MS);
}

void app_input(App *app, const char *line, long now)
{
    switch (app->state) {
    case STATE_NAME:
        if (name_clean(app->name, line, strlen(line))) {
            enter_lobby(app, now);
            notify(app, "");
        } else {
            notify(app, "Please type a name.");
        }
        break;

    case STATE_LOBBY:
        if (strcmp(line, "quit") == 0)
            app->quit = true;
        else if (strncmp(line, "challenge ", 10) == 0)
            challenge(app, line + 10, now);
        else if (*line)
            notify(app, "Commands: challenge <ID>, quit");
        break;

    case STATE_CALLING:
        if (strcmp(line, "quit") == 0) {
            app->quit = true;
        } else if (strcmp(line, "cancel") == 0) {
            say(app, MSG_BYE, NULL, now);
            net_retire(app, now, LINGER_MS);
            enter_lobby(app, now);
            notify(app, "Challenge withdrawn.");
        }
        break;

    case STATE_ASKED:
        if (strcmp(line, "yes") == 0 || strcmp(line, "y") == 0) {
            say(app, MSG_ACCEPT, NULL, now);
            start_game(app, false);
            notify(app, "");
        } else if (strcmp(line, "no") == 0 || strcmp(line, "n") == 0) {
            say(app, MSG_DECLINE, "no", now);
            net_retire(app, now, SILENCE_MS);
            enter_lobby(app, now);
            notify(app, "Challenge declined.");
        } else {
            notify(app, "Type yes or no.");
        }
        break;

    case STATE_SECRET:
        if (!code_is_valid(line)) {
            notify(app, "The code is exactly 5 digits.");
            break;
        }
        memcpy(app->secret, line, sizeof app->secret);
        say(app, MSG_READY, NULL, now);
        app->state = STATE_AWAIT_GUESS;
        notify(app, "");
        break;

    case STATE_GUESS:
        if (!code_is_valid(line)) {
            notify(app, "A guess is exactly 5 digits.");
            break;
        }
        memcpy(app->guess, line, sizeof app->guess);
        say(app, MSG_GUESS, app->guess, now);
        app->state = STATE_AWAIT_FEEDBACK;
        notify(app, "");
        break;

    case STATE_FEEDBACK:
        give_feedback(app, line, now);
        break;

    case STATE_OVER:
        enter_lobby(app, now);
        notify(app, "");
        break;

    default: /* waiting for the opponent: nothing to type */
        break;
    }
}

/* The opponent broke the protocol: end the game rather than guess. */
static void reject_opponent(App *app, const char *line)
{
    log_event("unexpected message \"%s\"", line);
    net_drop(&app->game);
    app->state = STATE_OVER;
    notify_opponent(app, "%s sent an invalid message. Press enter to go home.");
}

void app_message(App *app, const char *line, long now)
{
    Message message = message_parse(line);
    if (message.type == MSG_BYE) {
        app_peer_lost(app);
        return;
    }

    switch (app->state) {
    case STATE_CALLING:
        if (message.type == MSG_ACCEPT) {
            start_game(app, true);
            notify_opponent(app, "%s accepted.");
        } else if (message.type == MSG_DECLINE) {
            net_retire(app, now, LINGER_MS);
            enter_lobby(app, now);
            notify_opponent(app, strcmp(message.arg, "busy") == 0
                                     ? "%s is busy."
                                     : "%s declined.");
        } else {
            reject_opponent(app, line);
        }
        break;

    case STATE_AWAIT_GUESS:
        if (message.type != MSG_GUESS) {
            reject_opponent(app, line);
            break;
        }
        memcpy(app->guess, message.arg, sizeof app->guess);
        app->state = STATE_FEEDBACK;
        break;

    case STATE_AWAIT_READY:
        if (message.type == MSG_READY)
            app->state = STATE_GUESS;
        else
            reject_opponent(app, line);
        break;

    case STATE_AWAIT_FEEDBACK:
        if (message.type != MSG_FEEDBACK) {
            reject_opponent(app, line);
            break;
        }
        board_add(&app->board, app->guess, message.arg);
        app->state = board_finished(&app->board) ? STATE_AWAIT_REVEAL : STATE_GUESS;
        break;

    case STATE_AWAIT_REVEAL:
        if (message.type != MSG_REVEAL) {
            reject_opponent(app, line);
            break;
        }
        memcpy(app->secret, message.arg, sizeof app->secret);
        app->state = STATE_OVER;
        if (!board_honest(&app->board, app->secret))
            notify_opponent(app, "%s gave feedback that does not match the code!");
        else if (board_solved(&app->board))
            snprintf(app->notice, sizeof app->notice,
                     "You cracked it in %d. You win!", app->board.count);
        else
            notify(app, "Out of attempts. You lose.");
        net_retire(app, now, LINGER_MS);
        break;

    default:
        reject_opponent(app, line);
        break;
    }
}

void app_peer_lost(App *app)
{
    net_drop(&app->game);
    switch (app->state) {
    case STATE_NAME:
    case STATE_LOBBY:
    case STATE_OVER:
        break;
    case STATE_ASKED:
        app->state = STATE_LOBBY;
        notify_opponent(app, "%s withdrew the challenge.");
        break;
    case STATE_CALLING:
        app->state = STATE_LOBBY;
        notify_opponent(app, "Could not reach %s.");
        break;
    default:
        app->state = STATE_OVER;
        notify_opponent(app, "%s disconnected. Press enter to go home.");
        break;
    }
}

void app_incoming(App *app, Link *link, const char *line, long now)
{
    Message message = message_parse(line);
    if (message.type != MSG_CHALLENGE) {
        net_drop(link);
        return;
    }
    if (app->state != STATE_LOBBY) {
        char reply[LINE_LIMIT + 1];
        message_format(reply, MSG_DECLINE, "busy");
        (void)channel_send(&link->channel, reply, now);
        link->closing = true;
        link->deadline = now + SILENCE_MS;
        return;
    }
    strcpy(app->opponent, message.arg);
    net_promote(app, link);
    app->state = STATE_ASKED;
    app->deadline = now + ANSWER_MS;
    notify(app, "");
}

void app_tick(App *app, long now)
{
    if (app->state == STATE_ASKED && now >= app->deadline) {
        say(app, MSG_DECLINE, "no", now);
        net_retire(app, now, LINGER_MS);
        enter_lobby(app, now);
        notify(app, "The challenge expired.");
    } else if (app->state == STATE_CALLING && now >= app->deadline) {
        say(app, MSG_BYE, NULL, now);
        net_retire(app, now, LINGER_MS);
        enter_lobby(app, now);
        notify_opponent(app, "%s did not answer.");
    }
}

void app_leave(App *app, long now)
{
    if (app->game.open)
        say(app, MSG_BYE, NULL, now);
}
