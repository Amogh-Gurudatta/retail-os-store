#include "daemon/ledger.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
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

void ledger_lookup(const char *key, ledger_entry_t *out)
{
    memset(out, 0, sizeof *out);
    int fd = open(g_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return;
    flock(fd, LOCK_SH);
    FILE *f = fdopen(fd, "r");
    if (!f) {
        close(fd);
        return;
    }
    char line[200];
    size_t kl = strlen(key);
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, key, kl) != 0 || line[kl] != ' ')
            continue;
        char st[16], txn[40];
        long long cents;
        if (sscanf(line + kl + 1, "%15s %39s %lld", st, txn, &cents) == 3) {
            out->found = 1;
            out->ok = strcmp(st, "OK") == 0;
            str_copy(out->txn, sizeof out->txn, txn);
            out->cents = cents;
        }
    }
    fclose(f);
}

int ledger_record(const char *key, int ok, const char *txn, long long cents)
{
    if (g_fd < 0)
        return -1;
    char line[200];
    int n = snprintf(line, sizeof line, "%s %s %s %lld\n", key, ok ? "OK" : "DECLINED", txn, cents);
    flock(g_fd, LOCK_EX);
    int rc = write_full(g_fd, line, (size_t)n);
    if (rc == 0)
        fdatasync(g_fd);
    flock(g_fd, LOCK_UN);
    return rc;
}
