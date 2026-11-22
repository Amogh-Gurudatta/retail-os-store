/*
 * storectl: command-line client for the store daemon.
 *   storectl [-s unix_socket | -H host -p port] [-u user -P pass] [-t token] OP [key=value ...]
 * With -u it logs in first (same connection) and then runs OP with that session.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "common/client.h"
#include "common/util.h"

static void print_row(const char *row)
{
    char *copy = strdup(row);
    char *save = NULL;
    for (char *tok = strtok_r(copy, " ", &save); tok; tok = strtok_r(NULL, " ", &save)) {
        char *eq = strchr(tok, '=');
        if (eq) {
            pct_decode(eq + 1);
            *eq = '\0';
            printf("%s=%s  ", tok, eq + 1);
        }
    }
    printf("\n");
    free(copy);
}

int main(int argc, char **argv)
{
    const char *sock = "run/stored.sock", *host = NULL, *user = NULL, *pass = NULL, *token = NULL;
    int port = 9090, i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "-s") && i + 1 < argc) sock = argv[++i];
        else if (!strcmp(argv[i], "-H") && i + 1 < argc) host = argv[++i];
        else if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-u") && i + 1 < argc) user = argv[++i];
        else if (!strcmp(argv[i], "-P") && i + 1 < argc) pass = argv[++i];
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) token = argv[++i];
        else break;
    }
    if (i >= argc) {
        fprintf(stderr, "usage: %s [-s sock | -H host -p port] [-u user -P pass] [-t token] OP [k=v ...]\n", argv[0]);
        return 2;
    }
    int fd = host ? client_connect_tcp(host, port) : client_connect_unix(sock);
    if (fd < 0) {
        perror("connect");
        return 1;
    }

    char tok[40] = "";
    reply_t rep;
    if (user) {
        if (client_call(fd, &rep, "LOGIN", "username", user, "password", pass ? pass : "", NULL) != 0 || !rep.ok) {
            fprintf(stderr, "ERR %d %s (login)\n", rep.code, rep.msg);
            return 1;
        }
        row_get(rep.rows[0], "token", tok, sizeof tok);
        token = tok;
        reply_free(&rep);
    }

    const char *keys[REQ_MAX_ARGS], *vals[REQ_MAX_ARGS];
    int n = 0;
    const char *op = argv[i++];
    if (token) {
        keys[n] = "token";
        vals[n++] = token;
    }
    for (; i < argc && n < REQ_MAX_ARGS; i++) {
        char *eq = strchr(argv[i], '=');
        if (!eq) {
            fprintf(stderr, "argument '%s' is not key=value\n", argv[i]);
            return 2;
        }
        *eq = '\0';
        keys[n] = argv[i];
        vals[n++] = eq + 1;
    }
    if (client_call_arr(fd, &rep, op, n, keys, vals) != 0) {
        fprintf(stderr, "transport error\n");
        return 1;
    }
    if (!rep.ok) {
        fprintf(stderr, "ERR %d %s\n", rep.code, rep.msg);
        return 1;
    }
    if (rep.nrows == 0)
        printf("OK\n");
    for (int r = 0; r < rep.nrows; r++)
        print_row(rep.rows[r]);
    reply_free(&rep);
    close(fd);
    return 0;
}
