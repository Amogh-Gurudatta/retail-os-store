/* cart.cgi: the cart is a set of time-limited stock reservations held by the daemon. */
#include <stdio.h>
#include <string.h>

#include "cgi/cgi.h"
#include "common/util.h"

static void back(const char *key, const char *msg)
{
    char enc[600], loc[700];
    url_encode(msg, enc, sizeof enc);
    snprintf(loc, sizeof loc, "/cgi-bin/cart.cgi?%s=%s", key, enc);
    cgi_redirect(loc, NULL);
}

int main(void)
{
    cgi_init();
    if (cgi_is_post()) {
        const char *action = cgi_getd("action", "");
        reply_t rep = { 0 };
        int rc = -1;
        if (!strcmp(action, "add"))
            rc = cgi_call(&rep, "CART_ADD", "product_id", cgi_getd("product_id", ""), "qty", cgi_getd("qty", "1"), NULL);
        else if (!strcmp(action, "remove"))
            rc = cgi_call(&rep, "CART_REMOVE", "product_id", cgi_getd("product_id", ""), NULL);
        if (rc != 0) {
            back("err", "The store backend is not reachable.");
        } else if (!rep.ok) {
            back("err", rep.msg);
            reply_free(&rep);
        } else {
            back("msg", !strcmp(action, "add") ? "Added to cart. Your items are reserved for a few minutes." : "Item removed.");
            reply_free(&rep);
        }
        return 0;
    }

    cgi_page("Your cart");
    reply_t rep = { 0 };
    if (cgi_role == ROLE_GUEST) {
        printf("<p><a href=\"/cgi-bin/login.cgi\">Log in</a> to use the cart.</p>");
        cgi_page_end();
        return 0;
    }
    if (cgi_call(&rep, "CART_VIEW", NULL) != 0 || !rep.ok) {
        printf("<div class=\"banner err\">Only customers have a cart.</div>");
        cgi_page_end();
        return 0;
    }
    if (rep.nrows == 0) {
        printf("<p class=\"muted\">Your cart is empty. <a href=\"/cgi-bin/catalog.cgi\">Browse the shop</a></p>");
        reply_free(&rep);
        cgi_page_end();
        return 0;
    }
    long long total = 0;
    long long soonest = 1 << 30;
    printf("<table><thead><tr><th>Product</th><th class=\"r\">Price</th><th class=\"r\">Qty</th><th class=\"r\">Subtotal</th><th></th></tr></thead><tbody>");
    for (int i = 0; i < rep.nrows; i++) {
        const char *r = rep.rows[i];
        total += fldi(r, "line_cents");
        if (fldi(r, "expires_in_s") < soonest)
            soonest = fldi(r, "expires_in_s");
        printf("<tr><td>");
        h(fld(r, "name"));
        printf("</td><td class=\"r\">");
        money(fldi(r, "unit_cents"));
        printf("</td><td class=\"r\">%lld</td><td class=\"r\">", fldi(r, "qty"));
        money(fldi(r, "line_cents"));
        printf("</td><td class=\"r\"><form method=\"post\" class=\"inline\"><input type=\"hidden\" name=\"action\" value=\"remove\">"
               "<input type=\"hidden\" name=\"product_id\" value=\"%lld\"><button class=\"btn small ghost\">Remove</button></form></td></tr>",
               fldi(r, "product_id"));
    }
    printf("</tbody><tfoot><tr><td colspan=\"3\" class=\"r\"><b>Total</b></td><td class=\"r\"><b>");
    money(total);
    printf("</b></td><td></td></tr></tfoot></table>");
    printf("<p class=\"muted\">These items are reserved for you for about %lld more minute(s), then released back to the shop.</p>",
           soonest / 60 + 1);
    char idem[40];
    rand_hex(idem, 12);
    printf("<form method=\"post\" action=\"/cgi-bin/checkout.cgi\"><input type=\"hidden\" name=\"idem\" value=\"%s\">"
           "<button class=\"btn big\">Place order and pay</button></form>", idem);
    reply_free(&rep);
    cgi_page_end();
    return 0;
}
