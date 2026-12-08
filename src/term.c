#include "term.h"

#include <termios.h>
#include <unistd.h>

static struct termios saved;
static bool raw;

void term_raw(void)
{
    if (tcgetattr(STDIN_FILENO, &saved) != 0)
        return;
    struct termios attributes = saved;
    /* ISIG stays on, so Ctrl-C still works. */
    attributes.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
    attributes.c_cc[VMIN] = 1;
    attributes.c_cc[VTIME] = 0;
    raw = tcsetattr(STDIN_FILENO, TCSANOW, &attributes) == 0;
}

void term_restore(void)
{
    if (raw)
        tcsetattr(STDIN_FILENO, TCSANOW, &saved);
    raw = false;
}

void editor_clear(Editor *editor)
{
    editor->len = 0;
    editor->text[0] = '\0';
}

bool editor_feed(Editor *editor, unsigned char c)
{
    if (editor->escape) {
        /* ESC [ ... letter: swallow all of it. */
        if (editor->escape == 1)
            editor->escape = c == '[' || c == 'O' ? 2 : 0;
        else if (c >= 0x40 && c <= 0x7e)
            editor->escape = 0;
        return false;
    }

    if (c == '\n' || c == '\r')
        return true;
    if (c == 0x1b) {
        editor->escape = 1;
    } else if ((c == 0x7f || c == '\b') && editor->len > 0) {
        editor->text[--editor->len] = '\0';
    } else if (c == 0x15) { /* Ctrl-U */
        editor_clear(editor);
    } else if (c >= 0x20 && c < 0x7f && editor->len + 1 < sizeof editor->text) {
        editor->text[editor->len++] = (char)c;
        editor->text[editor->len] = '\0';
    }
    return false;
}
