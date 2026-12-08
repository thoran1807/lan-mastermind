#ifndef TERM_H
#define TERM_H

/*
 * The program reads keys itself, so that redrawing the screen never loses what
 * has been typed.
 */

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char text[64];
    size_t len;
    int escape; /* progress through an escape sequence, such as an arrow key */
} Editor;

/* Turns off line buffering and echo. Harmless if stdin is not a terminal. */
void term_raw(void);
void term_restore(void);

/* Feeds one byte. Returns true when a line is complete in editor->text. */
bool editor_feed(Editor *editor, unsigned char c);
void editor_clear(Editor *editor);

#endif
