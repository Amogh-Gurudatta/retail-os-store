#include "daemon/inventory.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "common/log.h"
#include "common/util.h"
#include "daemon/audit.h"
#include "daemon/config.h"

shm_t *g_shm;

#define LOCK_TIMEOUT_MS 2000

static inline int unsafe_mode(void)
{
    return atomic_load(&g_shm->tun.unsafe_mode);
}

/* ------------------------------------------------------------------ */
/* shared memory lifecycle                                             */
/* ------------------------------------------------------------------ */

static void init_mutex(pthread_mutex_t *m)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_setpshared(&a, PTHREAD_PROCESS_SHARED);
    pthread_mutexattr_setrobust(&a, PTHREAD_MUTEX_ROBUST);
    pthread_mutex_init(m, &a);
    pthread_mutexattr_destroy(&a);
}

static void *map_segment(int fd)
{
    void *p = mmap(NULL, sizeof(shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    return p == MAP_FAILED ? NULL : p;
}

int shm_create(void)
{
    shm_unlink(SHM_NAME);
    int fd = shm_open(SHM_NAME, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0 || ftruncate(fd, sizeof(shm_t)) < 0) {
        LOGE("shm create: %s", strerror(errno));
        return -1;
    }
    g_shm = map_segment(fd);
    if (!g_shm)
        return -1;
    memset(g_shm, 0, sizeof(shm_t));
    init_mutex(&g_shm->sess_mu);
    init_mutex(&g_shm->holds_mu);
    for (int i = 0; i < MAX_PRODUCTS; i++)
        init_mutex(&g_shm->products[i].mu);
    g_shm->master_pid = getpid();
    g_shm->started_ms = wall_ms();
    atomic_store(&g_shm->tun.hold_ttl_s, g_cfg.hold_ttl_s);
    atomic_store(&g_shm->tun.pay_fail_pct, g_cfg.pay_fail_pct);
    atomic_store(&g_shm->tun.pay_timeout_pct, g_cfg.pay_timeout_pct);
    atomic_store(&g_shm->tun.pay_delay_ms, g_cfg.pay_delay_ms);
    atomic_store(&g_shm->tun.ful_delay_ms, g_cfg.ful_delay_ms);
    atomic_store(&g_shm->tun.unsafe_mode, g_cfg.unsafe_mode);
    g_shm->magic = SHM_MAGIC;
    return 0;
}

int shm_attach(void)
{
    int fd = shm_open(SHM_NAME, O_RDWR, 0);
    if (fd < 0) {
        LOGE("shm attach: %s (is stored running?)", strerror(errno));
        return -1;
    }
    g_shm = map_segment(fd);
    if (!g_shm || g_shm->magic != SHM_MAGIC) {
        LOGE("shm attach: bad segment");
        return -1;
    }
    return 0;
}

void shm_destroy(void)
{
    shm_unlink(SHM_NAME);
}

/* ------------------------------------------------------------------ */
/* locking                                                             */
/* ------------------------------------------------------------------ */

static int recovered(pthread_mutex_t *m)
{
    pthread_mutex_consistent(m);
    atomic_fetch_add(&g_shm->st.lock_recovered, 1);
    LOGW("recovered a mutex abandoned by a dead process");
    return 0;
}

int plock(pthread_mutex_t *m)
{
    int r = pthread_mutex_trylock(m);
    if (r == EBUSY) {
        atomic_fetch_add(&g_shm->st.lock_contended, 1);
        r = pthread_mutex_lock(m);
    }
    if (r == EOWNERDEAD)
        return recovered(m);
    return r;
}

void punlock(pthread_mutex_t *m)
{
    pthread_mutex_unlock(m);
}

static int plock_timed(pthread_mutex_t *m, int ms)
{
    int r = pthread_mutex_trylock(m);
    if (r == EBUSY) {
        atomic_fetch_add(&g_shm->st.lock_contended, 1);
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += ms / 1000;
        ts.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        r = pthread_mutex_timedlock(m, &ts);
    }
    if (r == EOWNERDEAD)
        return recovered(m);
    return r;
}

static product_t *prod(int pid)
{
    if (pid <= 0 || pid >= MAX_PRODUCTS)
        return NULL;
    return &g_shm->products[pid];
}

/* If a writer died between the two seq increments, repair it. */
static void heal_seq(product_t *p)
{
    if (atomic_load(&p->seq) & 1u)
        atomic_fetch_add(&p->seq, 1);
}

static int lock_prod(product_t *p, int timed)
{
    int r = timed ? plock_timed(&p->mu, LOCK_TIMEOUT_MS) : plock(&p->mu);
    if (r == 0)
        heal_seq(p);
    return r;
}

static inline void wbegin(product_t *p) { atomic_fetch_add(&p->seq, 1); }
static inline void wend(product_t *p) { atomic_fetch_add(&p->seq, 1); }

static int cmp_int(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

int lockset_acquire(lockset_t *ls, const int *ids, int n)
{
    ls->n = 0;
    int tmp[MAX_LOCKSET];
    if (n > MAX_LOCKSET)
        n = MAX_LOCKSET;
    memcpy(tmp, ids, (size_t)n * sizeof(int));
    int unsafe = unsafe_mode();
    if (!unsafe)
        qsort(tmp, (size_t)n, sizeof(int), cmp_int);   /* the deadlock-avoidance rule */

    for (int i = 0; i < n; i++) {
        int dup = 0;
        for (int j = 0; j < i; j++)
            if (tmp[j] == tmp[i])
                dup = 1;
        product_t *p = prod(tmp[i]);
        if (dup || !p)
            continue;
        if (lock_prod(p, 1) != 0) {
            atomic_fetch_add(&g_shm->st.lock_timeouts, 1);
            LOGW("lock timeout on product %d (possible deadlock)", tmp[i]);
            lockset_release(ls);
            return -1;
        }
        ls->ids[ls->n++] = tmp[i];
        if (unsafe && i + 1 < n)
            usleep(300);      /* widen the window so the deadlock demo is reliable */
    }
    return 0;
}

void lockset_release(lockset_t *ls)
{
    for (int i = ls->n - 1; i >= 0; i--)
        punlock(&prod(ls->ids[i])->mu);
    ls->n = 0;
}

/* ------------------------------------------------------------------ */
/* product stock                                                       */
/* ------------------------------------------------------------------ */

static void read_fields(product_t *p, inv_snap_t *o)
{
    o->present = atomic_load_explicit(&p->present, memory_order_relaxed);
    o->active = atomic_load_explicit(&p->active, memory_order_relaxed);
    o->stock = atomic_load_explicit(&p->stock, memory_order_relaxed);
    o->reserved = atomic_load_explicit(&p->reserved, memory_order_relaxed);
    o->price_cents = atomic_load_explicit(&p->price_cents, memory_order_relaxed);
    o->low_threshold = atomic_load_explicit(&p->low_threshold, memory_order_relaxed);
}

int inv_snapshot(int pid, inv_snap_t *out)
{
    product_t *p = prod(pid);
    if (!p || !atomic_load(&p->present))
        return -1;
    if (unsafe_mode()) {          /* no seqlock: may observe a half-applied update */
        read_fields(p, out);
        return 0;
    }
    for (int spins = 0; spins < 5000; spins++) {
        unsigned s1 = atomic_load(&p->seq);
        if (s1 & 1u)
            continue;
        read_fields(p, out);
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load(&p->seq) == s1)
            return 0;
    }
    /* a writer is stuck or dead: fall back to the lock, which also heals it */
    if (lock_prod(p, 0) != 0)
        return -1;
    read_fields(p, out);
    punlock(&p->mu);
    return 0;
}

static void check_alert(int pid, product_t *p)
{
    int avail = atomic_load(&p->stock) - atomic_load(&p->reserved);
    int thr = atomic_load(&p->low_threshold);
    if (avail <= thr) {
        int expect = 0;
        if (atomic_compare_exchange_strong(&p->low_alerted, &expect, 1)) {
            atomic_fetch_add(&g_shm->st.alerts, 1);
            audit_log("system", "LOW_STOCK", "product %d has %d available (threshold %d)", pid, avail, thr);
            if (g_shm->master_pid > 1)
                kill(g_shm->master_pid, SIGUSR2);
        }
    } else {
        atomic_store(&p->low_alerted, 0);
    }
}

int inv_reserve(int pid, int qty)
{
    product_t *p = prod(pid);
    if (!p || !atomic_load(&p->present))
        return -1;
    if (unsafe_mode()) {
        /* deliberately naive check-then-act with no lock: lost updates / overselling */
        int avail = atomic_load(&p->stock) - atomic_load(&p->reserved);
        if (!atomic_load(&p->active) || avail < qty)
            return -1;
        usleep(100);
        atomic_store(&p->reserved, atomic_load(&p->reserved) + qty);
        return 0;
    }
    if (lock_prod(p, 0) != 0)
        return -1;
    int ok = 0;
    if (atomic_load(&p->active) && atomic_load(&p->stock) - atomic_load(&p->reserved) >= qty) {
        wbegin(p);
        atomic_fetch_add(&p->reserved, qty);
        wend(p);
        ok = 1;
    }
    punlock(&p->mu);
    return ok ? 0 : -1;
}

static void adjust_reserved(int pid, int qty)
{
    product_t *p = prod(pid);
    if (!p || !atomic_load(&p->present))
        return;
    if (unsafe_mode()) {
        atomic_store(&p->reserved, atomic_load(&p->reserved) - qty);
        return;
    }
    if (lock_prod(p, 0) != 0)
        return;
    wbegin(p);
    int r = atomic_load(&p->reserved) - qty;
    atomic_store(&p->reserved, r < 0 ? 0 : r);
    wend(p);
    punlock(&p->mu);
}

void inv_release(int pid, int qty)
{
    adjust_reserved(pid, qty);
    product_t *p = prod(pid);
    if (p)
        check_alert(pid, p);
}

void inv_release_many(const item_t *it, int n)
{
    for (int i = 0; i < n; i++)
        inv_release(it[i].pid, it[i].qty);
}

void inv_commit_sale(const item_t *it, int n)
{
    int ids[MAX_LOCKSET];
    if (n > MAX_LOCKSET)
        n = MAX_LOCKSET;
    for (int i = 0; i < n; i++)
        ids[i] = it[i].pid;

    if (unsafe_mode()) {
        for (int i = 0; i < n; i++) {
            product_t *p = prod(it[i].pid);
            if (!p)
                continue;
            atomic_store(&p->stock, atomic_load(&p->stock) - it[i].qty);
            usleep(100);     /* readers can see stock already reduced but reserved not yet */
            atomic_store(&p->reserved, atomic_load(&p->reserved) - it[i].qty);
        }
        return;
    }

    lockset_t ls;
    for (int attempt = 0; attempt < 5; attempt++) {
        if (lockset_acquire(&ls, ids, n) == 0) {
            for (int i = 0; i < n; i++) {
                product_t *p = prod(it[i].pid);
                if (!p)
                    continue;
                wbegin(p);
                atomic_fetch_sub(&p->stock, it[i].qty);
                int r = atomic_load(&p->reserved) - it[i].qty;
                atomic_store(&p->reserved, r < 0 ? 0 : r);
                wend(p);
            }
            lockset_release(&ls);
            for (int i = 0; i < n; i++)
                check_alert(it[i].pid, prod(it[i].pid));
            return;
        }
    }
    LOGE("inv_commit_sale: could not lock products; run RECONCILE");
}

int inv_add_stock(int pid, int delta)
{
    product_t *p = prod(pid);
    if (!p || !atomic_load(&p->present))
        return -1;
    if (lock_prod(p, 0) != 0)
        return -1;
    int ns = atomic_load(&p->stock) + delta;
    if (ns < 0 || (delta < 0 && ns < atomic_load(&p->reserved))) {   /* never strand reserved units */
        punlock(&p->mu);
        return -1;
    }
    wbegin(p);
    atomic_store(&p->stock, ns);
    wend(p);
    punlock(&p->mu);
    check_alert(pid, p);
    return ns;
}

void inv_set_product(int pid, int active, int stock, int reserved, int price, int low)
{
    product_t *p = prod(pid);
    if (!p)
        return;
    lock_prod(p, 0);
    wbegin(p);
    atomic_store(&p->active, active);
    atomic_store(&p->stock, stock);
    if (reserved >= 0)
        atomic_store(&p->reserved, reserved);
    atomic_store(&p->price_cents, price);
    atomic_store(&p->low_threshold, low);
    atomic_store(&p->low_alerted, 0);
    atomic_store(&p->present, 1);
    wend(p);
    punlock(&p->mu);
}

void inv_set_price(int pid, int price)
{
    product_t *p = prod(pid);
    if (!p)
        return;
    lock_prod(p, 0);
    wbegin(p);
    atomic_store(&p->price_cents, price);
    wend(p);
    punlock(&p->mu);
}

void inv_set_active(int pid, int active)
{
    product_t *p = prod(pid);
    if (!p)
        return;
    lock_prod(p, 0);
    wbegin(p);
    atomic_store(&p->active, active);
    wend(p);
    punlock(&p->mu);
}

void inv_set_low(int pid, int low)
{
    product_t *p = prod(pid);
    if (!p)
        return;
    lock_prod(p, 0);
    atomic_store(&p->low_threshold, low);
    punlock(&p->mu);
}

int inv_holds_for_product(int pid)
{
    int total = 0;
    plock(&g_shm->holds_mu);
    for (int i = 0; i < MAX_HOLDS; i++)
        if (g_shm->holds[i].used && g_shm->holds[i].product_id == pid)
            total += g_shm->holds[i].qty;
    punlock(&g_shm->holds_mu);
    return total;
}

int inv_reload(db_t *db, int startup)
{
    if (!startup) {
        MYSQL_RES *r = db_query(db, "SELECT COUNT(*) FROM orders WHERE status='PLACED'");
        long long inflight = 0;
        if (r) {
            MYSQL_ROW row = mysql_fetch_row(r);
            inflight = row ? atoll(row[0]) : 0;
            mysql_free_result(r);
        }
        if (inflight > 0)
            return -2;      /* not quiescent: stock changes are in flight */
    }

    static int placed[MAX_PRODUCTS];
    memset(placed, 0, sizeof placed);
    MYSQL_RES *r = db_query(db,
        "SELECT oi.product_id, SUM(oi.qty) FROM order_items oi JOIN orders o ON o.id=oi.order_id "
        "WHERE o.status='PLACED' GROUP BY oi.product_id");
    if (!r)
        return -1;
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(r))) {
        int id = atoi(row[0]);
        if (id > 0 && id < MAX_PRODUCTS)
            placed[id] = atoi(row[1]);
    }
    mysql_free_result(r);

    r = db_query(db, "SELECT id, price_cents, stock, low_threshold, active FROM products");
    if (!r)
        return -1;
    int ids[MAX_PRODUCTS], n = 0;
    struct { int price, stock, low, active; } info[MAX_PRODUCTS];
    while ((row = mysql_fetch_row(r)) && n < MAX_PRODUCTS) {
        int id = atoi(row[0]);
        if (id <= 0 || id >= MAX_PRODUCTS) {
            LOGW("product id %d exceeds shared table size, skipped", id);
            continue;
        }
        ids[n] = id;
        info[n].price = atoi(row[1]);
        info[n].stock = atoi(row[2]);
        info[n].low = atoi(row[3]);
        info[n].active = atoi(row[4]);
        n++;
    }
    mysql_free_result(r);

    static lockset_t ls;
    if (startup) {
        ls.n = 0;
    } else if (lockset_acquire(&ls, ids, n) != 0) {
        return -1;
    }
    if (!startup)
        plock(&g_shm->holds_mu);      /* order: products -> holds */
    int holds[MAX_PRODUCTS] = { 0 };
    for (int i = 0; i < MAX_HOLDS; i++)
        if (g_shm->holds[i].used && g_shm->holds[i].product_id < MAX_PRODUCTS)
            holds[g_shm->holds[i].product_id] += g_shm->holds[i].qty;
    for (int i = 0; i < n; i++) {
        product_t *p = prod(ids[i]);
        wbegin(p);
        atomic_store(&p->present, 1);
        atomic_store(&p->active, info[i].active);
        atomic_store(&p->stock, info[i].stock);
        atomic_store(&p->reserved, placed[ids[i]] + holds[ids[i]]);
        atomic_store(&p->price_cents, info[i].price);
        atomic_store(&p->low_threshold, info[i].low);
        wend(p);
    }
    if (!startup) {
        punlock(&g_shm->holds_mu);
        lockset_release(&ls);
    }
    LOGI("inventory loaded: %d products", n);
    return n;
}

/* ------------------------------------------------------------------ */
/* carts                                                               */
/* ------------------------------------------------------------------ */

int cart_add(int user, int pid, int qty)
{
    product_t *p = prod(pid);
    if (!p || !atomic_load(&p->present))
        return -3;
    if (inv_reserve(pid, qty) != 0) {
        atomic_fetch_add(&g_shm->st.reserve_fail, 1);
        return -1;
    }
    long long exp = mono_ms() + (long long)atomic_load(&g_shm->tun.hold_ttl_s) * 1000;
    plock(&g_shm->holds_mu);
    hold_t *slot = NULL, *freeslot = NULL;
    for (int i = 0; i < MAX_HOLDS; i++) {
        hold_t *h = &g_shm->holds[i];
        if (h->used && h->user_id == user && h->product_id == pid) {
            slot = h;
            break;
        }
        if (!h->used && !freeslot)
            freeslot = h;
    }
    int rc = 0;
    if (slot) {
        slot->qty += qty;
        slot->expires_ms = exp;
    } else if (freeslot) {
        freeslot->user_id = user;
        freeslot->product_id = pid;
        freeslot->qty = qty;
        freeslot->expires_ms = exp;
        freeslot->used = 1;
    } else {
        rc = -2;
    }
    punlock(&g_shm->holds_mu);
    if (rc == -2) {
        inv_release(pid, qty);
        return -2;
    }
    atomic_fetch_add(&g_shm->st.reserve_ok, 1);
    return 0;
}

int cart_remove(int user, int pid)
{
    int qty = 0;
    plock(&g_shm->holds_mu);
    for (int i = 0; i < MAX_HOLDS; i++) {
        hold_t *h = &g_shm->holds[i];
        if (h->used && h->user_id == user && h->product_id == pid) {
            qty = h->qty;
            h->used = 0;
            break;
        }
    }
    punlock(&g_shm->holds_mu);
    if (!qty)
        return -1;
    inv_release(pid, qty);
    return 0;
}

int cart_list(int user, cart_line_t *out, int max)
{
    int n = 0;
    long long now = mono_ms();
    plock(&g_shm->holds_mu);
    for (int i = 0; i < MAX_HOLDS && n < max; i++) {
        hold_t *h = &g_shm->holds[i];
        if (h->used && h->user_id == user && h->expires_ms > now) {
            out[n].pid = h->product_id;
            out[n].qty = h->qty;
            out[n].expires_ms = h->expires_ms;
            n++;
        }
    }
    punlock(&g_shm->holds_mu);
    return n;
}

int cart_take(int user, item_t *out, int max)
{
    cart_line_t lines[64];
    int n = cart_list(user, lines, 64 < max ? 64 : max);
    if (n == 0)
        return 0;
    int ids[64];
    for (int i = 0; i < n; i++)
        ids[i] = lines[i].pid;

    lockset_t ls;
    if (lockset_acquire(&ls, ids, n) != 0)
        return -1;
    int got = 0;
    plock(&g_shm->holds_mu);                   /* order: products -> holds */
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < MAX_HOLDS; j++) {
            hold_t *h = &g_shm->holds[j];
            if (h->used && h->user_id == user && h->product_id == lines[i].pid) {
                out[got].pid = h->product_id;
                out[got].qty = h->qty;
                out[got].unit_cents = atomic_load(&prod(h->product_id)->price_cents);
                got++;
                h->used = 0;
                break;
            }
        }
    }
    punlock(&g_shm->holds_mu);
    lockset_release(&ls);
    return got;
}

int inv_reaper_pass(void)
{
    item_t expired[256];
    int total = 0, n;
    do {
        n = 0;
        long long now = mono_ms();
        plock(&g_shm->holds_mu);
        for (int i = 0; i < MAX_HOLDS && n < 256; i++) {
            hold_t *h = &g_shm->holds[i];
            if (h->used && h->expires_ms <= now) {
                expired[n].pid = h->product_id;
                expired[n].qty = h->qty;
                h->used = 0;
                n++;
            }
        }
        punlock(&g_shm->holds_mu);
        /* holds_mu is dropped before touching products: never hold it while waiting for one */
        inv_release_many(expired, n);
        total += n;
    } while (n == 256);
    if (total)
        atomic_fetch_add(&g_shm->st.holds_expired, total);

    long long now = mono_ms();
    plock(&g_shm->sess_mu);
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (g_shm->sessions[i].used && g_shm->sessions[i].expires_ms <= now)
            g_shm->sessions[i].used = 0;
    punlock(&g_shm->sess_mu);
    return total;
}
