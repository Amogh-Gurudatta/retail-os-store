#ifndef INVENTORY_H
#define INVENTORY_H

#include "daemon/db.h"
#include "daemon/shm.h"

/* ---- shared memory lifecycle ---- */
int shm_create(void);      /* master only: (re)creates and initialises the segment */
int shm_attach(void);      /* every other process */
void shm_destroy(void);    /* master only, on clean shutdown */

/* ---- robust process-shared locking ---- */
int plock(pthread_mutex_t *m);
void punlock(pthread_mutex_t *m);

#define MAX_LOCKSET MAX_PRODUCTS
typedef struct {
    int ids[MAX_LOCKSET];
    int n;
} lockset_t;

/* Locks the products in ascending id order (global order => no deadlock).
 * Returns -1 after a timeout, holding nothing. */
int lockset_acquire(lockset_t *ls, const int *ids, int n);
void lockset_release(lockset_t *ls);

/* ---- product stock ---- */
typedef struct {
    int present, active, stock, reserved, price_cents, low_threshold;
} inv_snap_t;

typedef struct {
    int pid, qty, unit_cents;
} item_t;

int inv_snapshot(int pid, inv_snap_t *out);           /* consistent read (seqlock) */
int inv_reserve(int pid, int qty);                    /* 0 ok, -1 not enough stock */
void inv_release(int pid, int qty);
void inv_release_many(const item_t *it, int n);
void inv_commit_sale(const item_t *it, int n);        /* stock -= q, reserved -= q */
int inv_add_stock(int pid, int delta);                /* new stock, or -1 if it would go negative */
void inv_set_product(int pid, int active, int stock, int reserved, int price, int low);
void inv_set_price(int pid, int price);
void inv_set_active(int pid, int active);
void inv_set_low(int pid, int low);

/* Rebuild shared stock from the database. At runtime refuses if orders are in flight. */
int inv_reload(db_t *db, int startup);

/* ---- carts = reservations with a TTL ---- */
typedef struct {
    int pid, qty;
    long long expires_ms;
} cart_line_t;

int cart_add(int user, int pid, int qty);             /* 0, -1 not enough stock, -2 full, -3 unknown */
int cart_remove(int user, int pid);                   /* 0, -1 not in cart */
int cart_list(int user, cart_line_t *out, int max);
/* Consume the user's cart for checkout: locks the products in order, removes
 * the holds, snapshots prices. Returns item count or -1 on lock timeout. */
int cart_take(int user, item_t *out, int max);
int inv_reaper_pass(void);                            /* expire stale holds + sessions */
int inv_holds_for_product(int pid);

#endif
