#include "daemon/db.h"

#include <errno.h>
#include <mysqld_error.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/log.h"
#include "daemon/config.h"

int db_open(db_t *db)
{
    db->my = mysql_init(NULL);
    if (!db->my)
        return -1;
    bool reconnect = 1;
    mysql_options(db->my, MYSQL_OPT_RECONNECT, &reconnect);
    mysql_options(db->my, MYSQL_SET_CHARSET_NAME, "utf8mb4");
    if (!mysql_real_connect(db->my, NULL, g_cfg.db_user, g_cfg.db_pass, g_cfg.db_name, 0,
                            g_cfg.db_socket, 0)) {
        LOGE("db connect failed: %s", mysql_error(db->my));
        mysql_close(db->my);
        db->my = NULL;
        return -1;
    }
    mysql_query(db->my, "SET SESSION TRANSACTION ISOLATION LEVEL READ COMMITTED");
    return 0;
}

void db_close(db_t *db)
{
    if (db->my)
        mysql_close(db->my);
    db->my = NULL;
}

struct sbuf {
    char *p;
    size_t len, cap;
};

static void sb_add(struct sbuf *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap < b->len + n + 1)
            cap *= 2;
        b->p = realloc(b->p, cap);
        if (!b->p)
            abort();
        b->cap = cap;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
}

static char *build_sql(MYSQL *my, const char *fmt, va_list ap, size_t *outlen)
{
    struct sbuf b = { 0 };
    sb_add(&b, "", 0);
    for (const char *f = fmt; *f; f++) {
        if (*f != '%') {
            sb_add(&b, f, 1);
            continue;
        }
        f++;
        char tmp[40];
        if (*f == 'd') {
            sb_add(&b, tmp, (size_t)snprintf(tmp, sizeof tmp, "%d", va_arg(ap, int)));
        } else if (f[0] == 'l' && f[1] == 'l' && f[2] == 'd') {
            f += 2;
            sb_add(&b, tmp, (size_t)snprintf(tmp, sizeof tmp, "%lld", va_arg(ap, long long)));
        } else if (*f == 's') {
            const char *s = va_arg(ap, const char *);
            sb_add(&b, s, strlen(s));
        } else if (*f == 'q') {
            const char *s = va_arg(ap, const char *);
            size_t n = strlen(s);
            char *esc = malloc(n * 2 + 3);
            if (!esc)
                abort();
            esc[0] = '\'';
            unsigned long m = mysql_real_escape_string(my, esc + 1, s, (unsigned long)n);
            esc[m + 1] = '\'';
            sb_add(&b, esc, m + 2);
            free(esc);
        } else if (*f == '%') {
            sb_add(&b, "%", 1);
        }
    }
    if (outlen)
        *outlen = b.len;
    return b.p;
}

static int run(db_t *db, const char *fmt, va_list ap)
{
    size_t n;
    char *sql = build_sql(db->my, fmt, ap, &n);
    int rc = mysql_real_query(db->my, sql, (unsigned long)n);
    if (rc != 0 && !db_retryable(db) && mysql_errno(db->my) != ER_DUP_ENTRY)
        LOGE("sql failed (%d): %s | %.200s", mysql_errno(db->my), mysql_error(db->my), sql);
    free(sql);
    return rc;
}

long long db_exec(db_t *db, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int rc = run(db, fmt, ap);
    va_end(ap);
    if (rc != 0)
        return -1;
    return (long long)mysql_affected_rows(db->my);
}

MYSQL_RES *db_query(db_t *db, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int rc = run(db, fmt, ap);
    va_end(ap);
    if (rc != 0)
        return NULL;
    MYSQL_RES *res = mysql_store_result(db->my);
    return res;
}

int db_begin(db_t *db)
{
    return mysql_query(db->my, "START TRANSACTION") == 0 ? 0 : -1;
}

int db_commit(db_t *db)
{
    return mysql_query(db->my, "COMMIT") == 0 ? 0 : -1;
}

void db_rollback(db_t *db)
{
    mysql_query(db->my, "ROLLBACK");
}

long long db_insert_id(db_t *db)
{
    return (long long)mysql_insert_id(db->my);
}

int db_errno(db_t *db)
{
    return (int)mysql_errno(db->my);
}

int db_retryable(db_t *db)
{
    unsigned e = mysql_errno(db->my);
    return e == ER_LOCK_DEADLOCK || e == ER_LOCK_WAIT_TIMEOUT;
}

int db_dup_key(db_t *db)
{
    return mysql_errno(db->my) == ER_DUP_ENTRY;
}
