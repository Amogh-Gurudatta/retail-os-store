#include "daemon/orders.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/log.h"
#include "common/util.h"
#include "daemon/audit.h"
#include "daemon/ledger.h"
#include "daemon/pipeline.h"
#include "daemon/wal.h"

static long long lookup_idem(db_t *db, int user, const char *idem, long long *total)
{
    long long id = 0;
    MYSQL_RES *r = db_query(db, "SELECT id, total_cents FROM orders WHERE idem_key=%q AND user_id=%d",
                            idem, user);
    if (!r)
        return 0;
    MYSQL_ROW row = mysql_fetch_row(r);
    if (row) {
        id = atoll(row[0]);
        if (total)
            *total = atoll(row[1]);
    }
    mysql_free_result(r);
    return id;
}

long long orders_checkout(db_t *db, int user, const char *idem, long long *total_out, int *err)
{
    *err = 0;
    char key[80];
    snprintf(key, sizeof key, "u%d-%.60s", user, idem);

    long long existing = lookup_idem(db, user, key, total_out);
    if (existing > 0)
        return existing;

    item_t items[MAX_ORDER_ITEMS];
    int n = cart_take(user, items, MAX_ORDER_ITEMS);
    if (n < 0) {
        *err = CHECKOUT_LOCK;
        return -1;
    }
    if (n == 0) {
        sleep_ms(40);       /* a concurrent duplicate submit may have just won */
        existing = lookup_idem(db, user, key, total_out);
        if (existing > 0)
            return existing;
        *err = CHECKOUT_EMPTY;
        return -1;
    }

    long long total = 0;
    for (int i = 0; i < n; i++)
        total += (long long)items[i].qty * items[i].unit_cents;

    long long oid = -1;
    int ok = db_begin(db) == 0;
    if (ok) {
        ok = db_exec(db, "INSERT INTO orders (user_id, idem_key, status, total_cents) "
                         "VALUES (%d, %q, 'PLACED', %lld)", user, key, total) >= 0;
        if (ok)
            oid = db_insert_id(db);
    }
    for (int i = 0; ok && i < n; i++)
        ok = db_exec(db, "INSERT INTO order_items (order_id, product_id, qty, unit_cents) "
                         "VALUES (%lld, %d, %d, %d)", oid, items[i].pid, items[i].qty, items[i].unit_cents) >= 0;
    if (ok)
        ok = db_exec(db, "INSERT INTO order_events (order_id, status, note) VALUES (%lld, 'PLACED', 'order received')",
                     oid) >= 0;
    if (ok)
        ok = db_commit(db) == 0;

    if (!ok) {
        int dup = db_dup_key(db);
        db_rollback(db);
        inv_release_many(items, n);          /* give the reservation back */
        if (dup) {
            existing = lookup_idem(db, user, key, total_out);
            if (existing > 0)
                return existing;
        }
        *err = CHECKOUT_DB;
        return -1;
    }
    /* the reservation now belongs to the order (status PLACED) */
    atomic_fetch_add(&g_shm->st.orders_placed, 1);
    *total_out = total;
    pipe_send_pay(oid);
    return oid;
}

int orders_load(db_t *db, long long oid, order_t *o)
{
    memset(o, 0, sizeof *o);
    MYSQL_RES *r = db_query(db,
        "SELECT o.user_id, o.status, o.total_cents, oi.product_id, oi.qty, oi.unit_cents "
        "FROM orders o JOIN order_items oi ON oi.order_id=o.id WHERE o.id=%lld ORDER BY oi.product_id", oid);
    if (!r)
        return -1;
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(r)) && o->n < MAX_ORDER_ITEMS) {
        o->user_id = atoi(row[0]);
        str_copy(o->status, sizeof o->status, row[1]);
        o->total_cents = atoll(row[2]);
        o->items[o->n].pid = atoi(row[3]);
        o->items[o->n].qty = atoi(row[4]);
        o->items[o->n].unit_cents = atoi(row[5]);
        o->n++;
    }
    mysql_free_result(r);
    return o->n > 0 ? 0 : -1;
}

int orders_mark_paid(db_t *db, long long oid, const char *txn)
{
    order_t o;
    if (orders_load(db, oid, &o) != 0)
        return -1;
    if (strcmp(o.status, "PLACED") != 0)
        return 0;
    int unsafe = atomic_load(&g_shm->tun.unsafe_mode);
    char pkey[40];
    snprintf(pkey, sizeof pkey, "pay-%lld", oid);

    int committed = 0;
    for (int attempt = 0; attempt < 4 && !committed; attempt++) {
        if (db_begin(db) != 0)
            return -1;
        long long n = db_exec(db, "UPDATE orders SET status='PAID', pay_txn=%q WHERE id=%lld AND status='PLACED'",
                              txn, oid);
        if (n == 0) {
            db_rollback(db);
            return 0;
        }
        int fail = n < 0;
        int inconsistent = 0;
        for (int i = 0; !fail && i < o.n; i++) {
            /* items are sorted by product id so concurrent transactions lock rows in the same order */
            long long a = unsafe
                ? db_exec(db, "UPDATE products SET stock = stock - %d WHERE id=%d", o.items[i].qty, o.items[i].pid)
                : db_exec(db, "UPDATE products SET stock = stock - %d WHERE id=%d AND stock >= %d",
                          o.items[i].qty, o.items[i].pid, o.items[i].qty);
            if (a < 0)
                fail = 1;
            else if (a == 0 && !unsafe)
                inconsistent = 1, fail = 1;
        }
        if (!fail)
            fail = db_exec(db, "INSERT INTO payments (order_id, idem_key, txn, cents) VALUES (%lld, %q, %q, %lld)",
                           oid, pkey, txn, o.total_cents) < 0;
        if (!fail)
            fail = db_exec(db, "INSERT INTO order_events (order_id, status, note) VALUES (%lld, 'PAID', %q)",
                           oid, txn) < 0;
        if (!fail)
            fail = db_commit(db) != 0;
        if (!fail) {
            committed = 1;
            break;
        }
        int retry = db_retryable(db);
        db_rollback(db);
        if (inconsistent)
            return -2;
        if (!retry)
            return -1;
        sleep_ms(5 + attempt * 10);
    }
    if (!committed)
        return -1;
    inv_commit_sale(o.items, o.n);
    atomic_fetch_add(&g_shm->st.orders_paid, 1);
    return 1;
}

int orders_cancel(db_t *db, long long oid, const char *reason)
{
    order_t o;
    if (orders_load(db, oid, &o) != 0)
        return -1;
    if (db_begin(db) != 0)
        return -1;
    long long n = db_exec(db, "UPDATE orders SET status='CANCELLED', cancel_reason=%q WHERE id=%lld AND status='PLACED'",
                          reason, oid);
    if (n <= 0) {
        db_rollback(db);
        return n == 0 ? 0 : -1;
    }
    if (db_exec(db, "INSERT INTO order_events (order_id, status, note) VALUES (%lld, 'CANCELLED', %q)", oid, reason) < 0
        || db_commit(db) != 0) {
        db_rollback(db);
        return -1;
    }
    inv_release_many(o.items, o.n);     /* compensating step: free the reserved stock */
    atomic_fetch_add(&g_shm->st.orders_cancelled, 1);
    return 1;
}

int orders_advance(db_t *db, long long oid, const char *from, const char *to)
{
    if (db_begin(db) != 0)
        return -1;
    long long n = db_exec(db, "UPDATE orders SET status=%q WHERE id=%lld AND status=%q", to, oid, from);
    if (n <= 0) {
        db_rollback(db);
        return n == 0 ? 0 : -1;
    }
    if (db_exec(db, "INSERT INTO order_events (order_id, status, note) VALUES (%lld, %q, '')", oid, to) < 0
        || db_commit(db) != 0) {
        db_rollback(db);
        return -1;
    }
    return 1;
}

int orders_stale(db_t *db, const char *status, int age_s, long long *ids, int max)
{
    MYSQL_RES *r = db_query(db, "SELECT id FROM orders WHERE status=%q AND updated_at < NOW() - INTERVAL %d SECOND "
                                "ORDER BY id LIMIT %d", status, age_s, max);
    if (!r)
        return 0;
    int n = 0;
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(r)) && n < max)
        ids[n++] = atoll(row[0]);
    mysql_free_result(r);
    return n;
}

/* ---- crash recovery ---- */

struct rec {
    long long oid;
    int began, done;
    char txn[40];
};

struct recset {
    struct rec *v;
    int n, cap;
};

static struct rec *rec_get(struct recset *s, long long oid)
{
    for (int i = 0; i < s->n; i++)
        if (s->v[i].oid == oid)
            return &s->v[i];
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 64;
        s->v = realloc(s->v, (size_t)s->cap * sizeof *s->v);
        if (!s->v)
            abort();
    }
    struct rec *r = &s->v[s->n++];
    memset(r, 0, sizeof *r);
    r->oid = oid;
    return r;
}

static void on_wal(const char *type, long long oid, const char *arg, void *ud)
{
    struct rec *r = rec_get(ud, oid);
    if (strcmp(type, "PAY_BEGIN") == 0)
        r->began = 1;
    else if (strcmp(type, "PAY_OK") == 0)
        str_copy(r->txn, sizeof r->txn, arg);
    else if (strcmp(type, "PAY_DONE") == 0 || strcmp(type, "PAY_FAIL") == 0)
        r->done = 1;
}

int orders_recover(db_t *db)
{
    struct recset s = { 0 };
    wal_replay(on_wal, &s);
    int resolved = 0;
    for (int i = 0; i < s.n; i++) {
        struct rec *r = &s.v[i];
        if (!r->began || r->done)
            continue;
        order_t o;
        if (orders_load(db, r->oid, &o) != 0 || strcmp(o.status, "PLACED") != 0)
            continue;                         /* already settled in the database */
        char key[40];
        snprintf(key, sizeof key, "pay-%lld", r->oid);
        ledger_entry_t le;
        ledger_lookup(key, &le);              /* the gateway ledger is the source of truth for the charge */
        if (le.found && le.ok) {
            int rc = orders_mark_paid(db, r->oid, le.txn);
            LOGW("recovery: order %lld was charged (%s) but not recorded -> mark paid rc=%d", r->oid, le.txn, rc);
            audit_log("system", "RECOVER_PAID", "order %lld txn %s", r->oid, le.txn);
            if (rc == 1)
                wal_append("PAY_DONE", r->oid, "recovered");
            resolved++;
        } else if (le.found && !le.ok) {
            orders_cancel(db, r->oid, "payment declined (recovered)");
            wal_append("PAY_FAIL", r->oid, "recovered");
            audit_log("system", "RECOVER_CANCEL", "order %lld", r->oid);
            resolved++;
        }
        /* otherwise: no charge happened, the order stays PLACED and the workers will pick it up */
    }
    free(s.v);
    wal_truncate();
    LOGI("recovery complete: %d in-flight payments resolved", resolved);
    return resolved;
}
