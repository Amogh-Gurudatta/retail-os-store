#include "workers/worker_common.h"

#include <libgen.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>

#include "common/log.h"
#include "common/util.h"
#include "daemon/audit.h"
#include "daemon/config.h"
#include "daemon/db.h"
#include "daemon/inventory.h"
#include "daemon/ledger.h"
#include "daemon/pipeline.h"
#include "daemon/wal.h"

volatile int w_stop;

db_t w_db;

static void on_term(int sig)
{
    (void)sig;
    w_stop = 1;
}

int worker_init(const char *tag, int argc, char **argv, int *idx)
{
    if (argc < 3)
        return -1;
    *idx = atoi(argv[2]);
    char name[32];
    snprintf(name, sizeof name, "%s%d", tag, *idx);
    log_init(name, LL_INFO);

    config_defaults(&g_cfg);
    config_load(&g_cfg, argv[1]);
    char tmp[PATH_MAX];
    str_copy(tmp, sizeof tmp, argv[1]);
    if (chdir(dirname(dirname(tmp))) != 0)
        return -1;

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    prctl(PR_SET_PDEATHSIG, SIGTERM);

    if (shm_attach() != 0 || pipe_open(0) != 0)
        return -1;
    audit_open(g_cfg.audit_file);
    wal_open(g_cfg.wal_file);
    ledger_open(g_cfg.ledger_file);
    for (int i = 0; db_open(&w_db) != 0; i++) {
        if (i > 20 || w_stop)
            return -1;
        sleep_ms(500);
    }
    return 0;
}
