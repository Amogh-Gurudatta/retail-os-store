/*
 * fulfilment_worker: stage 2 of the order pipeline (PAID -> PACKED -> SHIPPED).
 * Transitions are compare-and-set in the database, so two workers racing on
 * the same order, or a replayed message, cannot double-advance it.
 */
#include <stdio.h>
#include <string.h>

#include "common/log.h"
#include "common/util.h"
#include "daemon/config.h"
#include "daemon/inventory.h"
#include "daemon/orders.h"
#include "daemon/pipeline.h"
#include "workers/worker_common.h"

static void ship(long long oid)
{
    orders_advance(&w_db, oid, "PACKED", "SHIPPED");
}

static void pack_and_ship(long long oid)
{
    if (orders_advance(&w_db, oid, "PAID", "PACKED") == 1) {
        sleep_ms(atomic_load(&g_shm->tun.ful_delay_ms));
        ship(oid);
    }
}

int main(int argc, char **argv)
{
    int idx;
    if (worker_init("fulfil", argc, argv, &idx) != 0) {
        LOGE("fulfilment worker init failed");
        return 1;
    }
    LOGI("fulfilment worker %d ready", idx);
    long long next_sweep = mono_ms() + 1000;
    while (!w_stop) {
        long long oid;
        if (pipe_recv_ful(&oid, 250) == 1)
            pack_and_ship(oid);
        if (mono_ms() >= next_sweep) {
            next_sweep = mono_ms() + 1000;
            long long ids[32];
            int n = orders_stale(&w_db, "PAID", 3, ids, 32);
            for (int i = 0; i < n && !w_stop; i++)
                pack_and_ship(ids[i]);
            n = orders_stale(&w_db, "PACKED", 3, ids, 32);
            for (int i = 0; i < n && !w_stop; i++)
                ship(ids[i]);
        }
    }
    db_close(&w_db);
    return 0;
}
