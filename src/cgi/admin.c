/* admin.cgi: store management for staff (stock, orders) and admins (catalogue, users, system). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cgi/cgi.h"
#include "common/util.h"

static void back(const char *tab, const char *key, const char *msg)
{
    char enc[600], loc[800];
    url_encode(msg, enc, sizeof enc);
    snprintf(loc, sizeof loc, "/cgi-bin/admin.cgi?t=%s&%s=%s", tab, key, enc);
    cgi_redirect(loc, NULL);
}

static void cents_from(const char *rupees, char *out, size_t cap)
{
    snprintf(out, cap, "%lld", (long long)llround(atof(rupees) * 100.0));
}

static void do_post(void)
{
    const char *a = cgi_getd("action", "");
    const char *tab = cgi_getd("t", "products");
    reply_t rep = { 0 };
    int rc = -1;
    char price[24];
    const char *okmsg = "Done.";

    if (!strcmp(a, "product_add")) {
        cents_from(cgi_getd("price", "0"), price, sizeof price);
        rc = cgi_call(&rep, "PRODUCT_ADD", "sku", cgi_getd("sku", ""), "name", cgi_getd("name", ""), "category",
                      cgi_getd("category", "general"), "price_cents", price, "stock", cgi_getd("stock", "0"),
                      "description", cgi_getd("description", ""), NULL);
        okmsg = "Product added.";
    } else if (!strcmp(a, "product_update")) {
        cents_from(cgi_getd("price", "0"), price, sizeof price);
        rc = cgi_call(&rep, "PRODUCT_UPDATE", "id", cgi_getd("id", ""), "price_cents", price, NULL);
        okmsg = "Price updated.";
    } else if (!strcmp(a, "stock_adjust")) {
        rc = cgi_call(&rep, "STOCK_ADJUST", "id", cgi_getd("id", ""), "delta", cgi_getd("delta", "0"), NULL);
        okmsg = "Stock adjusted.";
    } else if (!strcmp(a, "product_delete")) {
        rc = cgi_call(&rep, "PRODUCT_DELETE", "id", cgi_getd("id", ""), NULL);
        okmsg = "Product removed from the catalogue.";
    } else if (!strcmp(a, "deliver")) {
        rc = cgi_call(&rep, "ORDER_SET_STATUS", "id", cgi_getd("id", ""), "status", "DELIVERED", NULL);
        okmsg = "Order marked delivered.";
    } else if (!strcmp(a, "user_role")) {
        rc = cgi_call(&rep, "USER_SET_ROLE", "id", cgi_getd("id", ""), "role", cgi_getd("role", ""), NULL);
        okmsg = "Role updated.";
    } else if (!strcmp(a, "set_cfg")) {
        rc = cgi_call(&rep, "SET_CFG", "name", cgi_getd("name", ""), "value", cgi_getd("value", ""), NULL);
        okmsg = "Setting applied to the running daemon.";
    } else if (!strcmp(a, "reconcile")) {
        rc = cgi_call(&rep, "RECONCILE", NULL);
        okmsg = "Shared memory rebuilt from the database.";
    }
    if (rc != 0)
        back(tab, "err", "Request could not be completed.");
    else if (!rep.ok)
        back(tab, "err", rep.msg);
    else
        back(tab, "msg", okmsg);
    if (rep.buf)
        reply_free(&rep);
}

static void tabs(const char *cur)
{
    printf("<div class=\"tabs\">");
    const char *names[][2] = { { "products", "Inventory" }, { "orders", "Orders" }, { "users", "Users" }, { "system", "System" } };
    for (int i = 0; i < 4; i++) {
        if (i >= 2 && cgi_role != ROLE_ADMIN)
            break;
        printf("<a class=\"%s\" href=\"/cgi-bin/admin.cgi?t=%s\">%s</a>", !strcmp(cur, names[i][0]) ? "on" : "", names[i][0],
               names[i][1]);
    }
    printf("</div>");
}

static void tab_products(void)
{
    reply_t rep = { 0 };
    if (cgi_call(&rep, "LIST_PRODUCTS", NULL) != 0 || !rep.ok)
        return;
    printf("<table><thead><tr><th>SKU</th><th>Product</th><th class=\"r\">Price</th><th class=\"r\">Stock</th>"
           "<th class=\"r\">Reserved</th><th class=\"r\">Available</th><th>Restock / write-off</th>%s</tr></thead><tbody>",
           cgi_role == ROLE_ADMIN ? "<th>Price</th><th></th>" : "");
    for (int i = 0; i < rep.nrows; i++) {
        const char *r = rep.rows[i];
        long long id = fldi(r, "id");
        printf("<tr><td>");
        h(fld(r, "sku"));
        printf("</td><td>");
        h(fld(r, "name"));
        printf("</td><td class=\"r\">");
        money(fldi(r, "price_cents"));
        printf("</td><td class=\"r\">%lld</td><td class=\"r\">%lld</td><td class=\"r\">%lld</td>", fldi(r, "stock"),
               fldi(r, "reserved"), fldi(r, "available"));
        printf("<td><form method=\"post\" class=\"inline\"><input type=\"hidden\" name=\"action\" value=\"stock_adjust\">"
               "<input type=\"hidden\" name=\"t\" value=\"products\"><input type=\"hidden\" name=\"id\" value=\"%lld\">"
               "<input class=\"qty\" name=\"delta\" type=\"number\" value=\"10\"><button class=\"btn small\">Apply</button></form></td>", id);
        if (cgi_role == ROLE_ADMIN) {
            printf("<td><form method=\"post\" class=\"inline\"><input type=\"hidden\" name=\"action\" value=\"product_update\">"
                   "<input type=\"hidden\" name=\"t\" value=\"products\"><input type=\"hidden\" name=\"id\" value=\"%lld\">"
                   "<input class=\"qty wide\" name=\"price\" value=\"%.2f\"><button class=\"btn small ghost\">Set</button></form></td>"
                   "<td><form method=\"post\" class=\"inline\"><input type=\"hidden\" name=\"action\" value=\"product_delete\">"
                   "<input type=\"hidden\" name=\"t\" value=\"products\"><input type=\"hidden\" name=\"id\" value=\"%lld\">"
                   "<button class=\"btn small danger\">Delete</button></form></td>",
                   id, fldi(r, "price_cents") / 100.0, id);
        }
        printf("</tr>");
    }
    printf("</tbody></table>");
    reply_free(&rep);
    if (cgi_role == ROLE_ADMIN)
        printf("<form class=\"card inline-form\" method=\"post\"><h2>Add product</h2>"
               "<input type=\"hidden\" name=\"action\" value=\"product_add\"><input type=\"hidden\" name=\"t\" value=\"products\">"
               "<input name=\"sku\" placeholder=\"SKU\" required><input name=\"name\" placeholder=\"Name\" required>"
               "<input name=\"category\" placeholder=\"Category\" value=\"general\">"
               "<input name=\"price\" placeholder=\"Price (rupees)\" required><input name=\"stock\" type=\"number\" placeholder=\"Stock\" value=\"0\">"
               "<input name=\"description\" placeholder=\"Description\"><button class=\"btn\">Add</button></form>");
}

static void tab_orders(void)
{
    const char *st = cgi_getd("status", "");
    printf("<form class=\"filters\" method=\"get\"><input type=\"hidden\" name=\"t\" value=\"orders\"><select name=\"status\">"
           "<option value=\"\">All statuses</option>");
    const char *sts[] = { "PLACED", "PAID", "PACKED", "SHIPPED", "DELIVERED", "CANCELLED" };
    for (int i = 0; i < 6; i++)
        printf("<option%s>%s</option>", !strcmp(st, sts[i]) ? " selected" : "", sts[i]);
    printf("</select><button class=\"btn\">Filter</button></form>");
    reply_t rep = { 0 };
    if (cgi_call(&rep, "ALL_ORDERS", "status", st, "limit", "100", NULL) != 0 || !rep.ok)
        return;
    printf("<table><thead><tr><th>Order</th><th>Customer</th><th>Placed</th><th>Status</th><th class=\"r\">Total</th><th></th></tr></thead><tbody>");
    for (int i = 0; i < rep.nrows; i++) {
        const char *r = rep.rows[i];
        const char *s = fld(r, "status");
        printf("<tr><td><a href=\"/cgi-bin/checkout.cgi?id=%lld\">#%lld</a></td><td>", fldi(r, "id"), fldi(r, "id"));
        h(fld(r, "username"));
        printf("</td><td>");
        h(fld(r, "created_at"));
        printf("</td><td><span class=\"pill %s\">%s</span></td><td class=\"r\">", s, s);
        money(fldi(r, "total_cents"));
        printf("</td><td>");
        if (!strcmp(s, "SHIPPED"))
            printf("<form method=\"post\" class=\"inline\"><input type=\"hidden\" name=\"action\" value=\"deliver\">"
                   "<input type=\"hidden\" name=\"t\" value=\"orders\"><input type=\"hidden\" name=\"id\" value=\"%lld\">"
                   "<button class=\"btn small\">Mark delivered</button></form>", fldi(r, "id"));
        printf("</td></tr>");
    }
    printf("</tbody></table>");
    reply_free(&rep);
}

static void tab_users(void)
{
    reply_t rep = { 0 };
    if (cgi_call(&rep, "USERS_LIST", NULL) != 0 || !rep.ok) {
        printf("<div class=\"banner err\">Only administrators can manage users.</div>");
        return;
    }
    printf("<table><thead><tr><th>ID</th><th>Username</th><th>Name</th><th>Email</th><th>Role</th><th>Change role</th></tr></thead><tbody>");
    for (int i = 0; i < rep.nrows; i++) {
        const char *r = rep.rows[i];
        printf("<tr><td>%lld</td><td>", fldi(r, "id"));
        h(fld(r, "username"));
        printf("</td><td>");
        h(fld(r, "full_name"));
        printf("</td><td>");
        h(fld(r, "email"));
        printf("</td><td><span class=\"role %s\">%s</span></td><td>", fld(r, "role"), fld(r, "role"));
        printf("<form method=\"post\" class=\"inline\"><input type=\"hidden\" name=\"action\" value=\"user_role\">"
               "<input type=\"hidden\" name=\"t\" value=\"users\"><input type=\"hidden\" name=\"id\" value=\"%lld\">"
               "<select name=\"role\"><option>customer</option><option>staff</option><option>admin</option></select>"
               "<button class=\"btn small\">Set</button></form></td></tr>", fldi(r, "id"));
    }
    printf("</tbody></table>");
    reply_free(&rep);
}

static void cfg_form(const char *name, const char *label, long long cur)
{
    printf("<form method=\"post\" class=\"cfg\"><input type=\"hidden\" name=\"action\" value=\"set_cfg\">"
           "<input type=\"hidden\" name=\"t\" value=\"system\"><input type=\"hidden\" name=\"name\" value=\"%s\">"
           "<label>%s<input name=\"value\" type=\"number\" value=\"%lld\"></label><button class=\"btn small\">Apply</button></form>",
           name, label, cur);
}

static void tab_system(void)
{
    reply_t rep = { 0 };
    if (cgi_call(&rep, "STATS", NULL) != 0 || !rep.ok || !rep.nrows) {
        printf("<div class=\"banner err\">Only administrators can view system status.</div>");
        return;
    }
    const char *r = rep.rows[0];
    long long unsafe = fldi(r, "unsafe_mode");
    if (unsafe)
        printf("<div class=\"banner err\"><b>Demo mode: UNSAFE.</b> Locking is disabled so races can be demonstrated. Overselling is possible.</div>");
    printf("<div class=\"stats\">");
    const char *keys[] = { "requests", "errors", "denied", "logins", "login_failures", "sessions", "active_holds",
                           "open_connections", "orders_placed", "orders_paid", "orders_cancelled", "reserve_ok",
                           "reserve_fail", "holds_expired", "lock_contended", "lock_recovered", "lock_timeouts",
                           "conn_accepted", "conn_rejected", "alerts", "uptime_s" };
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
        printf("<div class=\"stat\"><b>%lld</b><span>%s</span></div>", fldi(r, keys[i]), keys[i]);
    printf("</div><h2>Live settings</h2><div class=\"cfgs\">");
    cfg_form("hold_ttl_s", "Cart hold (seconds)", fldi(r, "hold_ttl_s"));
    cfg_form("pay_fail_pct", "Gateway decline %", fldi(r, "pay_fail_pct"));
    cfg_form("pay_timeout_pct", "Gateway lost-response %", fldi(r, "pay_timeout_pct"));
    cfg_form("pay_delay_ms", "Gateway delay (ms)", fldi(r, "pay_delay_ms"));
    cfg_form("ful_delay_ms", "Packing delay (ms)", fldi(r, "ful_delay_ms"));
    cfg_form("unsafe_mode", "Unsafe demo mode (0/1)", unsafe);
    printf("</div>");
    reply_free(&rep);

    printf("<h2>Consistency audit</h2><form method=\"get\" class=\"inline\"><input type=\"hidden\" name=\"t\" value=\"system\">"
           "<input type=\"hidden\" name=\"audit\" value=\"1\"><button class=\"btn\">Run audit</button></form> "
           "<form method=\"post\" class=\"inline\"><input type=\"hidden\" name=\"action\" value=\"reconcile\">"
           "<input type=\"hidden\" name=\"t\" value=\"system\"><button class=\"btn ghost\">Reconcile shared memory</button></form>");
    if (cgi_get("audit") && cgi_call(&rep, "INVARIANTS", NULL) == 0 && rep.ok) {
        printf("<table><thead><tr><th>SKU</th><th class=\"r\">DB stock</th><th class=\"r\">Received</th><th class=\"r\">Sold</th>"
               "<th class=\"r\">Placed</th><th class=\"r\">SHM stock</th><th class=\"r\">SHM reserved</th><th>Result</th></tr></thead><tbody>");
        for (int i = 0; i < rep.nrows; i++) {
            const char *q = rep.rows[i];
            if (!strcmp(fld(q, "kind"), "summary")) {
                printf("</tbody></table><p><b>%lld violation(s)</b>, %lld unit(s) in flight%s.</p>", fldi(q, "violations"),
                       fldi(q, "inflight_units"), fldi(q, "leaked_units") ? ", stranded reservations present (use Reconcile)" : "");
                break;
            }
            printf("<tr><td>");
            h(fld(q, "sku"));
            printf("</td><td class=\"r\">%lld</td><td class=\"r\">%lld</td><td class=\"r\">%lld</td><td class=\"r\">%lld</td>"
                   "<td class=\"r\">%lld</td><td class=\"r\">%lld</td><td>%s</td></tr>",
                   fldi(q, "db_stock"), fldi(q, "received"), fldi(q, "sold"), fldi(q, "placed"), fldi(q, "shm_stock"),
                   fldi(q, "shm_reserved"), fldi(q, "ok") ? "ok" : "VIOLATION");
        }
        reply_free(&rep);
    }

    printf("<h2>Audit trail</h2><pre class=\"log\">");
    if (cgi_call(&rep, "AUDIT_VIEW", "n", "40", NULL) == 0 && rep.ok) {
        for (int i = rep.nrows - 1; i >= 0; i--) {
            h(fld(rep.rows[i], "line"));
            printf("\n");
        }
        reply_free(&rep);
    }
    printf("</pre>");
}

int main(void)
{
    cgi_init();
    if (cgi_is_post()) {
        do_post();
        return 0;
    }
    const char *tab = cgi_getd("t", "products");
    cgi_page("Manage store");
    if (cgi_role < ROLE_STAFF) {
        printf("<div class=\"banner err\">This area is for staff and administrators.</div>");
        cgi_page_end();
        return 0;
    }
    tabs(tab);
    if (!strcmp(tab, "orders"))
        tab_orders();
    else if (!strcmp(tab, "users"))
        tab_users();
    else if (!strcmp(tab, "system"))
        tab_system();
    else
        tab_products();
    cgi_page_end();
    return 0;
}
