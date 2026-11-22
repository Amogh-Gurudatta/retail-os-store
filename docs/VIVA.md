# Viva preparation

Short answers grounded in this code. For each, the file to open is in brackets. Read `DESIGN.md` first; it gives the reasoning these answers compress.

## A five-minute demo script
1. `scripts/stored.sh start && scripts/apache.sh start`, open http://127.0.0.1:8080. Log in as `alice`, add two items, check out, watch the order tracker move through PLACED → PAID → PACKED → SHIPPED.
2. `demo/demo_rbac.sh`: same operations as guest / customer / staff / admin, denials in the audit trail.
3. `demo/demo_race.sh`: 500 customers, 50 units. Safe run sells exactly 50. Unsafe run oversells and shows negative stock.
4. `demo/demo_deadlock.sh`: zero lock timeouts when locking in id order, several when not.
5. `demo/demo_crash.sh`: `kill -9` mid-payment, restart, audit passes, no double charge.

## Role-based authorization
**Where are permissions enforced, and why not in the web layer?** In the daemon, `handle_request()` calls `rbac_allowed(role, op)` before any handler runs [handler.c]. The CGIs are untrusted: anyone can call the daemon's socket with a forged request, so only the daemon can be the enforcement point.

**How is the permission table organised?** One X-macro table, operation → bitmask of roles [rbac.h `OP_TABLE`]. Adding an operation without choosing its roles does not compile.

**Roles are not enough for "read my order". How do you stop customer A reading customer B's order?** An ownership check on top of the role check in `op_order_detail()`; the attempt is audited.

**How do you store passwords and sessions?** SHA-512 crypt with a random per-user salt via `crypt_r`, constant-time comparison [auth.c]. Session tokens are 128 random bits from `getrandom()`, kept in shared memory with a sliding expiry, so any worker can validate any session without a database call.

**What happens to a logged-in user whose role is changed?** `auth_update_role()` rewrites the live sessions in shared memory, so the change is immediate.

## File locking
**Advisory vs mandatory?** Everything here is advisory: it only works because all our programs take the lock. Mandatory locking is not available on modern Linux (removed in 5.15).

**Why `flock` in some places and `fcntl` in others?** `flock` is simplest for whole-file exclusion (audit, ledger, reports). The WAL uses `fcntl` open-file-description locks because they support byte ranges and, unlike classic POSIX locks, are not released when another descriptor to the same file is closed in that process. The pidfile uses a classic `fcntl` lock held for the process lifetime.

**What does the lock protect in the report export?** `reports-latest.csv` is rewritten in place. The writer holds `LOCK_EX`, readers take `LOCK_SH`, so a download never sees a half-written file. `tests/run_tests.sh` fires 8 concurrent exports and checks the files are byte-identical.

**What if a process dies holding a file lock?** The kernel releases `flock` and `fcntl` locks when the descriptor is closed or the process exits, so there is no stale lock.

## Concurrency control
**Why processes and not threads?** Fault isolation and explicit IPC. A killed worker does not take down the others, and the lab asks for IPC. The price is process-shared synchronisation in shared memory.

**What is a robust mutex?** A mutex initialised with `PTHREAD_MUTEX_ROBUST`. If its holder dies, the next locker gets `EOWNERDEAD` instead of blocking forever; it repairs the state and calls `pthread_mutex_consistent()` [inventory.c `plock`]. Without it, one crashed worker would freeze the store.

**How do you avoid deadlock?** Every path that takes several product locks goes through `lockset_acquire()`, which sorts the ids ascending. A cycle needs two processes taking the same pair in opposite orders, which sorting rules out. The lock hierarchy is product locks → holds table → sessions. Timed locks (2 s) are a backstop. `demo_deadlock.sh` proves it by turning the sort off.

**Where is the semaphore and what does it do?** `/retail_conn` is a named POSIX semaphore initialised to `max_connections`. A worker does `sem_trywait` on accept (and answers 503 if there is no permit) and `sem_post` on close. If a worker dies, the master returns the permits it held, tracked via a per-worker counter in shared memory.

**What is lock striping?** One mutex per product rather than one global mutex, so unrelated purchases do not contend.

## Data consistency
**Explain the race you prevent.** Two customers see "1 left", both check `stock - reserved >= 1`, both reserve. Fix: check and reserve inside one critical section under the product mutex [inventory.c `inv_reserve`]. `unsafe_mode` puts back the unprotected version with a tiny delay, and the flash sale oversells.

**What is a dirty read here, and how is it prevented?** During payment commit, stock and reserved change in two steps. A reader between them would compute a wrong availability. A seqlock makes the writer's counter odd during the update and readers retry if they saw odd or a changed value [`inv_snapshot`]. `loadgen` runs reader threads and counts availability increases during a purchase-only burst: 0 safe, hundreds unsafe.

**A lost update?** Two threads read `reserved=5`, both write 6. Prevented by the mutex in memory and by `UPDATE … SET stock = stock - q` (relative update with a guard) in the database.

**Why keep the stock in shared memory if MariaDB has transactions?** Speed and visibility of the concurrency control. MariaDB stays the durable truth; shared memory is rebuilt from it at start. The auditor cross-checks the two.

**How do you prove consistency?** An invariant audit: for every product `stock + sold = received`, stock ≥ 0, shared stock equals DB stock, shared reserved equals unpaid orders plus live holds [reports.c `report_invariants`]. `bin/auditor` and `bin/loadgen` run it.

**Why reservations (holds) instead of decrementing stock on add-to-cart?** Abandoned carts would remove stock forever. Holds expire (reaper) and stock is only deducted when payment succeeds.

## Sockets
**Describe your protocol.** A 4-byte big-endian length followed by a text payload: `OP key=value …` with percent-encoded values. The reply is `OK` or `ERR code message`, then zero or more rows. Length prefixing solves message boundaries on a byte stream [protocol.c].

**What about partial reads and writes?** `read_full`/`write_full` loop until all bytes move, retrying on `EINTR` [util.c]. Sockets have send/receive timeouts so a stalled client cannot hold a worker.

**Why two listeners?** UNIX-domain for the local CGI programs (fast, file-permission protected), TCP for remote tools (`storectl`, `loadgen`).

**How does one worker handle many clients?** `poll()` over the two listening sockets and its client sockets; it accepts when a listener is readable (several workers race on `accept4`, one wins) and serves a request when a client is readable.

## IPC
**Which mechanisms and what for?** Shared memory (stock, holds, sessions, stats), POSIX message queues (order pipeline), pipes (payment worker ⇄ gateway), signals (respawn, shutdown, reload, stats, alerts).

**Why a message queue and also a database sweep?** Unprivileged queues hold only 10 messages on Linux. The queue is a fast wake-up; the order's status in the database is the durable truth, and workers sweep for stale orders every second. That also recovers from crashes.

**Why a pipe to the gateway?** It stands in for an external provider: a separate process with its own ledger, reached over a byte stream with a request timeout.

**Walk through the signals.** `SIGCHLD`: master reaps and respawns. `SIGTERM`/`SIGINT`: graceful drain. `SIGHUP`: reload tunables into shared memory. `SIGUSR1`: dump statistics. `SIGUSR2`: workers notify the master of a low-stock alert. `PR_SET_PDEATHSIG`: children get `SIGTERM` if the master dies, so a `kill -9` of the master does not leave orphans.

**How does the master wait for signals without races?** It blocks them and calls `sigsuspend()`, which atomically unblocks and sleeps, so no signal can slip in between checking a flag and sleeping.

## Crash recovery and payments
**What if the daemon is `kill -9`'d between charging the card and recording the order?** The WAL has `PAY_BEGIN` but no `PAY_DONE`. On start `orders_recover()` asks the gateway ledger by idempotency key what happened: charged → mark the order paid; declined → cancel it; unknown → leave it PLACED to be retried. We saw exactly this: "order 118 was charged but not recorded → mark paid".

**Why not two-phase commit?** The gateway is external and cannot join our transaction. A saga with compensating actions and idempotency keys gives the same outcome without a distributed lock.

**How do you guarantee you never charge twice?** The key `pay-<order id>`. The gateway's lookup-then-append is atomic under an exclusive lock, so even concurrent attempts record one outcome, and a retry replays it.

**How did you test for concurrency bugs?** Layered, see DESIGN.md section 5: sanitizers, randomised flash sales, CPU-starved runs, `kill -9` of workers mid-load, and a deterministic fault-injection test for dead lock owners. ThreadSanitizer cannot see cross-process races on shared memory, so I relied on stress plus an invariant auditor, with `unsafe_mode` as a negative control showing the checks can fail.

**What bug did the tests find?** An early gateway checked the ledger and appended in two separate steps; two payment workers racing on the same order both charged. Fixed with `ledger_commit()`. Another: a stale `pollfd` entry caused newly accepted sockets to be read prematurely and dropped.

## Design questions
**What would you change for production?** TLS on Apache, a real payment provider SDK, move sessions to a shared store for multiple hosts, a proper job queue instead of the sweep, and a replicated database.

**What are the limits?** One host, 1023 products in the shared table, advisory locks only, and a worker dying mid-reservation can strand a few units (the safe direction); the auditor reports them separately from oversell risks and `RECONCILE` repairs them.

**Why is "unsafe mode" in the product at all?** To make the consequences of missing synchronisation observable, for the demo and for the tests, which assert that the audit fails when locks are removed.
