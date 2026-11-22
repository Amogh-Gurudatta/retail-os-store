#include "daemon/ledger.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/log.h"
#include "common/util.h"

static int g_fd = -1;
static char g_path[256];

int ledger_open(const char *path)
{
    str_copy(g_path, sizeof g_path, path);
    g_fd = open(path, O_RDWR | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
    if (g_fd < 0) {
        LOGE("ledger open %s: %s", path, strerror(errno));
        return -1;
    }
    return 0;
}

/* search the whole file for key; the caller holds a flock */
static void scan(int fd, const char *key, ledger_entry_t *out)
{
    memset(out, 0, sizeof *out);
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size == 0)
        return;
    char *buf = malloc((size_t)st.st_size + 1);
    if (!buf)
        return;
    ssize_t got = pread(fd, buf, (size_t)st.st_size, 0);
    if (got < 0)
        got = 0;
    buf[got] = '\0';
    size_t kl = strlen(key);
    for (char *line = buf; line && *line;) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        if (strncmp(line, key, kl) == 0 && line[kl] == ' ') {
            char stat_word[16], txn[40];
            long long cents;
            if (sscanf(line + kl + 1, "%15s %39s %lld", stat_word, txn, &cents) == 3) {
                out->found = 1;
                out->ok = strcmp(stat_word, "OK") == 0;
                str_copy(out->txn, sizeof out->txn, txn);
                out->cents = cents;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(buf);
}

void ledger_lookup(const char *key, ledger_entry_t *out)
{
    memset(out, 0, sizeof *out);
    int fd = open(g_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return;
    flock(fd, LOCK_SH);
    scan(fd, key, out);
    close(fd);
}

void ledger_commit(const char *key, int ok, const char *txn, long long cents, ledger_entry_t *out, int *inserted)
{
    *inserted = 0;
    memset(out, 0, sizeof *out);
    if (g_fd < 0)
        return;
    while (flock(g_fd, LOCK_EX) < 0 && errno == EINTR)
        ;
    scan(g_fd, key, out);
    if (!out->found) {
        char line[200];
        int n = snprintf(line, sizeof line, "%s %s %s %lld\n", key, ok ? "OK" : "DECLINED", txn, cents);
        if (write_full(g_fd, line, (size_t)n) == 0) {
            fdatasync(g_fd);
            out->found = 1;
            out->ok = ok;
            str_copy(out->txn, sizeof out->txn, txn);
            out->cents = cents;
            *inserted = 1;
        }
    }
    flock(g_fd, LOCK_UN);
}
