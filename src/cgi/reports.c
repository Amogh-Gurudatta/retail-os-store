/* reports.cgi: sales and stock reports, CSV export and download (staff and admins). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cgi/cgi.h"
#include "common/util.h"

static void download(const char *name)
{
    reply_t rep = { 0 };
    if (cgi_call(&rep, "REPORT_FETCH", "name", name, NULL) != 0 || !rep.ok) {
        cgi_error_page(404, rep.buf ? rep.msg : "Report not available.");
        if (rep.buf)
            reply_free(&rep);
        return;
    }
    cgi_plain_start("text/csv; charset=utf-8", name);
    for (int i = 0; i < rep.nrows; i++)
        printf("%s\n", fld(rep.rows[i], "line"));
    reply_free(&rep);
}

int main(void)
{
    cgi_init();
    if (cgi_is_post()) {
        reply_t rep = { 0 };
        char loc[400];
        if (cgi_call(&rep, "REPORT_EXPORT", "kind", cgi_getd("kind", ""), NULL) == 0 && rep.ok)
            snprintf(loc, sizeof loc, "/cgi-bin/reports.cgi?msg=Exported+%s", fld(rep.rows[0], "name"));
        else
            snprintf(loc, sizeof loc, "/cgi-bin/reports.cgi?err=Export+failed");
        if (rep.buf)
            reply_free(&rep);
        cgi_redirect(loc, NULL);
        return 0;
    }
    if (cgi_get("download")) {
        download(cgi_get("download"));
        return 0;
    }

    int days = atoi(cgi_getd("days", "30"));
    char dbuf[16];
    snprintf(dbuf, sizeof dbuf, "%d", days > 0 ? days : 30);
    cgi_page("Reports");
    reply_t rep = { 0 };
    if (cgi_call(&rep, "REPORT_SALES", "days", dbuf, NULL) != 0 || !rep.ok) {
        printf("<div class=\"banner err\">Reports are available to staff and administrators.</div>");
        cgi_page_end();
        return 0;
    }
    printf("<form class=\"filters\" method=\"get\"><label>Period (days) <input class=\"qty\" name=\"days\" type=\"number\" min=\"1\" value=\"%s\"></label>"
           "<button class=\"btn\">Update</button></form>", dbuf);

    const char *summary = NULL;
    for (int i = 0; i < rep.nrows; i++)
        if (!strcmp(fld(rep.rows[i], "kind"), "summary"))
            summary = rep.rows[i];
    if (summary) {
        printf("<div class=\"stats\"><div class=\"stat\"><b>%lld</b><span>orders</span></div>"
               "<div class=\"stat\"><b>", fldi(summary, "orders"));
        money(fldi(summary, "revenue_cents"));
        printf("</b><span>revenue</span></div><div class=\"stat\"><b>%lld</b><span>units sold</span></div>"
               "<div class=\"stat\"><b>", fldi(summary, "units"));
        money(fldi(summary, "avg_order_cents"));
        printf("</b><span>average order</span></div></div>");
    }

    printf("<h2>Revenue by product</h2><table><thead><tr><th>SKU</th><th>Product</th><th class=\"r\">Units</th><th class=\"r\">Revenue</th></tr></thead><tbody>");
    for (int i = 0; i < rep.nrows; i++) {
        const char *r = rep.rows[i];
        if (strcmp(fld(r, "kind"), "product"))
            continue;
        printf("<tr><td>");
        h(fld(r, "sku"));
        printf("</td><td>");
        h(fld(r, "name"));
        printf("</td><td class=\"r\">%lld</td><td class=\"r\">", fldi(r, "units"));
        money(fldi(r, "revenue_cents"));
        printf("</td></tr>");
    }
    printf("</tbody></table><div class=\"grid two\"><div><h2>Orders by status</h2><table><tbody>");
    for (int i = 0; i < rep.nrows; i++)
        if (!strcmp(fld(rep.rows[i], "kind"), "status"))
            printf("<tr><td><span class=\"pill %s\">%s</span></td><td class=\"r\">%lld</td></tr>", fld(rep.rows[i], "status"),
                   fld(rep.rows[i], "status"), fldi(rep.rows[i], "count"));
    printf("</tbody></table></div><div><h2>Low stock</h2><table><tbody>");
    int low = 0;
    for (int i = 0; i < rep.nrows; i++) {
        const char *r = rep.rows[i];
        if (strcmp(fld(r, "kind"), "lowstock"))
            continue;
        low++;
        printf("<tr><td>");
        h(fld(r, "name"));
        printf("</td><td class=\"r\">%lld left</td></tr>", fldi(r, "available"));
    }
    if (!low)
        printf("<tr><td class=\"muted\">Nothing is running low.</td></tr>");
    printf("</tbody></table></div></div>");
    reply_free(&rep);

    printf("<h2>Export (CSV)</h2><div class=\"actions\">");
    const char *kinds[] = { "sales", "orders", "inventory" };
    for (int i = 0; i < 3; i++)
        printf("<form method=\"post\" class=\"inline\"><input type=\"hidden\" name=\"kind\" value=\"%s\"><button class=\"btn ghost\">Export %s</button></form>",
               kinds[i], kinds[i]);
    printf("</div>");
    if (cgi_call(&rep, "REPORT_LIST", NULL) == 0 && rep.ok && rep.nrows) {
        printf("<table><thead><tr><th>File</th><th class=\"r\">Size</th></tr></thead><tbody>");
        for (int i = 0; i < rep.nrows; i++) {
            const char *name = fld(rep.rows[i], "name");
            printf("<tr><td><a href=\"/cgi-bin/reports.cgi?download=%s\">", name);
            h(name);
            printf("</a></td><td class=\"r\">%lld B</td></tr>", fldi(rep.rows[i], "bytes"));
        }
        printf("</tbody></table>");
        reply_free(&rep);
    }
    cgi_page_end();
    return 0;
}
