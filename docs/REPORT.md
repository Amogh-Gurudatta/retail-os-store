# Project Report: Online Retail Store Management System using Linux Systems Programming

**Student:** Amogh Gurudatta  
**Roll No.:** BC2025007  

EGC 301P Operating Systems Lab, mini project. Stack: C, Linux, MariaDB (MySQL-compatible), Apache httpd.

## 1. Problem statement

Build an online retail store management system that manages the store's inventory and processes customer orders in a timely and efficient way: secure login for admins and customers, product add/modify/delete, real-time stock tracking, payment processing, order tracking from placement to delivery, and sales/inventory reports. The lab additionally requires that the system visibly demonstrates role-based authorization, file locking, concurrency control, data consistency, socket programming (client-server) and inter-process communication.

The central difficulty of an online shop is many customers acting at the same time on the same scarce stock. The project therefore concentrates on doing that correctly: no overselling, no lost updates, no double charges, and safe recovery from crashes, and on being able to show it.

## 2. Solution overview

A multi-process daemon (`stored`) holds all business logic. Apache serves pages produced by thin CGI programs which forward each request to the daemon over a UNIX-domain socket. MariaDB stores everything durable. A command-line client, a load generator and an auditor talk to the daemon over TCP. See [DESIGN.md](DESIGN.md) for the architecture diagram, the life of an order and the lock hierarchy.

Features against the problem statement:

| Requirement | Implementation |
|---|---|
| User-friendly interface | Responsive web UI served by Apache (catalogue, search, cart, checkout, live order tracker, admin and report pages) |
| Real-time inventory | Shared-memory stock updated on every reservation and sale; availability shown live |
| Secure login for admin and customers | Salted SHA-512 crypt, random session tokens, `HttpOnly` `SameSite=Strict` cookie, four roles |
| Add / modify / delete products | Admin Inventory tab (`PRODUCT_ADD/UPDATE/DELETE`; delete is a soft delete so history stays intact) |
| Online payment processing | Order pipeline with a simulated payment gateway process (random declines, delays and lost responses), idempotent charges |
| Order processing and tracking | PLACED → PAID → PACKED → SHIPPED → DELIVERED (or CANCELLED), event history per order |
| Reports and analysis | Sales summary, revenue per product, orders by status, low stock, CSV export and download |

## 3. How each required concept is implemented

Full code pointers are in [CONCEPTS.md](CONCEPTS.md).

**Role-based authorization.** Roles are guest, customer, staff and admin. A single table maps every operation to the roles allowed to run it, and the daemon checks it before executing anything. The web layer is not trusted. On top of roles there is an ownership rule (customers can only read their own orders). Every denial is written to the audit log. Evidence: `outputs/demo_rbac.txt`.

**File locking.** The payment journal (WAL) uses `fcntl` open-file-description locks; the audit log, the gateway's ledger and the CSV exports use `flock` (exclusive for writers, shared for readers); a classic `fcntl` lock on the pidfile makes the daemon single-instance. A test fires eight simultaneous exports and verifies every resulting file is identical and complete.

**Concurrency control.** The daemon is a pool of worker processes. Shared state is protected by process-shared, *robust* mutexes, one per product so that unrelated purchases do not wait for each other. Multi-product operations lock in ascending id order to rule out deadlock, with a timed lock as a backstop. A named POSIX semaphore limits concurrent connections. Evidence: `outputs/demo_deadlock.txt` (0 timeouts with ordered locking, several without).

**Data consistency.** Check-then-reserve happens in one critical section (no race), counters change only inside the lock (no lost update), and readers use a seqlock so they never see a half-applied change (no dirty read). Database changes use InnoDB transactions with relative, guarded updates and compare-and-set status transitions. An invariant auditor proves the result: for every product `stock + units sold = units received`, stock is never negative, and shared memory matches the database. Evidence: `outputs/demo_race.txt` shows 500 concurrent customers and 50 units: exactly 50 sold with the locks; 56 sold, negative stock and 156 inconsistent reads without them.

**Socket programming.** A length-prefixed request/response protocol over UNIX-domain sockets (CGI to daemon) and TCP (command-line tools to daemon), with partial read/write handling, timeouts, and admission control.

**Inter-process communication.** Shared memory (stock, holds, sessions, statistics), POSIX message queues (the order pipeline), pipes (payment worker to gateway) and signals (respawn, graceful shutdown, config reload, statistics, low-stock alert).

## 4. Beyond the minimum

- **Reservation holds with expiry.** Adding to the cart reserves stock for five minutes; a reaper process releases abandoned carts.
- **Order saga with compensation and idempotency.** A declined payment cancels the order and releases the stock; retries after a lost response replay the gateway's recorded result instead of charging again.
- **Crash recovery.** A checksummed write-ahead journal plus the gateway ledger let the daemon resolve in-flight payments after `kill -9`. Evidence: `outputs/demo_crash.txt` ("order 118 was charged but not recorded → mark paid"; audit passes; zero double charges).
- **Unsafe mode.** A runtime switch that removes the synchronisation, so each concurrency failure can be demonstrated and the tests can assert that the auditor catches it.
- **Supervision.** Dead workers are respawned and their connection permits reclaimed; if the master is killed the whole process tree stops.

## 5. Output and screenshots

Screenshots in [screenshots/](screenshots/): catalogue, cart, order tracking, admin inventory, admin orders, reports, system/consistency audit, and the access-denied view for a customer. Terminal output in [outputs/](outputs/): RBAC demo, race demo, deadlock demo, crash-recovery demo, and the full test run, plus the stress and fault-injection run in `tests/stress.sh`. The validation run completed 54 checks with no failures.

## 6. Challenges faced and how they were solved

1. **Double charge under retries.** The first gateway checked its ledger and then appended in two separate steps; two payment workers handling the same order could both charge. The lost-response integration test exposed it as a duplicated idempotency key. Fix: a single lookup-or-insert under an exclusive lock (`ledger_commit`), plus rejecting a reused key with a different amount.
2. **Dropped connections that only appeared in unsafe mode.** A connection accepted in the same loop iteration was read using a stale `poll()` entry, occasionally blocking and then dropping it. The load generator's reader threads revealed it. Fix: only process descriptors that were part of the `poll()` call.
3. **Message queue capacity.** Unprivileged POSIX queues hold at most 10 messages. Instead of raising a kernel limit, the queue became a wake-up path with bounded backpressure while the database status is the durable queue, swept by the workers every second. This also gave crash recovery for free.
4. **Orphans after `kill -9`.** Workers outlived a killed master and kept accepting connections on the old sockets. Fix: `PR_SET_PDEATHSIG` in every child.
5. **A crashed worker must not freeze the store.** Plain process-shared mutexes stay locked forever when the owner dies. Fix: robust mutexes with `EOWNERDEAD` recovery, and a self-healing seqlock for the case where a writer died mid-update.
6. **Making races reproducible.** Real races are rare on a fast machine. The unsafe path widens the check-then-act window with a 100 µs delay, so the failure appears reliably in a demo; the safe path has no such delay.
7. **Stale state across database resets.** Reusing order ids against an old ledger replayed an unrelated payment. Fix: amount verification in the gateway and a reset script that clears the journals.
8. **Session table exhaustion.** Repeated stress runs logged in thousands of clients without logging out; the fixed-size session table filled and nobody, admin included, could log in. Fix: a per-user session cap and least-recently-used eviction.
9. **Keeping the OS concepts visible.** Delegating everything to SQL would hide them, so hot stock state is held in shared memory under explicit locks, with MariaDB as the durable source of truth that shared memory is rebuilt from.

## 7. Conclusion

The system meets the functional requirements of the problem statement and uses each required operating-systems mechanism for a real purpose, with automated tests, a stress harness and recovery demos to show that it behaves correctly under concurrency and failure.
