/* catalog.cgi: browse, search and view products. */
#include <stdio.h>
#include <string.h>

#include "cgi/cgi.h"

static void stock_badge(long long avail)
{
    if (avail <= 0)
        printf("<span class=\"badge out\">Out of stock</span>");
    else if (avail <= 5)
        printf("<span class=\"badge low\">Only %lld left</span>", avail);
    else
        printf("<span class=\"badge in\">In stock</span>");
}

static void add_form(long long id, long long avail)
{
    if (cgi_role == ROLE_CUSTOMER) {
        if (avail <= 0)
            return;
        printf("<form method=\"post\" action=\"/cgi-bin/cart.cgi\" class=\"buy\">"
               "<input type=\"hidden\" name=\"action\" value=\"add\"><input type=\"hidden\" name=\"product_id\" value=\"%lld\">"
               "<input class=\"qty\" name=\"qty\" type=\"number\" min=\"1\" max=\"%lld\" value=\"1\">"
               "<button class=\"btn\">Add to cart</button></form>", id, avail < 100 ? avail : 100);
    } else if (cgi_role == ROLE_GUEST) {
        printf("<a class=\"btn ghost\" href=\"/cgi-bin/login.cgi\">Log in to buy</a>");
    }
}

static void detail(const char *id)
{
    reply_t rep = { 0 };
    if (cgi_call(&rep, "GET_PRODUCT", "id", id, NULL) != 0 || !rep.ok) {
        printf("<div class=\"banner err\">%s</div>", "Product not found.");
        if (rep.buf)
            reply_free(&rep);
        return;
    }
    const char *r = rep.rows[0];
    long long avail = fldi(r, "available");
    printf("<div class=\"card detail\"><div class=\"cat\">");
    h(fld(r, "category"));
    printf("</div><h2>");
    h(fld(r, "name"));
    printf("</h2><p>");
    h(fld(r, "description"));
    printf("</p><p class=\"price big\">");
    money(fldi(r, "price_cents"));
    printf("</p><p>");
    stock_badge(avail);
    printf(" <span class=\"muted\">SKU ");
    h(fld(r, "sku"));
    printf("</span></p>");
    add_form(fldi(r, "id"), avail);
    printf("</div><p><a href=\"/cgi-bin/catalog.cgi\">&larr; All products</a></p>");
    reply_free(&rep);
}

int main(void)
{
    cgi_init();
    const char *id = cgi_get("id");
    cgi_page(id ? "Product" : "Shop");
    if (id) {
        detail(id);
        cgi_page_end();
        return 0;
    }
    const char *q = cgi_getd("q", ""), *cat = cgi_getd("category", "");
    printf("<form class=\"filters\" method=\"get\"><input name=\"q\" placeholder=\"Search products\" value=\"");
    h(q);
    printf("\"><select name=\"category\"><option value=\"\">All categories</option>");
    const char *cats[] = { "electronics", "home", "books", "stationery" };
    for (int i = 0; i < 4; i++) {
        printf("<option value=\"%s\"%s>%s</option>", cats[i], strcmp(cat, cats[i]) == 0 ? " selected" : "", cats[i]);
    }
    printf("</select><button class=\"btn\">Search</button></form>");

    reply_t rep = { 0 };
    if (cgi_call(&rep, "LIST_PRODUCTS", "q", q, "category", cat, NULL) != 0 || !rep.ok) {
        cgi_page_end();
        return 0;
    }
    if (rep.nrows == 0)
        printf("<p class=\"muted\">No products match your search.</p>");
    printf("<div class=\"grid products\">");
    for (int i = 0; i < rep.nrows; i++) {
        const char *r = rep.rows[i];
        long long avail = fldi(r, "available");
        printf("<div class=\"card product\"><div class=\"cat\">");
        h(fld(r, "category"));
        printf("</div><h3><a href=\"/cgi-bin/catalog.cgi?id=%lld\">", fldi(r, "id"));
        h(fld(r, "name"));
        printf("</a></h3><p class=\"price\">");
        money(fldi(r, "price_cents"));
        printf("</p><p>");
        stock_badge(avail);
        printf("</p>");
        add_form(fldi(r, "id"), avail);
        printf("</div>");
    }
    printf("</div>");
    reply_free(&rep);
    cgi_page_end();
    return 0;
}
