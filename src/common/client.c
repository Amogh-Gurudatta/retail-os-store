#include "common/client.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "common/util.h"

static void set_timeouts(int fd, int secs)
{
    struct timeval tv = { secs, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

int client_connect_unix(const char *path)
{
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    str_copy(sa.sun_path, sizeof sa.sun_path, path);
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
        close(fd);
        return -1;
    }
    set_timeouts(fd, 20);
    return fd;
}

int client_connect_tcp(const char *host, int port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    if (inet_pton(AF_INET, host, &sa.sin_addr) != 1 || connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
        close(fd);
        return -1;
    }
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    set_timeouts(fd, 30);
    return fd;
}

int client_call(int fd, reply_t *rep, const char *op, ...)
{
    char req[8192];
    size_t n = (size_t)snprintf(req, sizeof req, "%s", op);
    va_list ap;
    va_start(ap, op);
    const char *k;
    while ((k = va_arg(ap, const char *)) != NULL) {
        const char *v = va_arg(ap, const char *);
        if (!v)
            v = "";
        if (n + strlen(k) + strlen(v) * 3 + 8 >= sizeof req)
            break;
        n += (size_t)snprintf(req + n, sizeof req - n, " %s=", k);
        n += pct_encode(v, req + n, sizeof req - n);
    }
    va_end(ap);

    if (frame_send(fd, req, n) != 0)
        return -1;
    char *payload;
    if (frame_recv(fd, &payload, NULL) != 0)
        return -1;
    if (reply_parse(rep, payload) != 0) {
        free(payload);
        return -1;
    }
    return 0;
}
