#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "app.h"
#include "log.h"
#include "net.h"
#include "screen.h"
#include "term.h"

#define DEFAULT_PORT 9999
/* Longest sleep, which bounds how late a timer can fire. */
#define TICK_MS 50

static volatile sig_atomic_t stopped;

static void on_stop(int sig)
{
    (void)sig;
    stopped = 1;
}

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static void usage(FILE *out)
{
    fputs("usage: mastermind [options]\n"
          "  --name NAME       skip the name prompt\n"
          "  --udp             play over UDP only, with no TCP\n"
          "  --log FILE        append every network event to FILE\n"
          "  --port N          discovery port (default 9999)\n"
          "  --broadcast ADDR  where to announce (default 255.255.255.255)\n"
          "  --loss PERCENT    drop that share of --udp datagrams\n",
          out);
}

static bool parse_number(const char *text, long min, long max, long *value)
{
    char *end;
    errno = 0;
    *value = strtol(text, &end, 10);
    return *text && !*end && !errno && *value >= min && *value <= max;
}

/* Returns -1 to continue, or the exit status. */
static int parse_options(App *app, int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        const char *option = argv[i];
        const char *value = i + 1 < argc ? argv[i + 1] : "";
        long number;
        if (strcmp(option, "--help") == 0) {
            usage(stdout);
            return 0;
        }
        if (strcmp(option, "--udp") == 0) {
            app->udp_mode = true;
            continue;
        }

        if (strcmp(option, "--name") == 0 &&
            name_clean(app->name, value, strlen(value))) {
            app->state = STATE_LOBBY;
        } else if (strcmp(option, "--log") == 0 && *value) {
            if (!log_open(value)) {
                fprintf(stderr, "mastermind: %s: %s\n", value, strerror(errno));
                return 1;
            }
        } else if (strcmp(option, "--port") == 0 &&
                   parse_number(value, 1, 65535, &number)) {
            app->discovery_port = (uint16_t)number;
        } else if (strcmp(option, "--broadcast") == 0 &&
                   inet_pton(AF_INET, value, &app->broadcast) == 1) {
            /* stored by inet_pton */
        } else if (strcmp(option, "--loss") == 0 &&
                   parse_number(value, 0, 90, &number)) {
            app->loss = (int)number;
        } else {
            usage(stderr);
            return 2;
        }
        i++;
    }
    return -1;
}

static void read_keys(App *app, Editor *editor)
{
    unsigned char keys[256];
    ssize_t n = read(STDIN_FILENO, keys, sizeof keys);
    if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN))
        app->quit = true;

    for (ssize_t i = 0; i < n && !app->quit; i++) {
        if (keys[i] == 0x04 && editor->len == 0) { /* Ctrl-D */
            app->quit = true;
        } else if (editor_feed(editor, keys[i])) {
            app_input(app, editor->text, now_ms());
            editor_clear(editor);
        }
    }
}

static void run(App *app)
{
    Editor editor = {0};
    static char screen[SCREEN_LIMIT], shown[SCREEN_LIMIT];
    bool color = getenv("NO_COLOR") == NULL && isatty(STDOUT_FILENO);
    fputs("\033[2J", stdout);

    while (!app->quit && !stopped) {
        screen_render(screen, app, editor.text, color, now_ms());
        if (strcmp(screen, shown) != 0) {
            fputs(screen, stdout);
            fflush(stdout);
            strcpy(shown, screen);
        }

        struct pollfd fds[NET_MAX_FDS];
        fds[0] = (struct pollfd){.fd = STDIN_FILENO, .events = POLLIN};
        int count = 1 + net_poll_set(app, fds + 1);
        if (poll(fds, (nfds_t)count, TICK_MS) < 0) {
            if (errno == EINTR)
                continue;
            perror("mastermind: poll");
            break;
        }

        State before = app->state;
        net_dispatch(app, fds + 1, count - 1, now_ms());
        app_tick(app, now_ms());
        net_tick(app, now_ms());
        if (app->state != before) {
            /* The question changed under the player: whatever was typed,
             * even with Enter already pressed, answered the old one. */
            editor_clear(&editor);
            tcflush(STDIN_FILENO, TCIFLUSH);
        } else if (fds[0].revents & (POLLIN | POLLHUP)) {
            read_keys(app, &editor);
        }
    }
}

int main(int argc, char **argv)
{
    static App app;
    app.discovery_port = DEFAULT_PORT;
    app.broadcast.s_addr = htonl(INADDR_BROADCAST);

    int status = parse_options(&app, argc, argv);
    if (status >= 0)
        return status;
    if (!net_open(&app))
        return 1;
    srand(net_random());

    struct sigaction action = {.sa_handler = on_stop};
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGHUP, &action, NULL);
    sigaction(SIGQUIT, &action, NULL);
    signal(SIGPIPE, SIG_IGN);

    term_raw();
    run(&app);
    app_leave(&app, now_ms());
    net_close(&app);
    term_restore();
    fputs("\r\n", stdout);
    log_close();
    return 0;
}
