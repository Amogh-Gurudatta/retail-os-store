#ifndef LEDGER_H
#define LEDGER_H

/*
 * The payment gateway's own durable ledger (the gateway is a separate
 * process standing in for an external provider). Keyed by idempotency key,
 * so a retried charge returns the original outcome instead of charging twice.
 */

typedef struct {
    int found;
    int ok;                /* 1 charged, 0 declined */
    char txn[40];
    long long cents;
} ledger_entry_t;

int ledger_open(const char *path);
void ledger_lookup(const char *key, ledger_entry_t *out);
/*
 * Atomic lookup-or-insert under an exclusive flock: if the key is already
 * recorded (possibly by another gateway process) that entry is returned and
 * *inserted is 0; otherwise the given outcome is appended durably and
 * returned with *inserted = 1.
 */
void ledger_commit(const char *key, int ok, const char *txn, long long cents, ledger_entry_t *out, int *inserted);

#endif
