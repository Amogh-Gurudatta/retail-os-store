#ifndef PIPELINE_H
#define PIPELINE_H

/*
 * The order pipeline is a pair of POSIX message queues:
 *   /retail_pay  checkout  -> payment workers
 *   /retail_ful  payment   -> fulfilment workers
 * Messages are just order ids. The queues are a wake-up fast path; the
 * database's order status is the durable truth, so a lost or overflowing
 * message is recovered by the workers' periodic sweep.
 */

int pipe_open(int create);
void pipe_close(void);
void pipe_unlink(void);

int pipe_send_pay(long long order_id);
int pipe_send_ful(long long order_id);
/* 1 = got a message, 0 = timeout, -1 = error */
int pipe_recv_pay(long long *order_id, int timeout_ms);
int pipe_recv_ful(long long *order_id, int timeout_ms);

#endif
