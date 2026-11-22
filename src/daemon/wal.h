#ifndef WAL_H
#define WAL_H

/*
 * Write-ahead journal of the payment saga. Every process appends under an
 * fcntl(2) open-file-description write lock and fdatasync()s before it
 * acts, so after a crash the daemon can tell which payments were in flight.
 */

int wal_open(const char *path);
void wal_close(void);
int wal_append(const char *type, long long order_id, const char *arg);

typedef void (*wal_cb)(const char *type, long long order_id, const char *arg, void *ud);
/* Replays every intact record under a shared lock; torn/corrupt lines are skipped. */
int wal_replay(wal_cb cb, void *ud);
/* Discards the journal once recovery has resolved everything. */
int wal_truncate(void);

#endif
