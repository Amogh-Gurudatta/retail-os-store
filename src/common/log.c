#include "common/log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static char g_tag[24] = "app";
static int g_min = LL_INFO;

void log_init(const char *tag, int min_level)
{
    snprintf(g_tag, sizeof g_tag, "%s", tag);
    g_min = min_level;
}

void log_set_level(int min_level)
{
    g_min = min_level;
}

void logmsg(int level, const char *fmt, ...)
{
    if (level < g_min)
        return;
    static const char *names[] = { "DEBUG", "INFO", "WARN", "ERROR" };
    char line[1024];
    struct timespec ts;
    struct tm tm;
    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm);
    int n = snprintf(line, sizeof line, "%02d:%02d:%02d.%03ld %-5s [%s:%d] ", tm.tm_hour, tm.tm_min,
                     tm.tm_sec, ts.tv_nsec / 1000000, names[level], g_tag, (int)getpid());
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof line - (size_t)n - 2, fmt, ap);
    va_end(ap);
    if (m < 0)
        return;
    n += m;
    if ((size_t)n > sizeof line - 2)
        n = (int)sizeof line - 2;
    line[n++] = '\n';
    /* one write() per line so concurrent processes do not interleave */
    ssize_t r = write(STDERR_FILENO, line, (size_t)n);
    (void)r;
}
