#include "common/protocol.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/util.h"

int frame_send(int fd, const char *data, size_t len)
{
    if (len > PROTO_MAX_FRAME) {
        errno = EMSGSIZE;
        return -1;
    }
    uint32_t be = htonl((uint32_t)len);
    char *tmp = malloc(4 + len);
    if (!tmp)
        return -1;
    memcpy(tmp, &be, 4);
    memcpy(tmp + 4, data, len);
    int rc = write_full(fd, tmp, 4 + len);   /* one buffer -> one write for small frames */
    free(tmp);
    return rc;
}

int frame_recv(int fd, char **out, size_t *len)
{
    uint32_t be;
    int rc = read_full(fd, &be, 4);
    if (rc != 0)
        return rc;
    size_t n = ntohl(be);
    if (n > PROTO_MAX_FRAME) {
        errno = EMSGSIZE;
        return -1;
    }
    char *buf = malloc(n + 1);
    if (!buf)
        return -1;
    if (n > 0 && read_full(fd, buf, n) != 0) {
        free(buf);
        if (errno == 0)
            errno = ECONNRESET;
        return -1;
    }
    buf[n] = '\0';
    *out = buf;
    if (len)
        *len = n;
    return 0;
}

int req_parse(request_t *r, char *payload)
{
    memset(r, 0, sizeof *r);
    r->buf = payload;
    char *save = NULL;
    char *tok = strtok_r(payload, " \t\r\n", &save);
    if (!tok || strlen(tok) >= sizeof r->op)
        return -1;
    str_copy(r->op, sizeof r->op, tok);
    while ((tok = strtok_r(NULL, " \t\r\n", &save)) != NULL) {
        char *eq = strchr(tok, '=');
        if (!eq || r->n >= REQ_MAX_ARGS)
            return -1;
        *eq = '\0';
        pct_decode(eq + 1);
        r->key[r->n] = tok;
        r->val[r->n] = eq + 1;
        r->n++;
    }
    return 0;
}

void req_free(request_t *r)
{
    free(r->buf);
    r->buf = NULL;
}

const char *req_str(const request_t *r, const char *key)
{
    for (int i = 0; i < r->n; i++)
        if (strcmp(r->key[i], key) == 0)
            return r->val[i];
    return NULL;
}

const char *req_strd(const request_t *r, const char *key, const char *def)
{
    const char *v = req_str(r, key);
    return v ? v : def;
}

long long req_int(const request_t *r, const char *key, long long def)
{
    const char *v = req_str(r, key);
    if (!v || !*v)
        return def;
    char *end;
    errno = 0;
    long long x = strtoll(v, &end, 10);
    if (errno || *end)
        return def;
    return x;
}

/* ---- response builder ---- */

static void resp_reserve(resp_t *r, size_t extra)
{
    if (r->len + extra + 1 <= r->cap)
        return;
    size_t cap = r->cap ? r->cap : 1024;
    while (cap < r->len + extra + 1)
        cap *= 2;
    char *nb = realloc(r->buf, cap);
    if (!nb)
        abort();
    r->buf = nb;
    r->cap = cap;
}

static void resp_puts(resp_t *r, const char *s)
{
    size_t n = strlen(s);
    resp_reserve(r, n);
    memcpy(r->buf + r->len, s, n + 1);
    r->len += n;
}

void resp_init(resp_t *r)
{
    memset(r, 0, sizeof *r);
    resp_reserve(r, 0);
    r->buf[0] = '\0';
}

void resp_free(resp_t *r)
{
    free(r->buf);
    memset(r, 0, sizeof *r);
}

void resp_ok(resp_t *r)
{
    r->len = 0;
    resp_puts(r, "OK\n");
}

void resp_err(resp_t *r, int code, const char *msg)
{
    char head[32];
    r->len = 0;
    snprintf(head, sizeof head, "ERR %d ", code);
    resp_puts(r, head);
    /* keep the message single-line */
    for (const char *p = msg; *p; p++) {
        char c[2] = { (*p == '\n' || *p == '\r') ? ' ' : *p, 0 };
        resp_puts(r, c);
    }
    resp_puts(r, "\n");
}

void resp_row_begin(resp_t *r) { (void)r; }

void resp_add_str(resp_t *r, const char *key, const char *val)
{
    size_t vl = strlen(val);
    char *enc = malloc(vl * 3 + 8);
    if (!enc)
        abort();
    pct_encode(val, enc, vl * 3 + 8);
    if (r->len && r->buf[r->len - 1] != '\n')
        resp_puts(r, " ");
    resp_puts(r, key);
    resp_puts(r, "=");
    resp_puts(r, enc);
    free(enc);
}

void resp_add_int(resp_t *r, const char *key, long long val)
{
    char tmp[32];
    snprintf(tmp, sizeof tmp, "%lld", val);
    resp_add_str(r, key, tmp);
}

void resp_row_end(resp_t *r)
{
    resp_puts(r, "\n");
}

/* ---- client side ---- */

int reply_parse(reply_t *rep, char *payload)
{
    memset(rep, 0, sizeof *rep);
    rep->buf = payload;
    char *nl = strchr(payload, '\n');
    char *first = payload;
    char *rest = NULL;
    if (nl) {
        *nl = '\0';
        rest = nl + 1;
    }
    if (strncmp(first, "OK", 2) == 0) {
        rep->ok = 1;
    } else if (strncmp(first, "ERR ", 4) == 0) {
        rep->code = atoi(first + 4);
        const char *m = strchr(first + 4, ' ');
        str_copy(rep->msg, sizeof rep->msg, m ? m + 1 : "");
    } else {
        return -1;
    }
    int cap = 0;
    while (rest && *rest) {
        char *end = strchr(rest, '\n');
        if (end)
            *end = '\0';
        if (rep->nrows == cap) {
            cap = cap ? cap * 2 : 16;
            rep->rows = realloc(rep->rows, (size_t)cap * sizeof(char *));
            if (!rep->rows)
                abort();
        }
        rep->rows[rep->nrows++] = rest;
        rest = end ? end + 1 : NULL;
    }
    return 0;
}

void reply_free(reply_t *rep)
{
    free(rep->buf);
    free(rep->rows);
    memset(rep, 0, sizeof *rep);
}

const char *row_get(const char *row, const char *key, char *out, size_t cap)
{
    size_t kl = strlen(key);
    const char *p = row;
    while (*p) {
        if (strncmp(p, key, kl) == 0 && p[kl] == '=') {
            const char *v = p + kl + 1;
            size_t n = strcspn(v, " ");
            char *tmp = malloc(n + 1);
            if (!tmp)
                return NULL;
            memcpy(tmp, v, n);
            tmp[n] = '\0';
            pct_decode(tmp);
            str_copy(out, cap, tmp);
            free(tmp);
            return out;
        }
        p += strcspn(p, " ");
        while (*p == ' ')
            p++;
    }
    return NULL;
}

long long row_int(const char *row, const char *key, long long def)
{
    char tmp[48];
    if (!row_get(row, key, tmp, sizeof tmp))
        return def;
    return strtoll(tmp, NULL, 10);
}
