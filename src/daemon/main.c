/*
 * stored: the retail store daemon.
 *
 * The master process owns the shared resources (shared memory, message
 * queues, listening sockets, connection semaphore) and supervises its
 * children: socket workers, the hold reaper, payment workers and
 * fulfilment workers. It reacts to signals:
 *   SIGTERM/SIGINT graceful shutdown   SIGHUP reload config   SIGCHLD respawn
 *   SIGUSR1 dump statistics            SIGUSR2 low-stock alert notice
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/log.h"
#include "common/protocol.h"
#include "common/util.h"
#include "daemon/audit.h"
#include "daemon/config.h"
#include "daemon/handler.h"
#include "daemon/inventory.h"
#include "daemon/ledger.h"
#include "daemon/orders.h"
#include "daemon/pipeline.h"
#include "daemon/wal.h"

#define SEM_NAME "/retail_conn"
#define MAX_CONNS_PER_WORKER 256
#define IDLE_TIMEOUT_MS 60000

enum { K_WORKER, K_REAPER, K_PAY, K_FUL };

struct child {
    pid_t pid;
    int kind, idx;
};

static struct child kids[96];
static int nkids;
static char g_conf_path[512] = "conf/store.conf";
static char g_bindir[512];
static pid_t g_master;
static sem_t *g_sem;

static volatile sig_atomic_t f_stop, f_hup, f_usr1, f_usr2, f_chld;

static void on_signal(int sig)
{
    switch (sig) {
    case SIGTERM: case SIGINT: f_stop = 1; break;
    case SIGHUP: f_hup = 1; break;
    case SIGUSR1: f_usr1 = 1; break;
    case SIGUSR2: f_usr2 = 1; break;
    case SIGCHLD: f_chld = 1; break;
    }
}

static void install(int sig, void (*h)(int))
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = h;
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, NULL);          /* no SA_RESTART: blocking calls return EINTR */
}

/* ------------------------------------------------------------------ */
/* sockets                                                             */
/* ------------------------------------------------------------------ */

static int listen_unix(const char *path)
{
    unlink(path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    str_copy(sa.sun_path, sizeof sa.sun_path, path);
    if (fd < 0 || bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0 || listen(fd, 1024) < 0) {
        LOGE("unix listen %s: %s", path, strerror(errno));
        return -1;
    }
    chmod(path, 0660);
    return fd;
}

static int listen_tcp(const char *host, int port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    if (inet_pton(AF_INET, host, &sa.sin_addr) != 1 || bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0
        || listen(fd, 2048) < 0) {
        LOGE("tcp listen %s:%d: %s", host, port, strerror(errno));
        return -1;
    }
    return fd;
}

/* ------------------------------------------------------------------ */
/* socket worker                                                       */
/* ------------------------------------------------------------------ */

static void child_setup(void)
{
    sigset_t empty;
    sigemptyset(&empty);
    sigprocmask(SIG_SETMASK, &empty, NULL);
    install(SIGTERM, on_signal);
    install(SIGINT, on_signal);
    signal(SIGHUP, SIG_IGN);
    signal(SIGUSR1, SIG_IGN);
    signal(SIGUSR2, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_IGN);
    prctl(PR_SET_PDEATHSIG, SIGTERM);            /* die with the master, even on kill -9 */
    if (getppid() != g_master)
        _exit(0);
}

static void send_busy(int fd)
{
    resp_t r;
    resp_init(&r);
    resp_err(&r, 503, "server busy");
    frame_send(fd, r.buf, r.len);
    resp_free(&r);
}

static void worker_main(int idx, int ulis, int tlis)
{
    child_setup();
    char tag[24];
    snprintf(tag, sizeof tag, "worker%d", idx);
    log_init(tag, LL_INFO);
    audit_open(g_cfg.audit_file);
    wctx_t ctx;
    int tries = 0;
    while (db_open(&ctx.db) != 0) {
        if (++tries > 20 || f_stop)
            _exit(1);
        sleep_ms(500);
    }
    sem_t *sem = sem_open(SEM_NAME, 0);

    int conn[MAX_CONNS_PER_WORKER];
    long long last[MAX_CONNS_PER_WORKER];
    int nconn = 0;

    while (!f_stop) {
        struct pollfd pf[2 + MAX_CONNS_PER_WORKER];
        pf[0] = (struct pollfd){ ulis, POLLIN, 0 };
        pf[1] = (struct pollfd){ tlis, POLLIN, 0 };
        for (int i = 0; i < nconn; i++)
            pf[2 + i] = (struct pollfd){ conn[i], POLLIN, 0 };
        int npoll = nconn;                      /* only these have a valid pf[] entry */
        int r = poll(pf, (nfds_t)(2 + npoll), 500);
        if (r < 0)
            continue;
        long long now = mono_ms();

        for (int l = 0; l < 2; l++) {
            if (!(pf[l].revents & POLLIN))
                continue;
            int fd = accept4(pf[l].fd, NULL, NULL, SOCK_CLOEXEC);
            if (fd < 0)
                continue;                       /* another worker won the race */
            if (nconn >= MAX_CONNS_PER_WORKER || (sem && sem_trywait(sem) != 0)) {
                atomic_fetch_add(&g_shm->st.conn_rejected, 1);
                send_busy(fd);
                close(fd);
                continue;
            }
            struct timeval tv = { 5, 0 };
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
            if (l == 1) {
                int one = 1;
                setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            }
            conn[nconn] = fd;
            last[nconn++] = now;
            atomic_fetch_add(&g_shm->st.conn_accepted, 1);
        }

        for (int i = 0; i < npoll && i < nconn; i++) {
            int fd = conn[i];
            int drop = 0;
            if (pf[2 + i].revents & (POLLIN | POLLHUP | POLLERR)) {
                char *payload;
                int rc = frame_recv(fd, &payload, NULL);
                if (rc != 0) {
                    drop = 1;
                } else {
                    request_t req;
                    resp_t resp;
                    resp_init(&resp);
                    if (req_parse(&req, payload) != 0)
                        resp_err(&resp, 400, "malformed request");
                    else
                        handle_request(&ctx, &req, &resp);
                    if (frame_send(fd, resp.buf, resp.len) != 0)
                        drop = 1;
                    req_free(&req);
                    resp_free(&resp);
                    last[i] = now;
                }
            } else if (now - last[i] > IDLE_TIMEOUT_MS) {
                drop = 1;
            }
            if (drop) {
                close(fd);
                if (sem)
                    sem_post(sem);
                conn[i] = conn[nconn - 1];
                last[i] = last[nconn - 1];
                nconn--;
                i--;
                /* pf[] entries after i are now misaligned; they are rebuilt next iteration */
                break;
            }
        }
        atomic_store(&g_shm->worker_conns[idx], nconn);
    }

    for (int i = 0; i < nconn; i++) {
        close(conn[i]);
        if (sem)
            sem_post(sem);
    }
    atomic_store(&g_shm->worker_conns[idx], 0);
    db_close(&ctx.db);
    _exit(0);
}

/* ------------------------------------------------------------------ */
/* hold reaper                                                         */
/* ------------------------------------------------------------------ */

static void reaper_main(void)
{
    child_setup();
    log_init("reaper", LL_INFO);
    audit_open(g_cfg.audit_file);
    while (!f_stop) {
        int n = inv_reaper_pass();
        if (n)
            LOGI("released %d expired cart holds", n);
        sleep_ms(500);
    }
    _exit(0);
}

/* ------------------------------------------------------------------ */
/* supervision                                                         */
/* ------------------------------------------------------------------ */

static int g_ulis = -1, g_tlis = -1;

static void spawn(int kind, int idx)
{
    pid_t pid = fork();
    if (pid < 0) {
        LOGE("fork: %s", strerror(errno));
        return;
    }
    if (pid == 0) {
        if (kind == K_WORKER) {
            worker_main(idx, g_ulis, g_tlis);
        } else if (kind == K_REAPER) {
            reaper_main();
        } else {
            child_setup();
            if (g_ulis >= 0)
                close(g_ulis);
            if (g_tlis >= 0)
                close(g_tlis);
            char bin[600], num[16];
            snprintf(bin, sizeof bin, "%s/%s", g_bindir, kind == K_PAY ? "payment_worker" : "fulfilment_worker");
            snprintf(num, sizeof num, "%d", idx);
            execl(bin, bin, g_conf_path, num, (char *)NULL);
            LOGE("exec %s: %s", bin, strerror(errno));
            _exit(127);
        }
        _exit(0);
    }
    if (nkids < (int)ARRAY_LEN(kids))
        kids[nkids++] = (struct child){ pid, kind, idx };
}

static const char *kind_name(int k)
{
    return k == K_WORKER ? "worker" : k == K_REAPER ? "reaper" : k == K_PAY ? "payment" : "fulfilment";
}

static void reap_children(void)
{
    int st;
    pid_t pid;
    while ((pid = waitpid(-1, &st, WNOHANG)) > 0) {
        for (int i = 0; i < nkids; i++) {
            if (kids[i].pid != pid)
                continue;
            struct child c = kids[i];
            kids[i] = kids[--nkids];
            if (f_stop)
                break;
            LOGW("%s %d (pid %d) exited (status %d, signal %d); restarting", kind_name(c.kind), c.idx, pid,
                 WIFEXITED(st) ? WEXITSTATUS(st) : -1, WIFSIGNALED(st) ? WTERMSIG(st) : 0);
            if (c.kind == K_WORKER && g_sem) {
                /* hand back the connection permits the dead worker still held */
                int held = atomic_exchange(&g_shm->worker_conns[c.idx], 0);
                while (held-- > 0)
                    sem_post(g_sem);
            }
            sleep_ms(50);
            spawn(c.kind, c.idx);
            break;
        }
    }
}

static void dump_stats(void)
{
    stats_t *s = &g_shm->st;
    LOGI("stats: requests=%lld errors=%lld denied=%lld orders placed=%lld paid=%lld cancelled=%lld "
         "reserve ok=%lld fail=%lld expired=%lld lock contended=%lld recovered=%lld timeouts=%lld "
         "conns accepted=%lld rejected=%lld",
         (long long)atomic_load(&s->requests), (long long)atomic_load(&s->errors),
         (long long)atomic_load(&s->denied), (long long)atomic_load(&s->orders_placed),
         (long long)atomic_load(&s->orders_paid), (long long)atomic_load(&s->orders_cancelled),
         (long long)atomic_load(&s->reserve_ok), (long long)atomic_load(&s->reserve_fail),
         (long long)atomic_load(&s->holds_expired), (long long)atomic_load(&s->lock_contended),
         (long long)atomic_load(&s->lock_recovered), (long long)atomic_load(&s->lock_timeouts),
         (long long)atomic_load(&s->conn_accepted), (long long)atomic_load(&s->conn_rejected));
}

static void reload_config(void)
{
    config_t fresh;
    config_defaults(&fresh);
    if (config_load(&fresh, g_conf_path) != 0) {
        LOGE("reload: cannot read %s", g_conf_path);
        return;
    }
    tun_set("hold_ttl_s", fresh.hold_ttl_s);
    tun_set("pay_fail_pct", fresh.pay_fail_pct);
    tun_set("pay_timeout_pct", fresh.pay_timeout_pct);
    tun_set("pay_delay_ms", fresh.pay_delay_ms);
    tun_set("ful_delay_ms", fresh.ful_delay_ms);
    tun_set("unsafe_mode", fresh.unsafe_mode);
    LOGI("configuration reloaded from %s", g_conf_path);
    audit_log("system", "CONFIG_RELOAD", "SIGHUP");
}

static int take_pidfile(void)
{
    int fd = open("run/stored.pid", O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    struct flock fl = { .l_type = F_WRLCK, .l_whence = SEEK_SET };
    if (fd < 0 || fcntl(fd, F_SETLK, &fl) < 0) {
        fprintf(stderr, "stored is already running (pidfile locked)\n");
        return -1;
    }
    if (ftruncate(fd, 0) == 0) {
        char buf[24];
        int n = snprintf(buf, sizeof buf, "%d\n", (int)getpid());
        if (write(fd, buf, (size_t)n) < 0)
            return -1;
    }
    return fd;                                  /* lock lives as long as this fd stays open */
}

int main(int argc, char **argv)
{
    int unsafe = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--conf") == 0 && i + 1 < argc)
            str_copy(g_conf_path, sizeof g_conf_path, argv[++i]);
        else if (strcmp(argv[i], "--unsafe") == 0)
            unsafe = 1;
        else {
            fprintf(stderr, "usage: %s [--conf path] [--unsafe]\n", argv[0]);
            return 2;
        }
    }
    log_init("stored", LL_INFO);

    /* work relative to the project root (parent of the conf directory) */
    char real[PATH_MAX];
    if (!realpath(g_conf_path, real)) {
        fprintf(stderr, "cannot read config %s\n", g_conf_path);
        return 1;
    }
    str_copy(g_conf_path, sizeof g_conf_path, real);
    char tmp[PATH_MAX];
    str_copy(tmp, sizeof tmp, real);
    char *root = dirname(dirname(tmp));
    if (chdir(root) != 0) {
        perror("chdir");
        return 1;
    }
    ssize_t el = readlink("/proc/self/exe", g_bindir, sizeof g_bindir - 1);
    if (el < 0)
        return 1;
    g_bindir[el] = '\0';
    dirname(g_bindir);

    config_defaults(&g_cfg);
    config_load(&g_cfg, g_conf_path);
    if (unsafe)
        g_cfg.unsafe_mode = 1;
    mkdir_p("run");
    mkdir_p("data");
    mkdir_p(g_cfg.report_dir);

    int pidfd = take_pidfile();
    if (pidfd < 0)
        return 1;
    g_master = getpid();

    sigset_t block, orig;
    sigemptyset(&block);
    sigaddset(&block, SIGTERM);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGHUP);
    sigaddset(&block, SIGUSR1);
    sigaddset(&block, SIGUSR2);
    sigaddset(&block, SIGCHLD);
    sigprocmask(SIG_BLOCK, &block, &orig);
    install(SIGTERM, on_signal);
    install(SIGINT, on_signal);
    install(SIGHUP, on_signal);
    install(SIGUSR1, on_signal);
    install(SIGUSR2, on_signal);
    install(SIGCHLD, on_signal);
    signal(SIGPIPE, SIG_IGN);

    if (shm_create() != 0)
        return 1;
    sem_unlink(SEM_NAME);
    g_sem = sem_open(SEM_NAME, O_CREAT | O_EXCL, 0600, (unsigned)g_cfg.max_connections);
    if (g_sem == SEM_FAILED) {
        LOGE("sem_open: %s", strerror(errno));
        return 1;
    }
    if (pipe_open(1) != 0)
        return 1;
    audit_open(g_cfg.audit_file);
    wal_open(g_cfg.wal_file);
    ledger_open(g_cfg.ledger_file);

    /* crash recovery runs before any worker exists */
    db_t db;
    if (db_open(&db) != 0) {
        LOGE("database not reachable at %s (run scripts/db.sh start)", g_cfg.db_socket);
        return 1;
    }
    orders_recover(&db);
    if (inv_reload(&db, 1) < 0)
        return 1;
    db_close(&db);
    wal_close();

    g_ulis = listen_unix(g_cfg.unix_socket);
    g_tlis = listen_tcp(g_cfg.tcp_host, g_cfg.tcp_port);
    if (g_ulis < 0 || g_tlis < 0)
        return 1;

    for (int i = 0; i < g_cfg.workers && i < MAX_WORKERS; i++)
        spawn(K_WORKER, i);
    spawn(K_REAPER, 0);
    for (int i = 0; i < g_cfg.payment_workers; i++)
        spawn(K_PAY, i);
    for (int i = 0; i < g_cfg.fulfil_workers; i++)
        spawn(K_FUL, i);
    LOGI("stored up: pid %d, %d workers, unix=%s tcp=%s:%d, mode=%s", (int)getpid(), g_cfg.workers,
         g_cfg.unix_socket, g_cfg.tcp_host, g_cfg.tcp_port, g_cfg.unsafe_mode ? "UNSAFE (demo)" : "safe");
    audit_log("system", "START", "pid %d mode %s", (int)getpid(), g_cfg.unsafe_mode ? "unsafe" : "safe");

    while (!f_stop) {
        sigsuspend(&orig);
        if (f_chld) { f_chld = 0; reap_children(); }
        if (f_hup) { f_hup = 0; reload_config(); }
        if (f_usr1) { f_usr1 = 0; dump_stats(); }
        if (f_usr2) {
            f_usr2 = 0;
            LOGW("low-stock alert raised (see audit log), total alerts: %lld", (long long)atomic_load(&g_shm->st.alerts));
        }
    }

    LOGI("shutting down: draining %d children", nkids);
    for (int i = 0; i < nkids; i++)
        kill(kids[i].pid, SIGTERM);
    for (int waited = 0; nkids > 0 && waited < 100; waited++) {
        int st;
        pid_t p;
        while ((p = waitpid(-1, &st, WNOHANG)) > 0)
            for (int i = 0; i < nkids; i++)
                if (kids[i].pid == p) {
                    kids[i] = kids[--nkids];
                    break;
                }
        if (nkids > 0)
            sleep_ms(50);
    }
    for (int i = 0; i < nkids; i++)
        kill(kids[i].pid, SIGKILL);
    audit_log("system", "STOP", "clean shutdown");
    unlink(g_cfg.unix_socket);
    pipe_unlink();
    sem_unlink(SEM_NAME);
    shm_destroy();
    unlink("run/stored.pid");
    close(pidfd);
    return 0;
}
