#ifndef ORDERS_H
#define ORDERS_H

#include "daemon/db.h"
#include "daemon/inventory.h"

#define MAX_ORDER_ITEMS 64

enum { CHECKOUT_EMPTY = 1, CHECKOUT_LOCK = 2, CHECKOUT_DB = 3 };

/* Consumes the user's cart. Returns the order id (> 0) or -1 with *err set.
 * A repeated idem key returns the original order (idempotent retry). */
long long orders_checkout(db_t *db, int user, const char *idem, long long *total, int *err);

typedef struct {
    int user_id;
    char status[16];
    long long total_cents;
    int n;
    item_t items[MAX_ORDER_ITEMS];
} order_t;

int orders_load(db_t *db, long long oid, order_t *o);     /* 0 ok, -1 missing/error */

/* Pipeline transitions, all compare-and-set on the current status so that
 * duplicate or replayed messages are harmless. */
int orders_mark_paid(db_t *db, long long oid, const char *txn); /* 1 moved, 0 n/a, -1 retry, -2 inconsistent */
int orders_cancel(db_t *db, long long oid, const char *reason); /* 1 moved, 0 n/a, -1 error */
int orders_advance(db_t *db, long long oid, const char *from, const char *to);

/* ids of orders that sat in `status` longer than age_s seconds */
int orders_stale(db_t *db, const char *status, int age_s, long long *ids, int max);

/* Startup crash recovery: replay the WAL, finish or cancel in-flight payments. */
int orders_recover(db_t *db);

#endif
