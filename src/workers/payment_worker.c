/*
 * payment_worker: stage 1 of the order pipeline.
 *
 * Takes PLACED orders from the /retail_pay queue, charges them through the
 * gateway child process (pipes), and settles the order:
 *   charged   -> PAID  (stock committed, fulfilment notified)
 *   declined  -> CANCELLED (reservation released: the compensating step)
 *   timed out -> retried with the SAME idempotency key, so nobody is charged twice
 * Every step is journalled to the WAL first, so a crash can be recovered.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/log.h"
#include "common/util.h"
#include "daemon/audit.h"
#include "daemon/config.h"
#include "daemon/inventory.h"
#include "daemon/orders.h"
#include "daemon/pipeline.h"
#include "daemon/wal.h"
#include "workers/worker_common.h"

static pid_t gw_pid = -1;
static int to_gw = -1, from_gw = -1;
static char rbuf[1024];
static size_t rlen;

static void gateway_stop(void)
{
    if (to_gw >= 0)
        close(to_gw);
    if (from_gw >= 0)
        close(from_gw);
    to_gw = from_gw = -1;
    if (gw_pid > 0) {
        kill(gw_pid, SIGTERM);
        waitpid(gw_pid, NULL, 0);
    }
    gw_pid = -1;
    rlen = 0;
}

static int gateway_start(void)
{
    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC) < 0 || pipe2(out, O_CLOEXEC) < 0)
        return -1;
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        dup2(in[0], STDIN_FILENO);
        dup2(out[1], STDOUT_FILENO);
        char self[512], bin[600];
        ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
        self[n > 0 ? n : 0] = '\0';
        snprintf(bin, sizeof bin, "%.*s/gateway", (int)(strrchr(self, '/') - self), self);
        execl(bin, bin, g_cfg.ledger_file, (char *)NULL);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    to_gw = in[1];
    from_gw = out[0];
    gw_pid = pid;
    rlen = 0;
    return 0;
}

/* 1 charged (txn filled), 0 declined, -1 no usable answer */
static int gateway_charge(const char *key, long long cents, char *txn, size_t txn_cap)
{
    if (gw_pid < 0 && gateway_start() != 0)
        return -1;
    int delay = atomic_load(&g_shm->tun.pay_delay_ms);
    char req[160];
    int n = snprintf(req, sizeof req, "CHARGE %s %lld %d %d %d\n", key, cents,
                     atomic_load(&g_shm->tun.pay_fail_pct), atomic_load(&g_shm->tun.pay_timeout_pct), delay);
    if (write_full(to_gw, req, (size_t)n) != 0) {
        gateway_stop();
        return -1;
    }
    long long deadline = mono_ms() + 300 + 2 * delay;
    for (;;) {
        char *nl;
        while ((nl = memchr(rbuf, '\n', rlen)) != NULL) {
            *nl = '\0';
            char word[16], k[64], t[40] = "";
            int got = sscanf(rbuf, "%15s %63s %39s", word, k, t);
            memmove(rbuf, nl + 1, rlen - (size_t)(nl + 1 - rbuf));
            rlen -= (size_t)(nl + 1 - rbuf) + 0;
            rbuf[rlen] = '\0';
            if (got >= 2 && strcmp(k, key) == 0) {
                if (strcmp(word, "OK") == 0 && got == 3) {
                    str_copy(txn, txn_cap, t);
                    return 1;
                }
                if (strcmp(word, "DECLINED") == 0 || strcmp(word, "REJECTED") == 0)
                    return 0;
            }
        }
        long long left = deadline - mono_ms();
        if (left <= 0)
            return -1;
        struct pollfd pf = { from_gw, POLLIN, 0 };
        int r = poll(&pf, 1, (int)left);
        if (r < 0 && errno == EINTR && w_stop)
            return -1;
        if (r > 0) {
            ssize_t got = read(from_gw, rbuf + rlen, sizeof rbuf - rlen - 1);
            if (got <= 0) {
                gateway_stop();
                return -1;
            }
            rlen += (size_t)got;
            rbuf[rlen] = '\0';
        }
    }
}

static void process(long long oid)
{
    order_t o;
    if (orders_load(&w_db, oid, &o) != 0 || strcmp(o.status, "PLACED") != 0)
        return;                                   /* duplicate or already handled */
    char key[40], txn[40] = "";
    snprintf(key, sizeof key, "pay-%lld", oid);
    wal_append("PAY_BEGIN", oid, key);

    int res = -1;
    for (int attempt = 0; attempt < 4 && !w_stop; attempt++) {
        res = gateway_charge(key, o.total_cents, txn, sizeof txn);
        if (res >= 0)
            break;                                /* timeout: same key, so a retry cannot double charge */
    }
    if (res == 1) {
        wal_append("PAY_OK", oid, txn);
        int rc = orders_mark_paid(&w_db, oid, txn);
        if (rc == 1 || rc == 0) {
            wal_append("PAY_DONE", oid, txn);
            if (rc == 1)
                pipe_send_ful(oid);
        } else if (rc == -2) {
            orders_cancel(&w_db, oid, "stock inconsistency");
            wal_append("PAY_FAIL", oid, "inconsistent");
            audit_log("payment", "INCONSISTENT", "order %lld charged %s but stock check failed", oid, txn);
        }
        /* rc == -1: database hiccup, the sweep retries and the ledger replays the charge */
    } else if (res == 0) {
        orders_cancel(&w_db, oid, "payment declined");
        wal_append("PAY_FAIL", oid, "declined");
    }
    /* res == -1: leave PLACED; the sweep will try again */
}

int main(int argc, char **argv)
{
    int idx;
    if (worker_init("payment", argc, argv, &idx) != 0) {
        LOGE("payment worker init failed");
        return 1;
    }
    LOGI("payment worker %d ready", idx);
    long long next_sweep = mono_ms() + 1000;
    while (!w_stop) {
        long long oid;
        int r = pipe_recv_pay(&oid, 250);
        if (r == 1)
            process(oid);
        if (mono_ms() >= next_sweep) {
            next_sweep = mono_ms() + 1000;
            long long ids[32];
            int n = orders_stale(&w_db, "PLACED", 3, ids, 32);
            for (int i = 0; i < n && !w_stop; i++)
                process(ids[i]);
        }
    }
    gateway_stop();
    db_close(&w_db);
    return 0;
}
