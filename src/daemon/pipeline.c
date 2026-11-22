#include "daemon/pipeline.h"

#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <string.h>
#include <time.h>

#include "common/log.h"

#define Q_PAY "/retail_pay"
#define Q_FUL "/retail_ful"
#define MSG_SIZE 16

static mqd_t g_pay = (mqd_t)-1, g_ful = (mqd_t)-1;

static mqd_t open_q(const char *name, int create)
{
    struct mq_attr at = { .mq_flags = 0, .mq_maxmsg = 10, .mq_msgsize = MSG_SIZE };
    mqd_t q = create ? mq_open(name, O_CREAT | O_RDWR | O_CLOEXEC, 0600, &at)
                     : mq_open(name, O_RDWR | O_CLOEXEC);
    if (q == (mqd_t)-1)
        LOGE("mq_open %s: %s", name, strerror(errno));
    return q;
}

int pipe_open(int create)
{
    g_pay = open_q(Q_PAY, create);
    g_ful = open_q(Q_FUL, create);
    return (g_pay == (mqd_t)-1 || g_ful == (mqd_t)-1) ? -1 : 0;
}

void pipe_close(void)
{
    if (g_pay != (mqd_t)-1)
        mq_close(g_pay);
    if (g_ful != (mqd_t)-1)
        mq_close(g_ful);
    g_pay = g_ful = (mqd_t)-1;
}

void pipe_unlink(void)
{
    mq_unlink(Q_PAY);
    mq_unlink(Q_FUL);
}

static void deadline(struct timespec *ts, int ms)
{
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec++;
        ts->tv_nsec -= 1000000000L;
    }
}

static int send_msg(mqd_t q, long long id)
{
    char buf[MSG_SIZE] = { 0 };
    memcpy(buf, &id, sizeof id);
    struct timespec ts;
    deadline(&ts, 50);          /* bounded backpressure, then rely on the sweep */
    if (mq_timedsend(q, buf, MSG_SIZE, 0, &ts) < 0)
        return errno == ETIMEDOUT ? 1 : -1;
    return 0;
}

static int recv_msg(mqd_t q, long long *id, int timeout_ms)
{
    char buf[MSG_SIZE];
    struct timespec ts;
    deadline(&ts, timeout_ms);
    ssize_t n = mq_timedreceive(q, buf, MSG_SIZE, NULL, &ts);
    if (n < 0)
        return (errno == ETIMEDOUT || errno == EINTR) ? 0 : -1;
    memcpy(id, buf, sizeof *id);
    return 1;
}

int pipe_send_pay(long long id) { return send_msg(g_pay, id); }
int pipe_send_ful(long long id) { return send_msg(g_ful, id); }
int pipe_recv_pay(long long *id, int ms) { return recv_msg(g_pay, id, ms); }
int pipe_recv_ful(long long *id, int ms) { return recv_msg(g_ful, id, ms); }
