#ifndef SHM_H
#define SHM_H

#include <pthread.h>
#include <stdatomic.h>
#include <sys/types.h>

/*
 * Everything the daemon's processes share lives in one POSIX shared-memory
 * segment: product stock, login sessions, cart holds, live tunables and
 * statistics. All mutexes are process-shared and robust (a worker that dies
 * while holding one does not wedge the others).
 */

#define SHM_NAME "/retail_store_shm"
#define SHM_MAGIC 0x52544c32u
#define MAX_PRODUCTS 1024      /* product id is the array index */
#define MAX_SESSIONS 2048
#define MAX_HOLDS 16384
#define MAX_WORKERS 32

typedef struct {
    pthread_mutex_t mu;        /* writers; readers use the seqlock */
    _Atomic unsigned seq;      /* odd while a write is in progress */
    _Atomic int present;       /* slot has been created */
    _Atomic int active;        /* sellable (soft delete clears it) */
    _Atomic int stock;         /* physical units on the shelf */
    _Atomic int reserved;      /* units promised to carts and unpaid orders */
    _Atomic int price_cents;
    _Atomic int low_threshold;
    _Atomic int low_alerted;
} product_t;

typedef struct {
    int used;
    char token[33];
    int user_id;
    int role;
    char username[33];
    long long expires_ms;
} session_t;

typedef struct {               /* one cart line = a time-limited stock reservation */
    int used;
    int user_id;
    int product_id;
    int qty;
    long long expires_ms;
} hold_t;

typedef struct {
    _Atomic long long requests, errors, denied, logins, login_failures;
    _Atomic long long reserve_ok, reserve_fail, holds_expired;
    _Atomic long long orders_placed, orders_paid, orders_cancelled;
    _Atomic long long lock_contended, lock_recovered, lock_timeouts;
    _Atomic long long conn_accepted, conn_rejected, alerts;
} stats_t;

typedef struct {
    _Atomic int hold_ttl_s, pay_fail_pct, pay_timeout_pct, pay_delay_ms, ful_delay_ms, unsafe_mode;
} tunables_t;

typedef struct {
    unsigned magic;
    pid_t master_pid;
    long long started_ms;
    pthread_mutex_t sess_mu, holds_mu;
    tunables_t tun;
    stats_t st;
    _Atomic int worker_conns[MAX_WORKERS];
    product_t products[MAX_PRODUCTS];
    session_t sessions[MAX_SESSIONS];
    hold_t holds[MAX_HOLDS];
} shm_t;

extern shm_t *g_shm;

#endif
