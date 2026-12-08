#ifndef LOG_H
#define LOG_H

#include <stdbool.h>

/* Appends timestamped lines to a file. Does nothing until log_open succeeds. */
bool log_open(const char *path);
void log_event(const char *format, ...) __attribute__((format(printf, 1, 2)));
void log_close(void);

#endif
