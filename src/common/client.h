#ifndef CLIENT_H
#define CLIENT_H

#include "common/protocol.h"

int client_connect_unix(const char *path);
int client_connect_tcp(const char *host, int port);

/*
 * Send "OP k v k v ..." (NULL terminated pairs) and read the reply.
 * Returns 0 if a reply arrived (inspect rep->ok), -1 on a transport failure.
 */
int client_call(int fd, reply_t *rep, const char *op, ...);
/* same, with the pairs supplied as arrays */
int client_call_arr(int fd, reply_t *rep, const char *op, int n, const char **keys, const char **vals);

#endif
