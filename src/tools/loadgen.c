/*
 * loadgen: flash-sale stress test with an invariant check.
 *
 * Creates a fresh product with S units, then lets N concurrent customers each
 * try to buy one (reserve + checkout) at the same instant. Reader threads poll
 * the product during the burst looking for inconsistent availability. When
 * the orders settle it asks the daemon to audit stock conservation.
 *
 *   loadgen [-H host -p port | -s sock] [-n clients] [-S stock] [-r readers] [-q qty]
 *           [-f decline%] [-t lost-response%] [-d gateway delay ms]
 * Exit status 0 = every invariant held, 1 = violation detected.
 */
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "common/client.h"
#include "common/util.h"

static const char *g_host = "127.0.0.1", *g_sock = NULL;
static int g_port = 9090, g_clients = 300, g_stock = 50, g_readers = 4, g_qty = 1;
static int g_pid_product;
static int g_fail_pct = 0, g_timeout_pct = 0, g_delay_ms = 5;
/* start gate: every thread that started reports ready, then waits for go. A thread that fails to
 * start cannot wedge the others (a pthread barrier would wait for it forever). */
static _Atomic int g_ready, g_go;

static void gate_wait(void)
{
    atomic_fetch_add(&g_ready, 1);
    for (int i = 0; i < 120000 && !atomic_load(&g_go); i++)
        sleep_ms(1);
}
static _Atomic int g_done;

static _Atomic int c_reserved, c_denied, c_ordered, c_errors, c_dirty, c_reads;

static int dial(void)
{
    return g_sock ? client_connect_unix(g_sock) : client_connect_tcp(g_host, g_port);
}

static int login(int fd, const char *user, const char *pass, char *token, size_t cap)
{
    reply_t rep;
    if (client_call(fd, &rep, "LOGIN", "username", user, "password", pass, NULL) != 0)
        return -1;
    int ok = rep.ok && rep.nrows > 0 && row_get(rep.rows[0], "token", token, cap);
    reply_free(&rep);
    return ok ? 0 : -1;
}

static void *client_thread(void *arg)
{
    long idx = (long)arg;
    char user[32], token[40], pidbuf[16], qtybuf[16], idem[40];
    snprintf(user, sizeof user, "lg_%ld", idx);
    int fd = dial();
    reply_t rep;
    int ready = 0;
    if (fd >= 0) {
        if (client_call(fd, &rep, "REGISTER", "username", user, "password", "loadtest1", "full_name", "Load Client",
                        NULL) == 0)
            reply_free(&rep);
        ready = login(fd, user, "loadtest1", token, sizeof token) == 0;
    }
    gate_wait();                                   /* everyone fires together */
    if (!ready) {
        atomic_fetch_add(&c_errors, 1);
        if (fd >= 0)
            close(fd);
        return NULL;
    }
    snprintf(pidbuf, sizeof pidbuf, "%d", g_pid_product);
    snprintf(qtybuf, sizeof qtybuf, "%d", g_qty);
    snprintf(idem, sizeof idem, "lg-%ld-%ld", (long)time(NULL), idx);

    if (client_call(fd, &rep, "CART_ADD", "token", token, "product_id", pidbuf, "qty", qtybuf, NULL) != 0) {
        atomic_fetch_add(&c_errors, 1);
    } else {
        int ok = rep.ok, code = rep.code;
        reply_free(&rep);
        if (ok) {
            atomic_fetch_add(&c_reserved, 1);
            if (client_call(fd, &rep, "CHECKOUT", "token", token, "idem", idem, NULL) == 0) {
                if (rep.ok)
                    atomic_fetch_add(&c_ordered, 1);
                else
                    atomic_fetch_add(&c_errors, 1);
                reply_free(&rep);
            } else {
                atomic_fetch_add(&c_errors, 1);
            }
        } else if (code == 409) {
            atomic_fetch_add(&c_denied, 1);
        } else {
            atomic_fetch_add(&c_errors, 1);
        }
    }
    if (client_call(fd, &rep, "LOGOUT", "token", token, NULL) == 0)
        reply_free(&rep);
    close(fd);
    return NULL;
}

/* Availability may only go down during a purchase-only burst. Seeing it rise
 * means a reader observed a half-applied update (a dirty read). */
static void *reader_thread(void *arg)
{
    (void)arg;
    int fd = dial();
    if (fd < 0) {
        gate_wait();
        return NULL;
    }
    char pidbuf[16];
    snprintf(pidbuf, sizeof pidbuf, "%d", g_pid_product);
    gate_wait();
    long long prev = g_stock;
    reply_t rep;
    while (!g_done) {
        if (client_call(fd, &rep, "GET_PRODUCT", "id", pidbuf, NULL) != 0) {
            fprintf(stderr, "reader: transport error\n");
            break;
        }
        if (!rep.ok)
            fprintf(stderr, "reader: %d %s\n", rep.code, rep.msg);
        if (rep.ok && rep.nrows) {
            long long avail = row_int(rep.rows[0], "available", prev);
            if (avail > prev || avail > g_stock)
                atomic_fetch_add(&c_dirty, 1);
            prev = avail;
            atomic_fetch_add(&c_reads, 1);
        }
        reply_free(&rep);
    }
    close(fd);
    return NULL;
}

static char g_atok[40];
static int g_admin = -1;

/* admin call that survives the daemon killing the worker we are connected to */
static int admin_call(reply_t *rep, const char *op, const char *k1, const char *v1)
{
    for (int attempt = 0; attempt < 5; attempt++) {
        if (g_admin >= 0 && client_call(g_admin, rep, op, "token", g_atok, k1, v1, NULL) == 0)
            return 0;
        if (g_admin >= 0)
            close(g_admin);
        g_admin = dial();
        if (g_admin >= 0)
            login(g_admin, "admin", "admin123", g_atok, sizeof g_atok);
        sleep_ms(100);
    }
    return -1;
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-H") && i + 1 < argc) g_host = argv[++i];
        else if (!strcmp(argv[i], "-p") && i + 1 < argc) g_port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) g_sock = argv[++i];
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) g_clients = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-S") && i + 1 < argc) g_stock = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-r") && i + 1 < argc) g_readers = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-q") && i + 1 < argc) g_qty = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-f") && i + 1 < argc) g_fail_pct = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) g_timeout_pct = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) g_delay_ms = atoi(argv[++i]);
        else {
            fprintf(stderr, "usage: %s [-H host -p port | -s sock] [-n clients] [-S stock] [-r readers] [-q qty] [-f fail%%] [-t timeout%%] [-d delay_ms]\n",
                    argv[0]);
            return 2;
        }
    }

    int admin = dial();
    char atok[40];
    reply_t rep;
    if (admin < 0 || login(admin, "admin", "admin123", atok, sizeof atok) != 0) {
        fprintf(stderr, "cannot connect/login as admin (is stored running?)\n");
        return 2;
    }

    /* remember tunables, then make the payment gateway deterministic for the experiment */
    long long old_fail = 10, old_tmo = 10, old_delay = 20, unsafe = 0;
    if (client_call(admin, &rep, "STATS", "token", atok, NULL) == 0 && rep.ok && rep.nrows) {
        old_fail = row_int(rep.rows[0], "pay_fail_pct", old_fail);
        old_tmo = row_int(rep.rows[0], "pay_timeout_pct", old_tmo);
        old_delay = row_int(rep.rows[0], "pay_delay_ms", old_delay);
        unsafe = row_int(rep.rows[0], "unsafe_mode", 0);
    }
    reply_free(&rep);
    char fb[16], tb[16], db[16];
    snprintf(fb, sizeof fb, "%d", g_fail_pct);
    snprintf(tb, sizeof tb, "%d", g_timeout_pct);
    snprintf(db, sizeof db, "%d", g_delay_ms);
    const char *cfg[][2] = { { "pay_fail_pct", fb }, { "pay_timeout_pct", tb }, { "pay_delay_ms", db } };
    for (int i = 0; i < 3; i++) {
        client_call(admin, &rep, "SET_CFG", "token", atok, "name", cfg[i][0], "value", cfg[i][1], NULL);
        reply_free(&rep);
    }

    char sku[32], stockbuf[16];
    snprintf(sku, sizeof sku, "FLASH-%ld-%d", (long)time(NULL), (int)getpid());
    snprintf(stockbuf, sizeof stockbuf, "%d", g_stock);
    if (client_call(admin, &rep, "PRODUCT_ADD", "token", atok, "sku", sku, "name", "Flash Sale Item", "price_cents",
                    "9900", "stock", stockbuf, "low_threshold", "0", "category", "flash", NULL) != 0 || !rep.ok) {
        fprintf(stderr, "PRODUCT_ADD failed: %s\n", rep.nrows ? "" : rep.msg);
        return 2;
    }
    g_pid_product = (int)row_int(rep.rows[0], "id", 0);
    reply_free(&rep);

    printf("mode: %s | product %d (%s) with %d units | %d clients x %d unit(s) | %d readers\n",
           unsafe ? "UNSAFE (no locks)" : "safe", g_pid_product, sku, g_stock, g_clients, g_qty, g_readers);
    printf("registering and logging in %d clients...\n", g_clients);

    int total = g_clients + g_readers;
    pthread_t *th = calloc((size_t)total, sizeof *th);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 256 * 1024);
    char *started = calloc((size_t)total, 1);
    int nstarted = 0;
    for (int i = 0; i < g_clients; i++)
        if (pthread_create(&th[i], &at, client_thread, (void *)(long)i) == 0) {
            started[i] = 1;
            nstarted++;
        }
    for (int i = 0; i < g_readers; i++)
        if (pthread_create(&th[g_clients + i], &at, reader_thread, NULL) == 0) {
            started[g_clients + i] = 1;
            nstarted++;
        }
    if (nstarted < total)
        fprintf(stderr, "warning: only %d of %d threads started\n", nstarted, total);

    for (int i = 0; i < 120000 && atomic_load(&g_ready) < nstarted; i++)
        sleep_ms(1);                                /* wait until every started thread is logged in */
    atomic_store(&g_go, 1);
    double t0 = now_s();
    for (int i = 0; i < g_clients; i++)
        if (started[i])
            pthread_join(th[i], NULL);
    double burst = now_s() - t0;

    printf("burst finished in %.2fs; waiting for the payment pipeline to settle...\n", burst);
    g_admin = admin;
    str_copy(g_atok, sizeof g_atok, atok);
    long long inflight = 1;
    for (int tries = 0; tries < 240 && inflight > 0; tries++) {
        sleep_ms(250);
        if (admin_call(&rep, "INVARIANTS", NULL, NULL) == 0 && rep.ok) {
            for (int r = 0; r < rep.nrows; r++) {
                char kind[16];
                row_get(rep.rows[r], "kind", kind, sizeof kind);
                if (!strcmp(kind, "summary"))
                    inflight = row_int(rep.rows[r], "inflight_units", 0);
            }
        }
        reply_free(&rep);
    }
    g_done = 1;
    for (int i = 0; i < g_readers; i++)
        if (started[g_clients + i])
            pthread_join(th[g_clients + i], NULL);

    long long db_stock = 0, sold = 0, violations = 0, shm_reserved = 0, leaked = 0;
    int product_ok = 1;
    char why[160] = "";
    if (admin_call(&rep, "INVARIANTS", NULL, NULL) == 0 && rep.ok) {
        for (int r = 0; r < rep.nrows; r++) {
            char kind[16];
            row_get(rep.rows[r], "kind", kind, sizeof kind);
            if (!strcmp(kind, "summary"))
                violations = row_int(rep.rows[r], "violations", 0);
            else if (row_int(rep.rows[r], "id", 0) == g_pid_product) {
                db_stock = row_int(rep.rows[r], "db_stock", 0);
                sold = row_int(rep.rows[r], "sold", 0);
                shm_reserved = row_int(rep.rows[r], "shm_reserved", 0);
                leaked = row_int(rep.rows[r], "leaked", 0);
                product_ok = (int)row_int(rep.rows[r], "ok", 1);
                row_get(rep.rows[r], "why", why, sizeof why);
            }
        }
    }
    reply_free(&rep);

    /* take the one-off product off the shelf (soft delete keeps it in the audit) */
    char pb[16];
    snprintf(pb, sizeof pb, "%d", g_pid_product);
    if (client_call(admin, &rep, "PRODUCT_DELETE", "token", atok, "id", pb, NULL) == 0)
        reply_free(&rep);

    /* put the gateway back the way it was */
    char b[24];
    long long olds[3] = { old_fail, old_tmo, old_delay };
    for (int i = 0; i < 3; i++) {
        snprintf(b, sizeof b, "%lld", olds[i]);
        client_call(admin, &rep, "SET_CFG", "token", atok, "name", cfg[i][0], "value", b, NULL);
        reply_free(&rep);
    }

    long long expected = g_stock / g_qty;
    long long attempted = g_clients;
    int oversold = sold > g_stock || db_stock < 0;
    /* with declines enabled, availability legitimately rises when a reservation is released */
    int readers_meaningful = g_fail_pct == 0;
    int pass = product_ok && !oversold && (!readers_meaningful || c_dirty == 0);
    printf("\n================ flash sale result ================\n");
    printf("clients attempted        : %lld\n", attempted);
    printf("reservations granted     : %d   (denied: %d, errors: %d)\n", c_reserved, c_denied, c_errors);
    printf("orders placed            : %d\n", c_ordered);
    printf("units available at start : %d   -> max sellable orders: %lld\n", g_stock, expected);
    printf("units sold (paid)        : %lld\n", sold);
    printf("stock left in database   : %lld   (shm reserved: %lld)\n", db_stock, shm_reserved);
    printf("reader polls             : %d, inconsistent reads: %d%s\n", c_reads, c_dirty,
           readers_meaningful ? "" : "  (not judged: declines release stock)");
    printf("this product's audit     : %s %s\n", product_ok ? "ok" : "VIOLATION", why);
    if (leaked)
        printf("stranded reservations    : %lld (held back, never oversold; RECONCILE repairs)\n", leaked);
    printf("whole-store violations   : %lld   (counts leftovers from earlier unsafe runs)\n", violations);
    printf("verdict                  : %s\n", pass ? "PASS - no overselling, no lost updates, no dirty reads"
                                                  : "FAIL - consistency violated");
    printf("====================================================\n");
    free(th);
    return pass ? 0 : 1;
}
