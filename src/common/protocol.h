#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h>

/*
 * Wire format: every message is a frame = 4-byte big-endian length + payload.
 *   request : "OP key=value key=value ..."   (values percent-encoded)
 *   response: "OK\n" or "ERR <code> <message>\n", then zero or more row lines
 *             "key=value key=value ...\n" (values percent-encoded)
 */

#define PROTO_MAX_FRAME (1 << 20)
#define REQ_MAX_ARGS 24

int frame_send(int fd, const char *data, size_t len);
/* *out is malloc'd and NUL terminated. 0 = ok, 1 = clean EOF, -1 = error */
int frame_recv(int fd, char **out, size_t *len);

typedef struct {
    char *buf;                 /* owned; arguments point into it */
    char op[40];
    int n;
    char *key[REQ_MAX_ARGS];
    char *val[REQ_MAX_ARGS];
} request_t;

int req_parse(request_t *r, char *payload);          /* takes ownership of payload */
void req_free(request_t *r);
const char *req_str(const request_t *r, const char *key);
const char *req_strd(const request_t *r, const char *key, const char *def);
long long req_int(const request_t *r, const char *key, long long def);

typedef struct {
    char *buf;
    size_t len, cap;
} resp_t;

void resp_init(resp_t *r);
void resp_free(resp_t *r);
void resp_ok(resp_t *r);
void resp_err(resp_t *r, int code, const char *msg);
void resp_row_begin(resp_t *r);
void resp_add_str(resp_t *r, const char *key, const char *val);
void resp_add_int(resp_t *r, const char *key, long long val);
void resp_row_end(resp_t *r);

/* client side view of a response */
typedef struct {
    char *buf;
    int ok, code;
    char msg[160];
    int nrows;
    char **rows;
} reply_t;

int reply_parse(reply_t *rep, char *payload);        /* takes ownership of payload */
void reply_free(reply_t *rep);
/* copy the decoded value of key out of one row line; NULL if absent */
const char *row_get(const char *row, const char *key, char *out, size_t cap);
long long row_int(const char *row, const char *key, long long def);

#endif
