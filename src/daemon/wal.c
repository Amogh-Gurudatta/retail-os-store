#include "daemon/wal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common/log.h"
#include "common/util.h"

static int g_fd = -1;
static char g_path[256];

static int lock_all(int fd, short type)
{
    struct flock fl = { .l_type = type, .l_whence = SEEK_SET, .l_start = 0, .l_len = 0 };
    int rc;
    while ((rc = fcntl(fd, F_OFD_SETLKW, &fl)) < 0 && errno == EINTR)
        ;
    return rc;
}

static void unlock_all(int fd)
{
    struct flock fl = { .l_type = F_UNLCK, .l_whence = SEEK_SET };
    fcntl(fd, F_OFD_SETLK, &fl);
}

static unsigned fnv(const char *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++)
        h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

int wal_open(const char *path)
{
    wal_close();
    str_copy(g_path, sizeof g_path, path);
    g_fd = open(path, O_RDWR | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
    if (g_fd < 0) {
        LOGE("wal open %s: %s", path, strerror(errno));
        return -1;
    }
    return 0;
}

void wal_close(void)
{
    if (g_fd >= 0)
        close(g_fd);
    g_fd = -1;
}

int wal_append(const char *type, long long order_id, const char *arg)
{
    if (g_fd < 0)
        return -1;
    char body[200], line[240];
    snprintf(body, sizeof body, "%s %lld %s", type, order_id, arg && *arg ? arg : "-");
    int n = snprintf(line, sizeof line, "%08x %s\n", fnv(body), body);
    if (lock_all(g_fd, F_WRLCK) < 0)
        return -1;
    int rc = write_full(g_fd, line, (size_t)n);
    if (rc == 0)
        fdatasync(g_fd);
    unlock_all(g_fd);
    return rc;
}

int wal_replay(wal_cb cb, void *ud)
{
    int fd = open(g_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    lock_all(fd, F_RDLCK);
    FILE *f = fdopen(fd, "r");
    if (!f) {
        close(fd);
        return -1;
    }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        if (len == 0 || line[len - 1] != '\n')
            continue;                      /* torn final record */
        line[len - 1] = '\0';
        unsigned crc;
        int off;
        if (sscanf(line, "%8x %n", &crc, &off) < 1)
            continue;
        const char *body = line + off;
        if (fnv(body) != crc)
            continue;                      /* corrupt */
        char type[24], arg[160];
        long long oid;
        if (sscanf(body, "%23s %lld %159s", type, &oid, arg) == 3)
            cb(type, oid, arg, ud);
    }
    fclose(f);                             /* also drops the lock */
    return 0;
}

int wal_truncate(void)
{
    if (g_fd < 0)
        return -1;
    if (lock_all(g_fd, F_WRLCK) < 0)
        return -1;
    int rc = ftruncate(g_fd, 0);
    unlock_all(g_fd);
    return rc;
}
