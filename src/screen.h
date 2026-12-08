#ifndef SCREEN_H
#define SCREEN_H

#include "app.h"

#define SCREEN_LIMIT 8192

/* Draws the whole screen, ending at the prompt with what has been typed. */
void screen_render(char out[SCREEN_LIMIT], const App *app, const char *typed,
                   bool color, long now);

#endif
