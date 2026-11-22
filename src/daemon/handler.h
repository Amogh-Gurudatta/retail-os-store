#ifndef HANDLER_H
#define HANDLER_H

#include "common/protocol.h"
#include "daemon/db.h"

typedef struct {
    db_t db;
} wctx_t;

/* Authenticates the session, enforces the RBAC table, dispatches the operation. */
void handle_request(wctx_t *ctx, request_t *req, resp_t *resp);

/* Apply a live tunable to shared memory. 0 ok, -1 unknown name, -2 bad value. */
int tun_set(const char *name, int value);

#endif
