#ifndef DB_H
#define DB_H

#include <mysql.h>

typedef struct {
    MYSQL *my;
} db_t;

int db_open(db_t *db);
void db_close(db_t *db);

/*
 * printf-style SQL builder. Supported conversions:
 *   %d int   %lld long long   %q quoted+escaped string   %s raw text (trusted only)
 */
long long db_exec(db_t *db, const char *fmt, ...);   /* affected rows, -1 on error */
MYSQL_RES *db_query(db_t *db, const char *fmt, ...); /* NULL on error */

int db_begin(db_t *db);
int db_commit(db_t *db);
void db_rollback(db_t *db);
long long db_insert_id(db_t *db);
int db_errno(db_t *db);
int db_retryable(db_t *db);    /* deadlock / lock wait timeout */
int db_dup_key(db_t *db);

#endif
