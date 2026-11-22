/*
 * gateway: stand-in for an external payment provider.
 *
 * Speaks a line protocol on stdin/stdout (pipes to its parent payment worker):
 *   CHARGE <idempotency-key> <cents> <fail_pct> <timeout_pct> <delay_ms>
 *   -> OK <key> <txn> | DECLINED <key> | (no reply = lost response)
 *
 * It keeps its own durable ledger. A repeated key replays the recorded
 * outcome without charging again, so a timed-out request can be retried safely.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

#include "common/log.h"
#include "common/util.h"
#include "daemon/ledger.h"

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    signal(SIGPIPE, SIG_IGN);
    log_init("gateway", LL_INFO);
    if (ledger_open(argv[1]) != 0)
        return 1;
    srandom((unsigned)(getpid() ^ (unsigned)time(NULL)));

    char line[256];
    while (fgets(line, sizeof line, stdin)) {
        char cmd[16], key[64];
        long long cents;
        int fail_pct, timeout_pct, delay_ms;
        if (sscanf(line, "%15s %63s %lld %d %d %d", cmd, key, &cents, &fail_pct, &timeout_pct, &delay_ms) != 6
            || strcmp(cmd, "CHARGE") != 0)
            continue;

        ledger_entry_t le;
        ledger_lookup(key, &le);
        if (!le.found) {
            /* decide the outcome, spend the processing time, then commit atomically */
            if (delay_ms > 0)
                sleep_ms(delay_ms / 2 + (int)(random() % (delay_ms + 1)));
            int ok = (int)(random() % 100) >= fail_pct;
            char txn[24] = "-";
            if (ok) {
                strcpy(txn, "TX");
                rand_hex(txn + 2, 6);
            }
            int inserted;
            ledger_commit(key, ok, txn, cents, &le, &inserted);
            if (inserted && ok && (int)(random() % 100) < timeout_pct)
                continue;                    /* money moved, but the response is "lost on the network" */
        }
        /* idempotent: replies always reflect the one recorded outcome for this key */
        if (le.cents != cents)
            printf("REJECTED %s\n", key);   /* same key reused for a different amount */
        else if (le.ok)
            printf("OK %s %s\n", key, le.txn);
        else
            printf("DECLINED %s\n", key);
        fflush(stdout);
    }
    return 0;
}
