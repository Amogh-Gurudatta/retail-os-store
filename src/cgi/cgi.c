#include "cgi/cgi.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common/client.h"
#include "common/util.h"

#define MAX_FIELDS 48

static char *g_keys[MAX_FIELDS], *g_vals[MAX_FIELDS];
static int g_nfields;
static int g_post;
static char g_sid[64];
static int g_fd = -1;

const char *cgi_head_extra = "";
role_t cgi_role = ROLE_GUEST;
char cgi_user[40] = "";

static void add_fields(char *s)
{
    char *save = NULL;
    for (char *tok = strtok_r(s, "&", &save); tok && g_nfields < MAX_FIELDS; tok = strtok_r(NULL, "&", &save)) {
        char *eq = strchr(tok, '=');
        if (!eq)
            continue;
        *eq = '\0';
        pct_decode(tok);
        pct_decode(eq + 1);
        g_keys[g_nfields] = tok;
        g_vals[g_nfields++] = eq + 1;
    }
}

void cgi_init(void)
{
    const char *qs = getenv("QUERY_STRING");
    if (qs && *qs)
        add_fields(strdup(qs));
    const char *m = getenv("REQUEST_METHOD");
    g_post = m && strcmp(m, "POST") == 0;
    if (g_post) {
        const char *cl = getenv("CONTENT_LENGTH");
        long n = cl ? atol(cl) : 0;
        if (n > 0 && n < 65536) {
            char *body = malloc((size_t)n + 1);
            long got = 0;
            while (body && got < n) {
                ssize_t r = read(STDIN_FILENO, body + got, (size_t)(n - got));
                if (r <= 0)
                    break;
                got += r;
            }
            if (body) {
                body[got] = '\0';
                add_fields(body);
            }
        }
    }
    const char *ck = getenv("HTTP_COOKIE");
    if (ck) {
        const char *p = strstr(ck, "sid=");
        if (p && (p == ck || p[-1] == ' ' || p[-1] == ';')) {
            p += 4;
            size_t n = strspn(p, "0123456789abcdef");
            if (n == 32) {
                memcpy(g_sid, p, 32);
                g_sid[32] = '\0';
            }
        }
    }
}

const char *cgi_get(const char *name)
{
    for (int i = 0; i < g_nfields; i++)
        if (strcmp(g_keys[i], name) == 0)
            return g_vals[i];
    return NULL;
}

const char *cgi_getd(const char *name, const char *def)
{
    const char *v = cgi_get(name);
    return v ? v : def;
}

int cgi_is_post(void) { return g_post; }
const char *cgi_sid(void) { return g_sid[0] ? g_sid : NULL; }

int cgi_call(reply_t *rep, const char *op, ...)
{
    if (g_fd < 0) {
        const char *sock = getenv("STORE_SOCK");
        g_fd = client_connect_unix(sock ? sock : "run/stored.sock");
        if (g_fd < 0)
            return -1;
    }
    const char *keys[REQ_MAX_ARGS], *vals[REQ_MAX_ARGS];
    int n = 0;
    if (g_sid[0]) {
        keys[n] = "token";
        vals[n++] = g_sid;
    }
    va_list ap;
    va_start(ap, op);
    const char *k;
    while (n < REQ_MAX_ARGS && (k = va_arg(ap, const char *)) != NULL) {
        const char *v = va_arg(ap, const char *);
        keys[n] = k;
        vals[n++] = v ? v : "";
    }
    va_end(ap);
    return client_call_arr(g_fd, rep, op, n, keys, vals);
}

/* ---- output helpers ---- */

void h(const char *s)
{
    for (; *s; s++) {
        switch (*s) {
        case '<': fputs("&lt;", stdout); break;
        case '>': fputs("&gt;", stdout); break;
        case '&': fputs("&amp;", stdout); break;
        case '"': fputs("&quot;", stdout); break;
        case '\'': fputs("&#39;", stdout); break;
        default: fputc(*s, stdout);
        }
    }
}

void hf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

void money(long long cents)
{
    printf("&#8377;%lld.%02lld", cents / 100, cents % 100);
}

const char *fld(const char *row, const char *key)
{
    static char ring[16][1024];
    static int next;
    char *b = ring[next++ & 15];
    if (!row_get(row, key, b, 1024))
        b[0] = '\0';
    return b;
}

long long fldi(const char *row, const char *key)
{
    return row_int(row, key, 0);
}

void url_encode(const char *in, char *out, size_t cap)
{
    pct_encode(in, out, cap);
}

void banner_from_query(void)
{
    const char *m = cgi_get("msg"), *e = cgi_get("err");
    if (m && *m) {
        fputs("<div class=\"banner ok\">", stdout);
        h(m);
        fputs("</div>", stdout);
    }
    if (e && *e) {
        fputs("<div class=\"banner err\">", stdout);
        h(e);
        fputs("</div>", stdout);
    }
}

void cgi_redirect(const char *location, const char *set_cookie)
{
    printf("Status: 303 See Other\r\nLocation: %s\r\n", location);
    if (set_cookie)
        printf("Set-Cookie: %s\r\n", set_cookie);
    printf("\r\n");
}

void cgi_plain_start(const char *content_type, const char *filename)
{
    printf("Content-Type: %s\r\n", content_type);
    if (filename)
        printf("Content-Disposition: attachment; filename=\"%s\"\r\n", filename);
    printf("\r\n");
}

void cgi_page(const char *title)
{
    reply_t rep = { 0 };
    int up = cgi_call(&rep, "WHOAMI", NULL) == 0;
    if (up && rep.ok && rep.nrows) {
        cgi_role = role_from_name(fld(rep.rows[0], "role"));
        str_copy(cgi_user, sizeof cgi_user, fld(rep.rows[0], "username"));
    }
    if (up)
        reply_free(&rep);
    else
        printf("Status: 503 Service Unavailable\r\n");
    printf("Content-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n\r\n");
    printf("<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>");
    h(title);
    printf(" · Retail Store</title><link rel=\"stylesheet\" href=\"/style.css\">%s</head><body>"
           "<header><div class=\"bar\"><a class=\"brand\" href=\"/cgi-bin/catalog.cgi\">Retail<span>Store</span></a><nav>"
           "<a href=\"/cgi-bin/catalog.cgi\">Shop</a>", cgi_head_extra);
    if (cgi_role == ROLE_CUSTOMER)
        printf("<a href=\"/cgi-bin/cart.cgi\">Cart</a><a href=\"/cgi-bin/checkout.cgi\">My orders</a>");
    if (cgi_role >= ROLE_STAFF)
        printf("<a href=\"/cgi-bin/admin.cgi\">Manage</a><a href=\"/cgi-bin/reports.cgi\">Reports</a>");
    printf("</nav><div class=\"who\">");
    if (cgi_role == ROLE_GUEST) {
        printf("<a class=\"btn small\" href=\"/cgi-bin/login.cgi\">Log in</a>");
    } else {
        printf("<span class=\"role %s\">%s</span> ", role_name(cgi_role), role_name(cgi_role));
        h(cgi_user);
        printf("<form method=\"post\" action=\"/cgi-bin/login.cgi\" class=\"inline\">"
               "<input type=\"hidden\" name=\"action\" value=\"logout\"><button class=\"btn small ghost\">Log out</button></form>");
    }
    printf("</div></div></header><main><h1>");
    h(title);
    printf("</h1>");
    if (!up)
        printf("<div class=\"banner err\">The store backend is not reachable. Please try again shortly.</div>");
    banner_from_query();
}

void cgi_page_end(void)
{
    printf("</main><footer>Online Retail Store Management System &middot; C &middot; Linux &middot; MariaDB &middot; Apache</footer></body></html>");
}

void cgi_error_page(int status, const char *msg)
{
    printf("Status: %d\r\n", status);
    cgi_page("Something went wrong");
    printf("<div class=\"banner err\">");
    h(msg);
    printf("</div>");
    cgi_page_end();
}
