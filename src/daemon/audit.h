#ifndef AUDIT_H
#define AUDIT_H

#include "common/protocol.h"

/* Append-only audit trail shared by every process, serialised with flock(2). */
int audit_open(const char *path);
void audit_close(void);
void audit_log(const char *actor, const char *event, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
/* the last n lines as rows (line=...) */
void audit_tail(int n, resp_t *resp);

#endif
