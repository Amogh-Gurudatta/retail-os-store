# Concept map: where each mandatory requirement lives

Line numbers refer to the final commit. If they have drifted, search for the function name.

## 4.1 Role-based authorization

| What | Where |
|---|---|
| The single permission table (operation → allowed roles) | [src/common/rbac.h](../src/common/rbac.h) `OP_TABLE` |
| Role check | [src/common/rbac.c:42](../src/common/rbac.c) `rbac_allowed()` |
| Enforcement for every request (resolve session → check role → dispatch) | [src/daemon/handler.c](../src/daemon/handler.c) `handle_request()` |
| Ownership check beyond roles (customer can only read their own order) | `op_order_detail()` in handler.c |
| Roles in the database | [sql/schema.sql](../sql/schema.sql) `users.role` |
| Password hashing and sessions | [src/daemon/auth.c:26](../src/daemon/auth.c) `make_hash`, `:53` `check_hash`, `:70` `auth_login` |
| Denials are audited | `audit_log(..., "DENIED", ...)` in `handle_request()` |
| Demo | `demo/demo_rbac.sh` |

## 4.2 File locking

| File | Lock | Where |
|---|---|---|
| WAL journal | `fcntl` OFD write lock for append, read lock for replay | [src/daemon/wal.c:20](../src/daemon/wal.c) `lock_all`, `wal_append`, `wal_replay` |
| Audit log | `flock(LOCK_EX)` append, `LOCK_SH` tail | [src/daemon/audit.c:55](../src/daemon/audit.c), `:76` |
| Gateway ledger | `flock(LOCK_EX)` around lookup-or-insert, `LOCK_SH` lookup | [src/daemon/ledger.c:80](../src/daemon/ledger.c) `ledger_commit`, `:69` `ledger_lookup` |
| CSV reports | `flock(LOCK_EX)` while writing in place, `LOCK_SH` while reading | [src/daemon/reports.c:186](../src/daemon/reports.c) `write_locked`, `:270` `report_fetch` |
| Single-instance guard | `fcntl(F_SETLK)` on `run/stored.pid` | [src/daemon/main.c:376](../src/daemon/main.c) `take_pidfile` |
| Test | `tests/run_tests.sh` section "file locking" (8 concurrent exports, byte-identical results) |

## 4.3 Concurrency control

| What | Where |
|---|---|
| Process-shared **robust mutexes** | [src/daemon/inventory.c:31](../src/daemon/inventory.c) `init_mutex`; recovery on `EOWNERDEAD` at `:108` `plock`, `:125` `plock_timed` |
| Per-product lock striping | `product_t.mu` in [src/daemon/shm.h](../src/daemon/shm.h) |
| Deadlock avoidance (ascending lock order) | [src/daemon/inventory.c:175](../src/daemon/inventory.c) `lockset_acquire` (`qsort`) |
| Timed lock as deadlock backstop | `plock_timed()`, counted in `lock_timeouts` |
| **Named POSIX semaphore** limiting connections | [src/daemon/main.c:457](../src/daemon/main.c) `sem_open`, `:184` `sem_trywait`, permits returned on worker death in `reap_children()` |
| Worker processes / multiplexing | [src/daemon/main.c:150](../src/daemon/main.c) `worker_main` (`poll`, `accept4`) |
| Demo | `demo/demo_deadlock.sh` |

## 4.4 Data consistency

| Problem | Prevention | Where |
|---|---|---|
| **Race condition** (check-then-reserve) | reserve under the product mutex | [src/daemon/inventory.c:271](../src/daemon/inventory.c) `inv_reserve` |
| **Lost update** (stock/reserved) | atomic read-modify-write inside the lock; DB `UPDATE … stock = stock - q WHERE stock >= q` | `inv_commit_sale` (`:330`), `orders_mark_paid` in [src/daemon/orders.c](../src/daemon/orders.c) |
| **Dirty read** (half-applied update) | seqlock readers | [src/daemon/inventory.c:228](../src/daemon/inventory.c) `inv_snapshot` |
| Duplicate orders | unique idempotency key | `orders_checkout`, `orders.idem_key` |
| Double status change | compare-and-set updates | `orders_advance`, `orders_mark_paid`, `orders_cancel` |
| Double charge | atomic ledger commit + idempotency key | `ledger_commit`, `gateway.c` |
| Multi-statement atomicity | InnoDB transactions | `db_begin`/`db_commit` in `orders.c` |
| Proof | invariant audit (`stock + sold = received`, no negative stock, shared memory matches DB) | [src/daemon/reports.c](../src/daemon/reports.c) `report_invariants`, `bin/auditor`, `bin/loadgen` |
| Counter-example | `unsafe_mode` shows each failure | `demo/demo_race.sh` |

## 4.5 Socket programming

| What | Where |
|---|---|
| Length-prefixed framing, partial read/write handling | [src/common/protocol.c](../src/common/protocol.c) `frame_send`, `frame_recv`; [src/common/util.c](../src/common/util.c) `read_full`, `write_full` |
| UNIX-domain listener (CGI → daemon) and TCP listener (tools → daemon) | [src/daemon/main.c:91](../src/daemon/main.c) `listen_unix`, `listen_tcp` |
| Client side | [src/common/client.c](../src/common/client.c); the CGIs in [src/cgi/](../src/cgi/); `bin/storectl` |
| Timeouts | `SO_RCVTIMEO`/`SO_SNDTIMEO` on every connection |
| Admission control | connection semaphore (see 4.3) |

## 4.6 Inter-process communication

| Mechanism | Used for | Where |
|---|---|---|
| **Shared memory** | stock, holds, sessions, tunables, stats | [src/daemon/shm.h](../src/daemon/shm.h), `shm_create` [src/daemon/inventory.c:48](../src/daemon/inventory.c) |
| **POSIX message queues** | order pipeline (`/retail_pay`, `/retail_ful`) | [src/daemon/pipeline.c](../src/daemon/pipeline.c) `mq_timedsend`/`mq_timedreceive` |
| **Pipes** | payment worker ⇄ gateway child | [src/workers/payment_worker.c:55](../src/workers/payment_worker.c) `gateway_start`, `gateway_charge`; [src/workers/gateway.c](../src/workers/gateway.c) |
| **Signals** | `SIGCHLD` respawn, `SIGTERM` drain, `SIGHUP` reload, `SIGUSR1` stats, `SIGUSR2` low-stock, `PDEATHSIG` | [src/daemon/main.c:497](../src/daemon/main.c) main loop (`sigsuspend`), `reap_children`, `reload_config` |
| Process creation | `fork`, `execl`, `waitpid` | `spawn()` in main.c |

## Extra: crash recovery

[src/daemon/orders.c](../src/daemon/orders.c) `orders_recover`, [src/daemon/wal.c](../src/daemon/wal.c), [src/daemon/ledger.c](../src/daemon/ledger.c). Demo: `demo/demo_crash.sh`.
