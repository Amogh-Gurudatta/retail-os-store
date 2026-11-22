#include "daemon/audit.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#include "common/log.h"

static int g_fd = -1;

int audit_open(const char *path)
{
    audit_close();
    g_fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
    if (g_fd < 0) {
        LOGE("audit open %s: %s", path, strerror(errno));
        return -1;
    }
    return 0;
}

void audit_close(void)
{
    if (g_fd >= 0)
        close(g_fd);
    g_fd = -1;
}

void audit_log(const char *actor, const char *event, const char *fmt, ...)
{
    if (g_fd < 0)
        return;
    char detail[400], line[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sizeof detail, fmt, ap);
    va_end(ap);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char ts[24];
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm);
    int n = snprintf(line, sizeof line, "%s | %-10s | %-14s | %s\n", ts, actor, event, detail);
    if (n < 0)
        return;
    if (n >= (int)sizeof line)
        n = (int)sizeof line - 1;

    while (flock(g_fd, LOCK_EX) < 0 && errno == EINTR)
        ;
    ssize_t w = write(g_fd, line, (size_t)n);
    (void)w;
    flock(g_fd, LOCK_UN);
}

void audit_tail(int n, resp_t *resp)
{
    if (n < 1)
        n = 1;
    if (n > 500)
        n = 500;
    if (g_fd < 0)
        return;
    /* reopen the same file read-only through the fd's /proc entry */
    char path[64];
    snprintf(path, sizeof path, "/proc/self/fd/%d", g_fd);
    int rfd = open(path, O_RDONLY | O_CLOEXEC);
    if (rfd < 0)
        return;
    flock(rfd, LOCK_SH);
    off_t size = lseek(rfd, 0, SEEK_END);
    off_t start = size > 131072 ? size - 131072 : 0;
    size_t len = (size_t)(size - start);
    char *buf = malloc(len + 1);
    ssize_t got = buf ? pread(rfd, buf, len, start) : -1;
    flock(rfd, LOCK_UN);
    close(rfd);
    if (got < 0) {
        free(buf);
        return;
    }
    buf[got] = '\0';

    /* walk back n newlines */
    char *end = buf + got;
    char *p = end;
    int lines = 0;
    while (p > buf && lines <= n) {
        p--;
        if (*p == '\n' && p != end - 1)
            lines++;
    }
    if (*p == '\n')
        p++;
    while (p < end) {
        char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t l = nl ? (size_t)(nl - p) : (size_t)(end - p);
        char one[600];
        size_t c = l < sizeof one - 1 ? l : sizeof one - 1;
        memcpy(one, p, c);
        one[c] = '\0';
        resp_row_begin(resp);
        resp_add_str(resp, "line", one);
        resp_row_end(resp);
        p += l + 1;
    }
    free(buf);
}
