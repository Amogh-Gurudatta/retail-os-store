#ifndef WORKER_COMMON_H
#define WORKER_COMMON_H

/* Shared start-up for the pipeline worker processes launched by stored. */
#include "daemon/db.h"

extern volatile int w_stop;
extern db_t w_db;     /* this worker's database connection */

/* argv: <conf path> <index>. Loads config, chdirs to the project root,
 * installs signal handlers, attaches shared memory, opens queues/files/db. */
int worker_init(const char *tag, int argc, char **argv, int *idx);

#endif
