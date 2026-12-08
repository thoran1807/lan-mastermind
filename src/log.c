#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <time.h>

static FILE *file;

bool log_open(const char *path)
{
    file = fopen(path, "a");
    return file != NULL;
}

void log_event(const char *format, ...)
{
    if (file == NULL)
        return;

    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", localtime(&now.tv_sec));
    fprintf(file, "[%s.%06ld] ", stamp, now.tv_nsec / 1000);

    char text[256];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    /* Parts of it come from the network: keep terminal escapes out. */
    for (char *c = text; *c; c++)
        if ((unsigned char)*c < 0x20 || (unsigned char)*c >= 0x7f)
            *c = '?';
    fprintf(file, "%s\n", text);
    fflush(file);
}

void log_close(void)
{
    if (file != NULL)
        fclose(file);
    file = NULL;
}
