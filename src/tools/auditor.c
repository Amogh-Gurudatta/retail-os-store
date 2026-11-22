/*
 * auditor: asks the daemon to cross-check the database, shared memory and
 * order state. Exits 0 if every invariant holds, 1 otherwise.
 *   auditor [-s sock | -H host -p port] [-u admin -P pass] [-q] [-l]
 * -l tolerates stranded reservations (units held back by a worker killed mid-request).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common/client.h"

int main(int argc, char **argv)
{
    const char *sock = "run/stored.sock", *host = NULL, *user = "admin", *pass = "admin123";
    int port = 9090, quiet = 0, allow_leaks = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-s") && i + 1 < argc) sock = argv[++i];
        else if (!strcmp(argv[i], "-H") && i + 1 < argc) host = argv[++i];
        else if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-u") && i + 1 < argc) user = argv[++i];
        else if (!strcmp(argv[i], "-P") && i + 1 < argc) pass = argv[++i];
        else if (!strcmp(argv[i], "-q")) quiet = 1;
        else if (!strcmp(argv[i], "-l")) allow_leaks = 1;
    }
    int fd = host ? client_connect_tcp(host, port) : client_connect_unix(sock);
    if (fd < 0) {
        perror("connect");
        return 2;
    }
    reply_t rep;
    char token[40];
    if (client_call(fd, &rep, "LOGIN", "username", user, "password", pass, NULL) != 0 || !rep.ok) {
        fprintf(stderr, "login failed\n");
        return 2;
    }
    row_get(rep.rows[0], "token", token, sizeof token);
    reply_free(&rep);
    if (client_call(fd, &rep, "INVARIANTS", "token", token, NULL) != 0 || !rep.ok) {
        fprintf(stderr, "audit failed: %s\n", rep.msg);
        return 2;
    }
    long long violations = 0, inflight = 0, leaked = 0;
    if (!quiet)
        printf("%-4s %-10s %9s %9s %7s %7s %10s %12s %6s  %s\n", "id", "sku", "db_stock", "received", "sold",
               "placed", "shm_stock", "shm_reserved", "holds", "result");
    for (int r = 0; r < rep.nrows; r++) {
        char kind[16], sku[32], why[160];
        row_get(rep.rows[r], "kind", kind, sizeof kind);
        if (!strcmp(kind, "summary")) {
            violations = row_int(rep.rows[r], "violations", 0);
            inflight = row_int(rep.rows[r], "inflight_units", 0);
            leaked = row_int(rep.rows[r], "leaked_units", 0);
            continue;
        }
        if (quiet)
            continue;
        row_get(rep.rows[r], "sku", sku, sizeof sku);
        why[0] = '\0';
        row_get(rep.rows[r], "why", why, sizeof why);
        printf("%-4lld %-10s %9lld %9lld %7lld %7lld %10lld %12lld %6lld  %s %s\n", row_int(rep.rows[r], "id", 0),
               sku, row_int(rep.rows[r], "db_stock", 0), row_int(rep.rows[r], "received", 0),
               row_int(rep.rows[r], "sold", 0), row_int(rep.rows[r], "placed", 0),
               row_int(rep.rows[r], "shm_stock", 0), row_int(rep.rows[r], "shm_reserved", 0),
               row_int(rep.rows[r], "holds", 0), row_int(rep.rows[r], "ok", 0) ? "ok" : "VIOLATION", why);
    }
    int failed = violations || (leaked && !allow_leaks);
    printf("\n%s: %lld violation(s), %lld unit(s) still in flight", failed ? "AUDIT FAILED" : "AUDIT PASSED",
           violations, inflight);
    if (leaked)
        printf(", %lld stranded reserved unit(s) (safe; RECONCILE repairs)", leaked);
    printf("\n");
    reply_free(&rep);
    close(fd);
    return failed ? 1 : 0;
}
