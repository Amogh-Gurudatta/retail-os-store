# Design

This document explains how the system is put together and why. Each numbered decision lists what was chosen, what the alternatives were, and why they lost. `CONCEPTS.md` maps each mandatory OS concept to the exact code, and `VIVA.md` is a question bank.

## 1. Shape of the system

```
 Browser ──HTTP──> Apache httpd (mod_cgi, port 8080)
                      │ fork+exec per request
                      ▼
                 *.cgi programs (C)          stateless, hold no rules
                      │ UNIX stream socket, length-prefixed frames
                      ▼
 storectl ─TCP─> ┌──────────────────────── stored (master) ─────────────────────────┐
 loadgen  ─TCP─> │ owns: shared memory, 2 POSIX message queues, 2 listening sockets, │
 auditor  ─TCP─> │       connection semaphore, pidfile lock; supervises children     │
                 └──┬──────────┬───────────┬──────────────┬─────────────────────────┘
                    │ fork     │ fork      │ fork+exec    │ fork+exec
                    ▼          ▼           ▼              ▼
              8 socket     hold        4 payment      2 fulfilment
              workers      reaper      workers        workers
                 │                        │  pipes
                 │                        ▼
                 │                    gateway (one per payment worker; stands in for
                 │                    an external provider; has its own ledger file)
                 ▼
        MariaDB (unix socket)  = durable truth
```

Shared by all daemon processes:

| Resource | Contents | Mechanism |
|---|---|---|
| `/retail_store_shm` | stock and reservations per product, login sessions, cart holds, live tunables, counters | POSIX shared memory, process-shared robust mutexes, seqlock |
| `/retail_pay`, `/retail_ful` | order ids waiting for payment / fulfilment | POSIX message queues |
| `/retail_conn` | connection permits | named POSIX semaphore |
| `data/wal.log` | payment saga journal | `fcntl` OFD locks, `fdatasync` |
| `data/gateway_ledger.log` | what the gateway has charged, by idempotency key | `flock`, `fdatasync` |
| `data/audit.log` | security and business events | `flock` |
| `data/reports/*.csv` | exports | `flock` |
| `run/stored.pid` | single-instance guard | `fcntl` lock |

## 2. Life of an order

1. **CART_ADD** → the worker calls `inv_reserve()`: under the product's mutex, if `stock - reserved >= qty` then `reserved += qty`. A hold row `(user, product, qty, expires)` goes in the holds table. Stock is promised, not removed.
2. **CHECKOUT** (client supplies an idempotency key) → `cart_take()` locks all products in the cart **in ascending id order**, removes the user's holds, reads prices, unlocks. The reservation now belongs to an order. One DB transaction inserts `orders` (status PLACED), `order_items` and an event. The order id goes to `/retail_pay`.
3. **Payment worker** gets the id. It writes `PAY_BEGIN` to the WAL, sends `CHARGE key=pay-<id>` down a pipe to its gateway child and waits with `poll()`.
   - Gateway answers OK: `PAY_OK` is journalled, then `orders_mark_paid()` runs one DB transaction (compare-and-set PLACED→PAID, `stock = stock - q` guarded by `AND stock >= q`, payment row, event). Then shared memory is updated (`stock -= q`, `reserved -= q`). `PAY_DONE` is journalled and the id goes to `/retail_ful`.
   - Gateway declines: `orders_cancel()` (compare-and-set PLACED→CANCELLED) and `inv_release_many()` give the stock back. This is the compensating action.
   - No answer: retry with the same key. The gateway replays its recorded outcome, so a retry cannot charge twice.
4. **Fulfilment worker** moves PAID→PACKED→SHIPPED with compare-and-set updates. Staff mark SHIPPED→DELIVERED.

## 3. Lock hierarchy

```
product mutexes (ascending product id)  →  holds_mu  →  sess_mu
```
Never acquired in another order. `holds_mu` is never held while waiting for a product lock (the reaper copies the expired holds out, drops `holds_mu`, then releases stock). Every multi-lock path goes through `lockset_acquire()`, which sorts the ids. Timed locks (2 s) are a backstop that turns a hypothetical deadlock into an error instead of a hang.

## 4. Decisions

**D1. All rules live in one daemon, the CGI programs are thin.**
Alternative: put logic in each CGI. A CGI process lives for one request, so it cannot hold shared state or locks, and every program would need its own copy of the permission checks. With one daemon, RBAC is enforced in exactly one place (`handle_request()` → `rbac_allowed()`), and the web layer is treated as untrusted input.

**D2. Prefork processes, each multiplexing connections with `poll()`.**
Alternatives: thread per connection, or a thread pool. Processes give fault isolation (a worker can be `kill -9`'d and the service continues, which also lets us demonstrate robust mutexes) and make the IPC explicit, which is the point of the lab. The cost is that shared state needs shared memory and process-shared synchronisation.

**D3. Hot inventory state in shared memory, MariaDB as durable truth.**
The check-then-reserve path runs at memory speed under a mutex instead of a round trip to the database, and the concurrency control is visible in C rather than hidden behind `SELECT … FOR UPDATE`. MariaDB still holds everything durable; shared memory is rebuilt from it at start-up (`inv_reload`). The auditor cross-checks the two.

**D4. One robust process-shared mutex per product (lock striping).**
Alternatives: one global lock (serialises unrelated products), or DB row locks (hides the OS concept and holds a connection while contending). With striping, buying product A never waits for product B. Robust mutexes (`PTHREAD_MUTEX_ROBUST`) return `EOWNERDEAD` if the holder died; `plock()` marks the mutex consistent and carries on, so a crashed worker cannot wedge the store.

**D5. Lock-free consistent reads with a seqlock.**
Readers of `stock` and `reserved` need a matching pair (available = stock − reserved). Writers bump a sequence counter to odd, change the fields, bump it to even; readers retry if the counter was odd or changed. Readers never block writers and never see a half-applied update (a dirty read). A process-shared rwlock was rejected: it is not robust, and a dead reader would wedge it. If a writer dies mid-update (counter stuck odd), `heal_seq()` repairs it and readers fall back to the lock after a bounded spin.

**D6. Carts are time-limited reservations (holds).**
Alternatives: only check stock at checkout (customers get "sorry, sold out" after filling a cart), or decrement stock when an item is added (abandoned carts remove stock forever). Holds reserve stock for a TTL (default 5 min). A reaper process releases expired holds. Stock is only deducted when payment succeeds.

**D7. Ordered locking, with a deliberately broken mode to prove it.**
Locking multiple products in ascending id order makes a wait cycle impossible. The "unsafe mode" switch (`SET_CFG unsafe_mode=1`) removes that sort and the mutex in the reserve path, adds a small gap in the check-then-act window, and skips the seqlock. `demo/demo_deadlock.sh` and `demo/demo_race.sh` show the failures that appear: lock timeouts, overselling, negative stock, availability going up during a purchase-only burst.

**D8. Order processing is a saga, not a distributed transaction.**
The payment gateway is a separate system and cannot join our database transaction. Each step is a local transaction; a failed step triggers a compensating action (release the reservation). Every transition is a compare-and-set on the current status (`UPDATE … WHERE status='PLACED'`), so replays and duplicate messages are harmless.

**D9. Idempotency everywhere money or stock moves.**
- Checkout key (`orders.idem_key`, unique): a double-clicked "Place order" returns the same order.
- Payment key `pay-<order id>`: the gateway's ledger is checked and appended atomically under an exclusive `flock`, so two gateway processes racing on the same order cannot both charge. (An earlier version did check-then-append separately and double-charged; the integration test for lost responses caught it.)
- Reusing a key for a different amount is rejected (`REJECTED`), as real providers do.

**D10. Write-ahead journal and a recovery pass.**
The WAL records intent before each external step (`PAY_BEGIN`, `PAY_OK`, `PAY_DONE`, `PAY_FAIL`) with a checksum per line; torn or corrupt lines are skipped on replay. On start-up `orders_recover()` looks for payments that began but never finished, asks the gateway ledger what really happened, and either completes the order or cancels it. The ledger, not our database, is the source of truth for the charge, because it is the system that actually moved the money. Shared memory needs no redo log: it is rebuilt from the database.

**D11. Message queues are a wake-up path; the database is the durable queue.**
Linux caps unprivileged queues at 10 messages (`msg_max`). Rather than raise a kernel limit, the sender uses a short timed send and gives up gracefully, and every worker sweeps the database each second for orders stuck in `PLACED`/`PAID`/`PACKED` for more than 3 s. This also covers crashes. Duplicate processing is safe because of D8/D9.

**D12. Each file lock type is used where it fits.**
- WAL: `fcntl` open-file-description locks (`F_OFD_SETLKW`). Byte-range capable, and unlike classic POSIX locks they are not dropped when any fd on the file closes. Appenders take a write lock, replay takes a read lock.
- Audit log, gateway ledger, report export: `flock(2)` (whole-file advisory locks). Exports refresh `*-latest.csv` in place under `LOCK_EX`; readers take `LOCK_SH`, so nobody reads a half-written file.
- Pidfile: classic `fcntl(F_SETLK)` held for the daemon's lifetime; a second `stored` fails to start.
Note: all of these are advisory, so every program that touches the files cooperates.

**D13. Supervision and shutdown.**
The master blocks signals and waits in `sigsuspend()`. `SIGCHLD` triggers `waitpid()`, a respawn, and the return of any connection permits the dead worker held (each worker publishes its open count in shared memory). Children set `PR_SET_PDEATHSIG` so that if the master is `kill -9`'d the whole tree stops instead of leaving orphans that still accept connections. `SIGTERM` drains and exits; `SIGHUP` reloads tunables into shared memory; `SIGUSR1` dumps statistics; `SIGUSR2` is the low-stock notification from workers.

**D14. Authentication details.**
Passwords are SHA-512 crypt with a per-user random salt (`crypt_r`), compared in constant time. Session tokens are 128 random bits from `getrandom()`, kept in shared memory with a sliding 2-hour expiry; the cookie is `HttpOnly; SameSite=Strict`. All SQL values go through `mysql_real_escape_string`; HTML output is escaped.

## 5. How concurrency was verified

The races in this system are between *processes* touching shared memory, which per-process race detectors cannot see (ThreadSanitizer only understands threads inside one process; Valgrind/Helgrind is not installed here). So the evidence is layered:

| Check | What it shows |
|---|---|
| `tests/run_tests.sh` under AddressSanitizer and UBSan | no memory errors or undefined behaviour in daemon, workers, tools |
| ThreadSanitizer on `loadgen` (the only multi-threaded program) | found one formal race (a plain `volatile` stop flag), fixed with an atomic |
| `tests/stress.sh`: randomised flash sales | 37 runs with random clients/stock/quantity, zero oversell |
| Same with the daemon pinned to one CPU and 6 busy loops | forces preemption inside critical sections; thousands of contended locks, zero timeouts, zero violations |
| `kill -9` of a random worker every ~120 ms during sales | service keeps running, no oversell, robust mutex recovery fired for real (`lock_recovered`) |
| `tests/test_robust.c` | deterministic fault injection: owner dies holding a product mutex with the seqlock odd; verifies EOWNERDEAD recovery and seqlock healing |
| `unsafe_mode` | negative control: the same harness reports violations when locking is removed, so the checks can fail |

Bug found this way: the session table (2048 slots) was only freed by logout or 2-hour expiry, so a few thousand logins locked everyone out, admin included. Fixed with a per-user session cap (8) and eviction of the least recently used session when the table is full.

Not covered: the model is tested, not formally verified; stress testing cannot prove absence of races, only show none under heavy, adversarial scheduling.

## 6. Known limitations

- Single machine. There is no TLS on the Apache listener (add `mod_ssl` for deployment).
- A worker that dies halfway through a reservation can strand a few reserved units. This is the safe direction (stock is held back, never oversold). The auditor reports it as `stranded-reservation`, separately from the dangerous opposite case (`reserved-deficit`), and `RECONCILE` or a restart repairs it. `tests/run_tests.sh` and `tests/stress.sh` both exercise the detect-and-repair path.
- `RECONCILE` refuses to run while orders are in flight, because stock changes would race with the rebuild.
- Product ids are limited to 1023 by the shared table size.
- Advisory locking only protects against cooperating processes.
