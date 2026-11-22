#include "daemon/reports.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "common/log.h"
#include "common/util.h"
#include "daemon/config.h"
#include "daemon/inventory.h"

#define SOLD_STATES "('PAID','PACKED','SHIPPED','DELIVERED')"

void report_sales(db_t *db, int days, resp_t *resp)
{
    if (days < 1)
        days = 1;
    if (days > 3650)
        days = 3650;
    MYSQL_RES *r = db_query(db,
        "SELECT COUNT(DISTINCT o.id), COALESCE(SUM(oi.qty*oi.unit_cents),0), COALESCE(SUM(oi.qty),0) "
        "FROM orders o JOIN order_items oi ON oi.order_id=o.id "
        "WHERE o.status IN " SOLD_STATES " AND o.created_at >= NOW() - INTERVAL %d DAY", days);
    if (!r) {
        resp_err(resp, 500, "database error");
        return;
    }
    resp_ok(resp);
    MYSQL_ROW row = mysql_fetch_row(r);
    long long orders = row ? atoll(row[0]) : 0, revenue = row ? atoll(row[1]) : 0;
    resp_row_begin(resp);
    resp_add_str(resp, "kind", "summary");
    resp_add_int(resp, "orders", orders);
    resp_add_int(resp, "revenue_cents", revenue);
    resp_add_int(resp, "units", row ? atoll(row[2]) : 0);
    resp_add_int(resp, "avg_order_cents", orders ? revenue / orders : 0);
    resp_row_end(resp);
    mysql_free_result(r);

    r = db_query(db,
        "SELECT p.sku, p.name, SUM(oi.qty), SUM(oi.qty*oi.unit_cents) AS rev "
        "FROM order_items oi JOIN orders o ON o.id=oi.order_id JOIN products p ON p.id=oi.product_id "
        "WHERE o.status IN " SOLD_STATES " AND o.created_at >= NOW() - INTERVAL %d DAY "
        "GROUP BY p.id ORDER BY rev DESC LIMIT 100", days);
    if (!r)
        return;
    while ((row = mysql_fetch_row(r))) {
        resp_row_begin(resp);
        resp_add_str(resp, "kind", "product");
        resp_add_str(resp, "sku", row[0]);
        resp_add_str(resp, "name", row[1]);
        resp_add_str(resp, "units", row[2]);
        resp_add_str(resp, "revenue_cents", row[3]);
        resp_row_end(resp);
    }
    mysql_free_result(r);
}

void report_status_counts(db_t *db, resp_t *resp)
{
    MYSQL_RES *r = db_query(db, "SELECT status, COUNT(*) FROM orders GROUP BY status");
    if (!r)
        return;
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(r))) {
        resp_row_begin(resp);
        resp_add_str(resp, "kind", "status");
        resp_add_str(resp, "status", row[0]);
        resp_add_str(resp, "count", row[1]);
        resp_row_end(resp);
    }
    mysql_free_result(r);
}

void report_low_stock(db_t *db, resp_t *resp)
{
    MYSQL_RES *r = db_query(db, "SELECT id, sku, name, low_threshold FROM products WHERE active=1 ORDER BY id");
    if (!r)
        return;
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(r))) {
        inv_snap_t s;
        if (inv_snapshot(atoi(row[0]), &s) != 0)
            continue;
        int avail = s.stock - s.reserved;
        if (avail > s.low_threshold)
            continue;
        resp_row_begin(resp);
        resp_add_str(resp, "kind", "lowstock");
        resp_add_str(resp, "sku", row[1]);
        resp_add_str(resp, "name", row[2]);
        resp_add_int(resp, "available", avail);
        resp_add_int(resp, "threshold", s.low_threshold);
        resp_row_end(resp);
    }
    mysql_free_result(r);
}

/* ---- CSV export under flock ---- */

struct buf {
    char *p;
    size_t len, cap;
};

static void bput(struct buf *b, const char *s)
{
    size_t n = strlen(s);
    if (b->len + n + 1 > b->cap) {
        b->cap = (b->cap ? b->cap * 2 : 4096) + n;
        b->p = realloc(b->p, b->cap);
        if (!b->p)
            abort();
    }
    memcpy(b->p + b->len, s, n + 1);
    b->len += n;
}

static void csv_field(struct buf *b, const char *s, int last)
{
    bput(b, "\"");
    for (; *s; s++) {
        char c[3] = { *s, 0, 0 };
        if (*s == '"') {
            c[1] = '"';
        }
        bput(b, c);
    }
    bput(b, last ? "\"\n" : "\",");
}

static int build_csv(db_t *db, const char *kind, struct buf *b)
{
    MYSQL_RES *r;
    MYSQL_ROW row;
    if (strcmp(kind, "sales") == 0) {
        bput(b, "sku,name,units,revenue_cents\n");
        r = db_query(db,
            "SELECT p.sku, p.name, SUM(oi.qty), SUM(oi.qty*oi.unit_cents) FROM order_items oi "
            "JOIN orders o ON o.id=oi.order_id JOIN products p ON p.id=oi.product_id "
            "WHERE o.status IN " SOLD_STATES " GROUP BY p.id ORDER BY p.sku");
        ;
        if (!r)
            return -1;
        while ((row = mysql_fetch_row(r))) {
            csv_field(b, row[0], 0); csv_field(b, row[1], 0); csv_field(b, row[2], 0); csv_field(b, row[3], 1);
        }
    } else if (strcmp(kind, "orders") == 0) {
        bput(b, "order_id,username,status,total_cents,created_at\n");
        r = db_query(db, "SELECT o.id, u.username, o.status, o.total_cents, o.created_at FROM orders o "
                         "JOIN users u ON u.id=o.user_id ORDER BY o.id");
        if (!r)
            return -1;
        while ((row = mysql_fetch_row(r))) {
            csv_field(b, row[0], 0); csv_field(b, row[1], 0); csv_field(b, row[2], 0);
            csv_field(b, row[3], 0); csv_field(b, row[4], 1);
        }
    } else if (strcmp(kind, "inventory") == 0) {
        bput(b, "sku,name,category,price_cents,stock,received,active\n");
        r = db_query(db, "SELECT sku, name, category, price_cents, stock, received, active FROM products ORDER BY sku");
        if (!r)
            return -1;
        while ((row = mysql_fetch_row(r))) {
            for (int i = 0; i < 7; i++)
                csv_field(b, row[i], i == 6);
        }
    } else {
        return -1;
    }
    mysql_free_result(r);
    return 0;
}

static int write_locked(const char *path, const struct buf *b, int truncate_existing)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0)
        return -1;
    while (flock(fd, LOCK_EX) < 0 && errno == EINTR)
        ;
    int rc = 0;
    if (truncate_existing && ftruncate(fd, 0) < 0)
        rc = -1;
    if (rc == 0 && lseek(fd, 0, SEEK_SET) < 0)
        rc = -1;
    if (rc == 0 && write_full(fd, b->p, b->len) < 0)
        rc = -1;
    if (rc == 0)
        fsync(fd);
    flock(fd, LOCK_UN);
    close(fd);
    return rc;
}

int report_export(db_t *db, const char *kind, char *name_out, size_t cap)
{
    struct buf b = { 0 };
    if (build_csv(db, kind, &b) != 0) {
        free(b.p);
        return -1;
    }
    mkdir_p(g_cfg.report_dir);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char ts[24];
    strftime(ts, sizeof ts, "%Y%m%d-%H%M%S", &tm);
    char name[96], path[300];
    snprintf(name, sizeof name, "%s-%s-%d.csv", kind, ts, (int)getpid());
    snprintf(path, sizeof path, "%s/%s", g_cfg.report_dir, name);
    int rc = write_locked(path, &b, 0);
    snprintf(path, sizeof path, "%s/%s-latest.csv", g_cfg.report_dir, kind);
    if (rc == 0)
        rc = write_locked(path, &b, 1);
    free(b.p);
    if (rc == 0)
        str_copy(name_out, cap, name);
    return rc;
}

static int safe_name(const char *n)
{
    if (!*n || strlen(n) > 90 || strstr(n, ".."))
        return 0;
    for (; *n; n++)
        if (!((*n >= 'a' && *n <= 'z') || (*n >= '0' && *n <= '9') || *n == '-' || *n == '_' || *n == '.'))
            return 0;
    return 1;
}

void report_list(resp_t *resp)
{
    DIR *d = opendir(g_cfg.report_dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || !strstr(e->d_name, ".csv"))
            continue;
        struct stat st;
        char path[600];
        snprintf(path, sizeof path, "%s/%s", g_cfg.report_dir, e->d_name);
        if (stat(path, &st) != 0)
            continue;
        resp_row_begin(resp);
        resp_add_str(resp, "name", e->d_name);
        resp_add_int(resp, "bytes", st.st_size);
        resp_add_int(resp, "mtime", st.st_mtime);
        resp_row_end(resp);
    }
    closedir(d);
}

int report_fetch(const char *name, resp_t *resp)
{
    if (!safe_name(name))
        return -1;
    char path[300];
    snprintf(path, sizeof path, "%s/%s", g_cfg.report_dir, name);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    flock(fd, LOCK_SH);                 /* never read a half-written export */
    FILE *f = fdopen(fd, "r");
    if (!f) {
        close(fd);
        return -1;
    }
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = '\0';
        resp_row_begin(resp);
        resp_add_str(resp, "line", line);
        resp_row_end(resp);
    }
    fclose(f);
    return 0;
}

/* ---- invariant audit ---- */

int report_invariants(db_t *db, resp_t *resp)
{
    MYSQL_RES *r = db_query(db,
        "SELECT p.id, p.sku, p.stock, p.received, "
        " COALESCE((SELECT SUM(oi.qty) FROM order_items oi JOIN orders o ON o.id=oi.order_id "
        "           WHERE oi.product_id=p.id AND o.status IN " SOLD_STATES "),0), "
        " COALESCE((SELECT SUM(oi.qty) FROM order_items oi JOIN orders o ON o.id=oi.order_id "
        "           WHERE oi.product_id=p.id AND o.status='PLACED'),0) "
        "FROM products p ORDER BY p.id");
    if (!r) {
        resp_err(resp, 500, "database error");
        return -1;
    }
    resp_ok(resp);
    int violations = 0;
    long long inflight = 0, leaked = 0;
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(r))) {
        int pid = atoi(row[0]);
        long long stock = atoll(row[2]), received = atoll(row[3]), sold = atoll(row[4]), placed = atoll(row[5]);
        inflight += placed;
        inv_snap_t s;
        int have = inv_snapshot(pid, &s) == 0;
        int holds = inv_holds_for_product(pid);
        char why[160] = "";
        int bad = 0;
        if (stock + sold != received) {
            bad = 1;
            snprintf(why + strlen(why), sizeof why - strlen(why), "conservation(stock+sold!=received) ");
        }
        if (stock < 0) {
            bad = 1;
            snprintf(why + strlen(why), sizeof why - strlen(why), "negative-stock(oversold) ");
        }
        if (have && s.stock != stock) {
            bad = 1;
            snprintf(why + strlen(why), sizeof why - strlen(why), "shm-stock-mismatch ");
        }
        long long leak = 0;
        if (have && s.reserved < placed + holds) {
            /* promised units are not all reserved: this is the direction that can oversell */
            bad = 1;
            snprintf(why + strlen(why), sizeof why - strlen(why), "reserved-deficit(oversell-risk) ");
        } else if (have && s.reserved > placed + holds) {
            /* units held back by a worker that died mid-request: safe, repaired by RECONCILE */
            leak = s.reserved - placed - holds;
            snprintf(why + strlen(why), sizeof why - strlen(why), "stranded-reservation(+%lld) ", leak);
        }
        leaked += leak;
        violations += bad;
        resp_row_begin(resp);
        resp_add_str(resp, "kind", "product");
        resp_add_int(resp, "id", pid);
        resp_add_str(resp, "sku", row[1]);
        resp_add_int(resp, "db_stock", stock);
        resp_add_int(resp, "received", received);
        resp_add_int(resp, "sold", sold);
        resp_add_int(resp, "placed", placed);
        resp_add_int(resp, "shm_stock", have ? s.stock : -1);
        resp_add_int(resp, "shm_reserved", have ? s.reserved : -1);
        resp_add_int(resp, "holds", holds);
        resp_add_int(resp, "ok", !bad);
        resp_add_int(resp, "leaked", leak);
        resp_add_str(resp, "why", why);
        resp_row_end(resp);
    }
    mysql_free_result(r);
    resp_row_begin(resp);
    resp_add_str(resp, "kind", "summary");
    resp_add_int(resp, "violations", violations);
    resp_add_int(resp, "inflight_units", inflight);
    resp_add_int(resp, "leaked_units", leaked);
    resp_row_end(resp);
    return violations;
}
