/*
 * Fault injection for the shared-memory locks. Needs a running stored.
 * A child takes a product's mutex, leaves a seqlock write half-finished and dies.
 * The parent must recover the mutex (EOWNERDEAD), heal the sequence counter and carry on.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/log.h"
#include "daemon/config.h"
#include "daemon/inventory.h"

static int failures;
#define CHECK(c, msg) do { if (c) printf("  pass  %s\n", msg); else { printf("  FAIL  %s\n", msg); failures++; } } while (0)

int main(int argc, char **argv)
{
    log_init("robust", LL_ERROR);
    if (shm_attach() != 0)
        return 2;
    if (argc > 1 && strcmp(argv[1], "strand") == 0) {
        /* simulate a worker that died after reserving stock but before recording the hold */
        return inv_reserve(1, 1) == 0 ? 0 : 1;
    }
    const int pid = 1;
    product_t *p = &g_shm->products[pid];
    inv_snap_t before;
    if (inv_snapshot(pid, &before) != 0) {
        fprintf(stderr, "product %d missing\n", pid);
        return 2;
    }
    long long rec0 = atomic_load(&g_shm->st.lock_recovered);

    pid_t c = fork();
    if (c == 0) {
        shm_attach();
        pthread_mutex_lock(&g_shm->products[pid].mu);
        atomic_fetch_add(&g_shm->products[pid].seq, 1);      /* write begun, never finished */
        _exit(0);                                            /* dies holding the lock */
    }
    waitpid(c, NULL, 0);
    CHECK(atomic_load(&p->seq) & 1u, "setup: owner died with the seqlock odd and the mutex held");

    inv_snap_t s;
    int rc = inv_snapshot(pid, &s);
    CHECK(rc == 0 && s.stock == before.stock, "reader does not spin forever on a stuck sequence counter");
    CHECK(!(atomic_load(&p->seq) & 1u), "sequence counter was healed");
    CHECK(atomic_load(&g_shm->st.lock_recovered) == rec0 + 1, "abandoned mutex was recovered (EOWNERDEAD)");

    CHECK(inv_reserve(pid, 1) == 0, "writers can lock and reserve afterwards");
    inv_release(pid, 1);
    inv_snapshot(pid, &s);
    CHECK(s.reserved == before.reserved, "state is consistent after recovery");

    /* a dead owner inside a multi-product lock set */
    c = fork();
    if (c == 0) {
        shm_attach();
        pthread_mutex_lock(&g_shm->products[2].mu);
        _exit(0);
    }
    waitpid(c, NULL, 0);
    int ids[2] = { 2, 1 };
    lockset_t ls;
    CHECK(lockset_acquire(&ls, ids, 2) == 0, "lock set containing an abandoned mutex can be acquired");
    lockset_release(&ls);
    printf(failures ? "\nFAILED\n" : "\nrobust-lock recovery OK\n");
    return failures != 0;
}
