/* checkout.cgi: place an order, list my orders, track one order. */
#include <stdio.h>
#include <string.h>

#include "cgi/cgi.h"
#include "common/util.h"

static const char *steps[] = { "PLACED", "PAID", "PACKED", "SHIPPED", "DELIVERED" };

static void status_pill(const char *s)
{
    printf("<span class=\"pill %s\">%s</span>", s, s);
}

static void tracker(const char *status)
{
    if (!strcmp(status, "CANCELLED")) {
        printf("<div class=\"track\"><div class=\"step cancelled\">CANCELLED</div></div>");
        return;
    }
    int reached = 0;
    for (int i = 0; i < 5; i++)
        if (!strcmp(status, steps[i]))
            reached = i;
    printf("<div class=\"track\">");
    for (int i = 0; i < 5; i++)
        printf("<div class=\"step%s\">%s</div>", i <= reached ? " done" : "", steps[i]);
    printf("</div>");
}

static void order_page(reply_t *rep)
{
    const char *head = rep->rows[0];
    const char *st = fld(head, "status");
    printf("<div class=\"card\"><p>Order <b>#%lld</b> &middot; ", fldi(head, "id"));
    status_pill(st);
    printf(" &middot; placed ");
    h(fld(head, "created_at"));
    printf(" &middot; by ");
    h(fld(head, "username"));
    printf("</p>");
    tracker(st);
    if (*fld(head, "cancel_reason")) {
        printf("<p class=\"banner err\">Cancelled: ");
        h(fld(head, "cancel_reason"));
        printf(". Your reserved items were released and you were not charged.</p>");
    }
    if (*fld(head, "pay_txn")) {
        printf("<p class=\"muted\">Payment reference ");
        h(fld(head, "pay_txn"));
        printf("</p>");
    }
    printf("<table><thead><tr><th>Item</th><th class=\"r\">Price</th><th class=\"r\">Qty</th><th class=\"r\">Subtotal</th></tr></thead><tbody>");
    for (int i = 1; i < rep->nrows; i++) {
        const char *r = rep->rows[i];
        if (strcmp(fld(r, "kind"), "item"))
            continue;
        printf("<tr><td>");
        h(fld(r, "name"));
        printf("</td><td class=\"r\">");
        money(fldi(r, "unit_cents"));
        printf("</td><td class=\"r\">%lld</td><td class=\"r\">", fldi(r, "qty"));
        money(fldi(r, "unit_cents") * fldi(r, "qty"));
        printf("</td></tr>");
    }
    printf("</tbody><tfoot><tr><td colspan=\"3\" class=\"r\"><b>Total</b></td><td class=\"r\"><b>");
    money(fldi(head, "total_cents"));
    printf("</b></td></tr></tfoot></table><h3>History</h3><ul class=\"timeline\">");
    for (int i = 1; i < rep->nrows; i++) {
        const char *r = rep->rows[i];
        if (strcmp(fld(r, "kind"), "event"))
            continue;
        printf("<li><b>");
        h(fld(r, "status"));
        printf("</b> <span class=\"muted\">");
        h(fld(r, "ts"));
        printf("</span></li>");
    }
    printf("</ul></div><p><a href=\"/cgi-bin/checkout.cgi\">&larr; All orders</a></p>");
}

int main(void)
{
    cgi_init();
    if (cgi_is_post()) {
        reply_t rep = { 0 };
        if (cgi_call(&rep, "CHECKOUT", "idem", cgi_getd("idem", ""), NULL) != 0) {
            cgi_redirect("/cgi-bin/cart.cgi?err=The+store+backend+is+not+reachable.", NULL);
            return 0;
        }
        if (!rep.ok) {
            char enc[500], loc[600];
            url_encode(rep.msg, enc, sizeof enc);
            snprintf(loc, sizeof loc, "/cgi-bin/cart.cgi?err=%s", enc);
            cgi_redirect(loc, NULL);
        } else {
            char loc[100];
            snprintf(loc, sizeof loc, "/cgi-bin/checkout.cgi?id=%lld&msg=Order+placed", fldi(rep.rows[0], "order_id"));
            cgi_redirect(loc, NULL);
        }
        reply_free(&rep);
        return 0;
    }

    const char *id = cgi_get("id");
    if (id) {
        reply_t rep = { 0 };
        int up = cgi_call(&rep, "ORDER_DETAIL", "id", id, NULL) == 0 && rep.ok && rep.nrows > 0;
        if (up) {
            const char *st = fld(rep.rows[0], "status");
            if (strcmp(st, "DELIVERED") && strcmp(st, "CANCELLED") && strcmp(st, "SHIPPED"))
                cgi_head_extra = "<meta http-equiv=\"refresh\" content=\"2\">";   /* live tracking */
        }
        cgi_page("Order");
        if (up)
            order_page(&rep);
        else
            printf("<div class=\"banner err\">%s</div>", rep.buf ? rep.msg : "Could not load the order.");
        if (rep.buf)
            reply_free(&rep);
        cgi_page_end();
        return 0;
    }
    cgi_page("My orders");
    reply_t rep = { 0 };
    if (cgi_call(&rep, "MY_ORDERS", NULL) != 0 || !rep.ok) {
        printf("<p class=\"muted\">Log in as a customer to see your orders.</p>");
        cgi_page_end();
        return 0;
    }
    if (rep.nrows == 0)
        printf("<p class=\"muted\">No orders yet.</p>");
    else {
        printf("<table><thead><tr><th>Order</th><th>Placed</th><th>Status</th><th class=\"r\">Total</th></tr></thead><tbody>");
        for (int i = 0; i < rep.nrows; i++) {
            const char *r = rep.rows[i];
            printf("<tr><td><a href=\"/cgi-bin/checkout.cgi?id=%lld\">#%lld</a></td><td>", fldi(r, "id"), fldi(r, "id"));
            h(fld(r, "created_at"));
            printf("</td><td>");
            status_pill(fld(r, "status"));
            printf("</td><td class=\"r\">");
            money(fldi(r, "total_cents"));
            printf("</td></tr>");
        }
        printf("</tbody></table>");
    }
    reply_free(&rep);
    cgi_page_end();
    return 0;
}
