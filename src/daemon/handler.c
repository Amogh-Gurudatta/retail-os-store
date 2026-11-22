#include "daemon/handler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/log.h"
#include "common/rbac.h"
#include "common/util.h"
#include "daemon/audit.h"
#include "daemon/auth.h"
#include "daemon/config.h"
#include "daemon/inventory.h"
#include "daemon/orders.h"
#include "daemon/reports.h"

typedef struct {
    wctx_t *ctx;
    request_t *req;
    resp_t *resp;
    ident_t id;
    const char *actor;
} call_t;

#define DB (&c->ctx->db)

static void fail(call_t *c, int code, const char *msg)
{
    resp_err(c->resp, code, msg);
    atomic_fetch_add(&g_shm->st.errors, 1);
}

#define NEED_STR(var, key)                                  \
    const char *var = req_str(c->req, key);                 \
    if (!var || !*var) { fail(c, 400, "missing " key); return; }
#define NEED_INT(var, key)                                  \
    long long var = req_int(c->req, key, -1);               \
    if (var < 0) { fail(c, 400, "missing or invalid " key); return; }

static void db_fail(call_t *c)
{
    fail(c, 500, "database error");
}

/* ---- tunables ---- */

int tun_set(const char *name, int v)
{
    tunables_t *t = &g_shm->tun;
    if (strcmp(name, "hold_ttl_s") == 0)       { if (v < 1 || v > 86400) return -2; atomic_store(&t->hold_ttl_s, v); }
    else if (strcmp(name, "pay_fail_pct") == 0)    { if (v < 0 || v > 100) return -2; atomic_store(&t->pay_fail_pct, v); }
    else if (strcmp(name, "pay_timeout_pct") == 0) { if (v < 0 || v > 100) return -2; atomic_store(&t->pay_timeout_pct, v); }
    else if (strcmp(name, "pay_delay_ms") == 0)    { if (v < 0 || v > 5000) return -2; atomic_store(&t->pay_delay_ms, v); }
    else if (strcmp(name, "ful_delay_ms") == 0)    { if (v < 0 || v > 5000) return -2; atomic_store(&t->ful_delay_ms, v); }
    else if (strcmp(name, "unsafe_mode") == 0)     { if (v < 0 || v > 1) return -2; atomic_store(&t->unsafe_mode, v); }
    else return -1;
    return 0;
}

/* ---- session ops ---- */

static void op_login(call_t *c)
{
    NEED_STR(user, "username");
    NEED_STR(pass, "password");
    char token[33];
    ident_t id;
    int rc = auth_login(DB, user, pass, token, &id);
    if (rc == 0) {
        atomic_fetch_add(&g_shm->st.logins, 1);
        audit_log(user, "LOGIN", "role=%s", role_name(id.role));
        resp_ok(c->resp);
        resp_row_begin(c->resp);
        resp_add_str(c->resp, "token", token);
        resp_add_str(c->resp, "role", role_name(id.role));
        resp_add_str(c->resp, "username", id.username);
        resp_add_int(c->resp, "user_id", id.user_id);
        resp_row_end(c->resp);
    } else if (rc == -1) {
        atomic_fetch_add(&g_shm->st.login_failures, 1);
        audit_log(user, "LOGIN_FAIL", "bad credentials");
        fail(c, 401, "invalid username or password");
    } else {
        fail(c, 500, "login unavailable");
    }
}

static void op_register(call_t *c)
{
    NEED_STR(user, "username");
    NEED_STR(pass, "password");
    int rc = auth_register(DB, user, pass, req_strd(c->req, "full_name", ""), req_strd(c->req, "email", ""));
    if (rc == 0) {
        audit_log(user, "REGISTER", "new customer account");
        resp_ok(c->resp);
    } else if (rc == -1) {
        fail(c, 409, "username already taken");
    } else if (rc == -2) {
        fail(c, 400, "username must be 3-32 letters/digits and password at least 6 characters");
    } else {
        fail(c, 500, "registration failed");
    }
}

static void op_whoami(call_t *c)
{
    resp_ok(c->resp);
    resp_row_begin(c->resp);
    resp_add_str(c->resp, "role", role_name(c->id.role));
    resp_add_str(c->resp, "username", c->id.valid ? c->id.username : "guest");
    resp_add_int(c->resp, "user_id", c->id.valid ? c->id.user_id : 0);
    resp_row_end(c->resp);
}

/* ---- catalogue ---- */

static void add_product_row(resp_t *resp, MYSQL_ROW row, int with_desc)
{
    int pid = atoi(row[0]);
    inv_snap_t s = { 0 };
    inv_snapshot(pid, &s);
    resp_row_begin(resp);
    resp_add_str(resp, "id", row[0]);
    resp_add_str(resp, "sku", row[1]);
    resp_add_str(resp, "name", row[2]);
    resp_add_str(resp, "category", row[3]);
    resp_add_str(resp, "price_cents", row[4]);
    resp_add_int(resp, "stock", s.stock);
    resp_add_int(resp, "reserved", s.reserved);
    resp_add_int(resp, "available", s.stock - s.reserved);
    if (with_desc)
        resp_add_str(resp, "description", row[5] ? row[5] : "");
    resp_row_end(resp);
}

static void op_list_products(call_t *c)
{
    const char *cat = req_strd(c->req, "category", "");
    const char *q = req_strd(c->req, "q", "");
    char pat[140];
    snprintf(pat, sizeof pat, "%%%.60s%%", q);
    MYSQL_RES *r = db_query(DB,
        "SELECT id, sku, name, category, price_cents FROM products WHERE active=1 "
        "AND (%d=0 OR category=%q) AND (%d=0 OR name LIKE %q OR sku LIKE %q) ORDER BY category, name",
        *cat != 0, cat, *q != 0, pat, pat);
    if (!r)
        return db_fail(c);
    resp_ok(c->resp);
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(r)))
        add_product_row(c->resp, row, 0);
    mysql_free_result(r);
}

static void op_get_product(call_t *c)
{
    NEED_INT(id, "id");
    MYSQL_RES *r = db_query(DB, "SELECT id, sku, name, category, price_cents, description FROM products "
                                "WHERE id=%lld AND active=1", id);
    if (!r)
        return db_fail(c);
    MYSQL_ROW row = mysql_fetch_row(r);
    if (!row) {
        mysql_free_result(r);
        return fail(c, 404, "no such product");
    }
    resp_ok(c->resp);
    add_product_row(c->resp, row, 1);
    mysql_free_result(r);
}

/* ---- cart & checkout ---- */

static void op_cart_add(call_t *c)
{
    NEED_INT(pid, "product_id");
    NEED_INT(qty, "qty");
    if (qty < 1 || qty > 100)
        return fail(c, 400, "quantity must be between 1 and 100");
    int rc = cart_add(c->id.user_id, (int)pid, (int)qty);
    if (rc == -1)
        return fail(c, 409, "not enough stock available");
    if (rc == -2)
        return fail(c, 503, "too many held items, try again shortly");
    if (rc == -3)
        return fail(c, 404, "no such product");
    resp_ok(c->resp);
    resp_row_begin(c->resp);
    resp_add_int(c->resp, "hold_seconds", atomic_load(&g_shm->tun.hold_ttl_s));
    resp_row_end(c->resp);
}

static void op_cart_remove(call_t *c)
{
    NEED_INT(pid, "product_id");
    if (cart_remove(c->id.user_id, (int)pid) != 0)
        return fail(c, 404, "item not in cart");
    resp_ok(c->resp);
}

static void op_cart_view(call_t *c)
{
    cart_line_t lines[64];
    int n = cart_list(c->id.user_id, lines, 64);
    char names[1024] = "0";
    for (int i = 0; i < n; i++)
        snprintf(names + strlen(names), sizeof names - strlen(names), ",%d", lines[i].pid);
    resp_ok(c->resp);
    if (n == 0)
        return;
    MYSQL_RES *r = db_query(DB, "SELECT id, name FROM products WHERE id IN (%s)", names);
    if (!r)
        return;
    long long now = mono_ms();
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(r))) {
        int pid = atoi(row[0]);
        for (int i = 0; i < n; i++) {
            if (lines[i].pid != pid)
                continue;
            inv_snap_t s = { 0 };
            inv_snapshot(pid, &s);
            resp_row_begin(c->resp);
            resp_add_int(c->resp, "product_id", pid);
            resp_add_str(c->resp, "name", row[1]);
            resp_add_int(c->resp, "qty", lines[i].qty);
            resp_add_int(c->resp, "unit_cents", s.price_cents);
            resp_add_int(c->resp, "line_cents", (long long)s.price_cents * lines[i].qty);
            resp_add_int(c->resp, "expires_in_s", (lines[i].expires_ms - now) / 1000);
            resp_row_end(c->resp);
        }
    }
    mysql_free_result(r);
}

static void op_checkout(call_t *c)
{
    char fallback[40];
    const char *idem = req_str(c->req, "idem");
    if (!idem || !*idem) {
        rand_hex(fallback, 12);
        idem = fallback;
    }
    long long total = 0;
    int err = 0;
    long long oid = orders_checkout(DB, c->id.user_id, idem, &total, &err);
    if (oid < 0) {
        if (err == CHECKOUT_EMPTY)
            return fail(c, 400, "your cart is empty (holds expire after a few minutes)");
        if (err == CHECKOUT_LOCK)
            return fail(c, 503, "busy, please retry");
        return db_fail(c);
    }
    audit_log(c->actor, "CHECKOUT", "order %lld total %lld", oid, total);
    resp_ok(c->resp);
    resp_row_begin(c->resp);
    resp_add_int(c->resp, "order_id", oid);
    resp_add_int(c->resp, "total_cents", total);
    resp_row_end(c->resp);
}

static void order_rows(call_t *c, MYSQL_RES *r, int with_user)
{
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(r))) {
        resp_row_begin(c->resp);
        resp_add_str(c->resp, "id", row[0]);
        resp_add_str(c->resp, "status", row[1]);
        resp_add_str(c->resp, "total_cents", row[2]);
        resp_add_str(c->resp, "created_at", row[3]);
        if (with_user)
            resp_add_str(c->resp, "username", row[4]);
        resp_row_end(c->resp);
    }
}

static void op_my_orders(call_t *c)
{
    MYSQL_RES *r = db_query(DB, "SELECT id, status, total_cents, created_at FROM orders WHERE user_id=%d "
                                "ORDER BY id DESC LIMIT 100", c->id.user_id);
    if (!r)
        return db_fail(c);
    resp_ok(c->resp);
    order_rows(c, r, 0);
    mysql_free_result(r);
}

static void op_all_orders(call_t *c)
{
    const char *st = req_strd(c->req, "status", "");
    long long lim = req_int(c->req, "limit", 100);
    if (lim < 1 || lim > 500)
        lim = 100;
    MYSQL_RES *r = db_query(DB,
        "SELECT o.id, o.status, o.total_cents, o.created_at, u.username FROM orders o JOIN users u ON u.id=o.user_id "
        "WHERE (%d=0 OR o.status=%q) ORDER BY o.id DESC LIMIT %lld", *st != 0, st, lim);
    if (!r)
        return db_fail(c);
    resp_ok(c->resp);
    order_rows(c, r, 1);
    mysql_free_result(r);
}

static void op_order_detail(call_t *c)
{
    NEED_INT(oid, "id");
    MYSQL_RES *r = db_query(DB, "SELECT o.id, o.user_id, o.status, o.total_cents, IFNULL(o.pay_txn,''), "
                                "IFNULL(o.cancel_reason,''), o.created_at, u.username FROM orders o "
                                "JOIN users u ON u.id=o.user_id WHERE o.id=%lld", oid);
    if (!r)
        return db_fail(c);
    MYSQL_ROW row = mysql_fetch_row(r);
    if (!row) {
        mysql_free_result(r);
        return fail(c, 404, "no such order");
    }
    if (c->id.role == ROLE_CUSTOMER && atoi(row[1]) != c->id.user_id) {
        mysql_free_result(r);
        audit_log(c->actor, "DENIED", "order %lld belongs to another customer", oid);
        atomic_fetch_add(&g_shm->st.denied, 1);
        return fail(c, 403, "that order belongs to another customer");
    }
    resp_ok(c->resp);
    resp_row_begin(c->resp);
    resp_add_str(c->resp, "kind", "order");
    resp_add_str(c->resp, "id", row[0]);
    resp_add_str(c->resp, "status", row[2]);
    resp_add_str(c->resp, "total_cents", row[3]);
    resp_add_str(c->resp, "pay_txn", row[4]);
    resp_add_str(c->resp, "cancel_reason", row[5]);
    resp_add_str(c->resp, "created_at", row[6]);
    resp_add_str(c->resp, "username", row[7]);
    resp_row_end(c->resp);
    mysql_free_result(r);

    r = db_query(DB, "SELECT oi.product_id, p.name, oi.qty, oi.unit_cents FROM order_items oi "
                     "JOIN products p ON p.id=oi.product_id WHERE oi.order_id=%lld", oid);
    while (r && (row = mysql_fetch_row(r))) {
        resp_row_begin(c->resp);
        resp_add_str(c->resp, "kind", "item");
        resp_add_str(c->resp, "product_id", row[0]);
        resp_add_str(c->resp, "name", row[1]);
        resp_add_str(c->resp, "qty", row[2]);
        resp_add_str(c->resp, "unit_cents", row[3]);
        resp_row_end(c->resp);
    }
    if (r)
        mysql_free_result(r);
    r = db_query(DB, "SELECT status, note, ts FROM order_events WHERE order_id=%lld ORDER BY id", oid);
    while (r && (row = mysql_fetch_row(r))) {
        resp_row_begin(c->resp);
        resp_add_str(c->resp, "kind", "event");
        resp_add_str(c->resp, "status", row[0]);
        resp_add_str(c->resp, "note", row[1]);
        resp_add_str(c->resp, "ts", row[2]);
        resp_row_end(c->resp);
    }
    if (r)
        mysql_free_result(r);
}

static void op_order_set_status(call_t *c)
{
    NEED_INT(oid, "id");
    NEED_STR(st, "status");
    if (strcmp(st, "DELIVERED") != 0)
        return fail(c, 400, "only DELIVERED can be set manually; the pipeline handles the rest");
    int rc = orders_advance(DB, oid, "SHIPPED", "DELIVERED");
    if (rc < 0)
        return db_fail(c);
    if (rc == 0)
        return fail(c, 409, "order is not in SHIPPED state");
    audit_log(c->actor, "ORDER_DELIVERED", "order %lld", oid);
    resp_ok(c->resp);
}

/* ---- admin: products ---- */

static void op_product_add(call_t *c)
{
    NEED_STR(sku, "sku");
    NEED_STR(name, "name");
    NEED_INT(price, "price_cents");
    long long stock = req_int(c->req, "stock", 0);
    long long low = req_int(c->req, "low_threshold", 5);
    if (price < 1 || price > 100000000 || stock < 0 || stock > 10000000 || low < 0)
        return fail(c, 400, "invalid price, stock or threshold");
    long long n = db_exec(DB, "INSERT INTO products (sku, name, description, category, price_cents, stock, received, low_threshold) "
                              "VALUES (%q, %q, %q, %q, %lld, %lld, %lld, %lld)",
                          sku, name, req_strd(c->req, "description", ""), req_strd(c->req, "category", "general"),
                          price, stock, stock, low);
    if (n < 0)
        return db_dup_key(DB) ? fail(c, 409, "SKU already exists") : db_fail(c);
    long long id = db_insert_id(DB);
    if (id <= 0 || id >= MAX_PRODUCTS) {
        db_exec(DB, "DELETE FROM products WHERE id=%lld", id);
        return fail(c, 507, "product table full");
    }
    inv_set_product((int)id, 1, (int)stock, 0, (int)price, (int)low);
    audit_log(c->actor, "PRODUCT_ADD", "id %lld sku %s stock %lld", id, sku, stock);
    resp_ok(c->resp);
    resp_row_begin(c->resp);
    resp_add_int(c->resp, "id", id);
    resp_row_end(c->resp);
}

static void op_product_update(call_t *c)
{
    NEED_INT(id, "id");
    inv_snap_t s;
    if (inv_snapshot((int)id, &s) != 0)
        return fail(c, 404, "no such product");
    const char *v;
    if ((v = req_str(c->req, "name")) && *v)
        db_exec(DB, "UPDATE products SET name=%q WHERE id=%lld", v, id);
    if ((v = req_str(c->req, "category")) && *v)
        db_exec(DB, "UPDATE products SET category=%q WHERE id=%lld", v, id);
    if ((v = req_str(c->req, "description")))
        db_exec(DB, "UPDATE products SET description=%q WHERE id=%lld", v, id);
    long long price = req_int(c->req, "price_cents", -1);
    if (price > 0 && price <= 100000000) {
        db_exec(DB, "UPDATE products SET price_cents=%lld WHERE id=%lld", price, id);
        inv_set_price((int)id, (int)price);
    }
    long long low = req_int(c->req, "low_threshold", -1);
    if (low >= 0) {
        db_exec(DB, "UPDATE products SET low_threshold=%lld WHERE id=%lld", low, id);
        inv_set_low((int)id, (int)low);
    }
    audit_log(c->actor, "PRODUCT_UPDATE", "id %lld", id);
    resp_ok(c->resp);
}

static void op_product_delete(call_t *c)
{
    NEED_INT(id, "id");
    long long n = db_exec(DB, "UPDATE products SET active=0 WHERE id=%lld", id);
    if (n < 0)
        return db_fail(c);
    inv_set_active((int)id, 0);
    audit_log(c->actor, "PRODUCT_DELETE", "id %lld (soft delete)", id);
    resp_ok(c->resp);
}

static void op_stock_adjust(call_t *c)
{
    NEED_INT(id, "id");
    long long delta = req_int(c->req, "delta", 0);
    if (delta == 0 || delta > 1000000 || delta < -1000000)
        return fail(c, 400, "delta must be a non-zero number within 1,000,000");
    int ns = inv_add_stock((int)id, (int)delta);
    if (ns < 0)
        return fail(c, 409, "would drop stock below zero or below units already reserved");
    long long n = db_exec(DB, "UPDATE products SET stock=stock+%lld, received=received+%lld WHERE id=%lld",
                          delta, delta, id);
    if (n < 0) {
        inv_add_stock((int)id, (int)-delta);
        return db_fail(c);
    }
    audit_log(c->actor, "STOCK_ADJUST", "product %lld delta %+lld -> %d", id, delta, ns);
    resp_ok(c->resp);
    resp_row_begin(c->resp);
    resp_add_int(c->resp, "stock", ns);
    resp_row_end(c->resp);
}

/* ---- reports & system ---- */

static void op_report_sales(call_t *c)
{
    report_sales(DB, (int)req_int(c->req, "days", 30), c->resp);
    report_status_counts(DB, c->resp);
    report_low_stock(DB, c->resp);
}

static void op_report_export(call_t *c)
{
    NEED_STR(kind, "kind");
    char name[96];
    if (report_export(DB, kind, name, sizeof name) != 0)
        return fail(c, 400, "unknown report kind (sales, orders, inventory) or write failure");
    audit_log(c->actor, "REPORT_EXPORT", "%s", name);
    resp_ok(c->resp);
    resp_row_begin(c->resp);
    resp_add_str(c->resp, "name", name);
    resp_row_end(c->resp);
}

static void op_report_fetch(call_t *c)
{
    NEED_STR(name, "name");
    resp_ok(c->resp);
    if (report_fetch(name, c->resp) != 0)
        fail(c, 404, "no such report");
}

static void op_stats(call_t *c)
{
    stats_t *s = &g_shm->st;
    int sessions = 0, holds = 0, conns = 0;
    plock(&g_shm->sess_mu);
    for (int i = 0; i < MAX_SESSIONS; i++)
        sessions += g_shm->sessions[i].used;
    punlock(&g_shm->sess_mu);
    plock(&g_shm->holds_mu);
    for (int i = 0; i < MAX_HOLDS; i++)
        holds += g_shm->holds[i].used;
    punlock(&g_shm->holds_mu);
    for (int i = 0; i < MAX_WORKERS; i++)
        conns += atomic_load(&g_shm->worker_conns[i]);
    resp_ok(c->resp);
    resp_row_begin(c->resp);
#define S(f) resp_add_int(c->resp, #f, atomic_load(&s->f));
    S(requests) S(errors) S(denied) S(logins) S(login_failures)
    S(reserve_ok) S(reserve_fail) S(holds_expired)
    S(orders_placed) S(orders_paid) S(orders_cancelled)
    S(lock_contended) S(lock_recovered) S(lock_timeouts)
    S(conn_accepted) S(conn_rejected) S(alerts)
#undef S
    resp_add_int(c->resp, "sessions", sessions);
    resp_add_int(c->resp, "active_holds", holds);
    resp_add_int(c->resp, "open_connections", conns);
    resp_add_int(c->resp, "uptime_s", (wall_ms() - g_shm->started_ms) / 1000);
    resp_add_int(c->resp, "hold_ttl_s", atomic_load(&g_shm->tun.hold_ttl_s));
    resp_add_int(c->resp, "pay_fail_pct", atomic_load(&g_shm->tun.pay_fail_pct));
    resp_add_int(c->resp, "pay_timeout_pct", atomic_load(&g_shm->tun.pay_timeout_pct));
    resp_add_int(c->resp, "pay_delay_ms", atomic_load(&g_shm->tun.pay_delay_ms));
    resp_add_int(c->resp, "ful_delay_ms", atomic_load(&g_shm->tun.ful_delay_ms));
    resp_add_int(c->resp, "unsafe_mode", atomic_load(&g_shm->tun.unsafe_mode));
    resp_add_int(c->resp, "master_pid", g_shm->master_pid);
    resp_row_end(c->resp);
}

static void op_set_cfg(call_t *c)
{
    NEED_STR(name, "name");
    NEED_INT(value, "value");
    int rc = tun_set(name, (int)value);
    if (rc == -1)
        return fail(c, 400, "unknown setting");
    if (rc == -2)
        return fail(c, 400, "value out of range");
    audit_log(c->actor, "SET_CFG", "%s=%lld", name, value);
    resp_ok(c->resp);
}

static void op_users_list(call_t *c)
{
    MYSQL_RES *r = db_query(DB, "SELECT id, username, role, full_name, email, created_at FROM users ORDER BY id");
    if (!r)
        return db_fail(c);
    resp_ok(c->resp);
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(r))) {
        resp_row_begin(c->resp);
        resp_add_str(c->resp, "id", row[0]);
        resp_add_str(c->resp, "username", row[1]);
        resp_add_str(c->resp, "role", row[2]);
        resp_add_str(c->resp, "full_name", row[3]);
        resp_add_str(c->resp, "email", row[4]);
        resp_add_str(c->resp, "created_at", row[5]);
        resp_row_end(c->resp);
    }
    mysql_free_result(r);
}

static void op_user_set_role(call_t *c)
{
    NEED_INT(uid, "id");
    NEED_STR(role, "role");
    if (strcmp(role, "admin") && strcmp(role, "staff") && strcmp(role, "customer"))
        return fail(c, 400, "role must be admin, staff or customer");
    if (uid == c->id.user_id)
        return fail(c, 409, "you cannot change your own role");
    long long n = db_exec(DB, "UPDATE users SET role=%q WHERE id=%lld", role, uid);
    if (n < 0)
        return db_fail(c);
    auth_update_role((int)uid, role_from_name(role));
    audit_log(c->actor, "USER_SET_ROLE", "user %lld -> %s", uid, role);
    resp_ok(c->resp);
}

/* ---- dispatcher ---- */

void handle_request(wctx_t *ctx, request_t *req, resp_t *resp)
{
    atomic_fetch_add(&g_shm->st.requests, 1);
    call_t c = { .ctx = ctx, .req = req, .resp = resp };
    c.id = auth_session(req_str(req, "token"));
    c.actor = c.id.valid ? c.id.username : "guest";

    op_t op = op_lookup(req->op);
    if (op == OP_UNKNOWN)
        return fail(&c, 400, "unknown operation");
    if (!rbac_allowed(c.id.role, op)) {
        atomic_fetch_add(&g_shm->st.denied, 1);
        audit_log(c.actor, "DENIED", "%s as %s", req->op, role_name(c.id.role));
        resp_err(resp, c.id.valid ? 403 : 401, c.id.valid ? "your role is not allowed to do that" : "please log in");
        return;
    }

    switch (op) {
    case OP_PING:           resp_ok(resp); break;
    case OP_LOGIN:          op_login(&c); break;
    case OP_REGISTER:       op_register(&c); break;
    case OP_LOGOUT:         auth_logout(req_str(req, "token")); resp_ok(resp); break;
    case OP_WHOAMI:         op_whoami(&c); break;
    case OP_LIST_PRODUCTS:  op_list_products(&c); break;
    case OP_GET_PRODUCT:    op_get_product(&c); break;
    case OP_CART_ADD:       op_cart_add(&c); break;
    case OP_CART_REMOVE:    op_cart_remove(&c); break;
    case OP_CART_VIEW:      op_cart_view(&c); break;
    case OP_CHECKOUT:       op_checkout(&c); break;
    case OP_MY_ORDERS:      op_my_orders(&c); break;
    case OP_ORDER_DETAIL:   op_order_detail(&c); break;
    case OP_ALL_ORDERS:     op_all_orders(&c); break;
    case OP_ORDER_SET_STATUS: op_order_set_status(&c); break;
    case OP_PRODUCT_ADD:    op_product_add(&c); break;
    case OP_PRODUCT_UPDATE: op_product_update(&c); break;
    case OP_PRODUCT_DELETE: op_product_delete(&c); break;
    case OP_STOCK_ADJUST:   op_stock_adjust(&c); break;
    case OP_REPORT_SALES:   op_report_sales(&c); break;
    case OP_REPORT_EXPORT:  op_report_export(&c); break;
    case OP_REPORT_LIST:    resp_ok(resp); report_list(resp); break;
    case OP_REPORT_FETCH:   op_report_fetch(&c); break;
    case OP_STATS:          op_stats(&c); break;
    case OP_AUDIT_VIEW:     resp_ok(resp); audit_tail((int)req_int(req, "n", 100), resp); break;
    case OP_SET_CFG:        op_set_cfg(&c); break;
    case OP_INVARIANTS:     report_invariants(&ctx->db, resp); break;
    case OP_RECONCILE: {
        int rc = inv_reload(&ctx->db, 0);
        if (rc == -2) { fail(&c, 409, "orders are in flight; reconcile only when idle"); break; }
        if (rc < 0) { db_fail(&c); break; }
        audit_log(c.actor, "RECONCILE", "%d products reloaded", rc);
        resp_ok(resp);
        break;
    }
    case OP_USERS_LIST:     op_users_list(&c); break;
    case OP_USER_SET_ROLE:  op_user_set_role(&c); break;
    default:                fail(&c, 400, "unhandled operation"); break;
    }
}
