# Online Retail Store Management System

A retail store written in C on Linux with MariaDB (MySQL-compatible) and Apache. It manages inventory, customers, orders, payments and reports, and is built around a multi-process daemon that demonstrates the operating-systems concepts of the lab: role-based authorization, file locking, concurrency control, data consistency, sockets and inter-process communication.

What makes it more than a CRUD shop:

- **Concurrency-safe stock engine.** Inventory lives in shared memory behind per-product robust mutexes, with seqlock reads and time-limited cart reservations. A built-in load generator and auditor prove there is no overselling.
- **Order pipeline across processes.** Message queues, pipes and a simulated payment gateway with idempotent charges, a compensating cancel step, and a write-ahead journal.
- **Crash recovery.** `kill -9` the daemon mid-payment; on restart it reconciles with the gateway's ledger and the audit still passes.
- **A switchable "unsafe mode"** that removes the locking so each concurrency failure can be seen, not just described.

## Requirements (Arch / CachyOS)

```
sudo pacman -S base-devel apache mariadb mariadb-libs libxcrypt
```

Linux 3.15+ (OFD locks), gcc, make. Nothing is installed system-wide beyond those packages: the database and Apache run as your user under `run/`.

## Install and run

```
make                       # builds bin/ (daemons, tools, CGI programs)
scripts/db.sh init         # private MariaDB under run/, schema + demo data
scripts/stored.sh start    # the store daemon
scripts/apache.sh start    # web front end on http://127.0.0.1:8080
```

Stop with `scripts/apache.sh stop`, `scripts/stored.sh stop`, `scripts/db.sh stop`. Reset to a clean demo state (daemon stopped): `scripts/db.sh reset`.

Demo accounts: `admin/admin123` (admin), `staff/staff123` (staff), `alice/alice123` and `bob/bob123` (customers). Anyone can also register as a customer.

## User manual

| Role | Can do |
| --- | --- |
| Guest | browse and search the catalogue, register, log in |
| Customer | everything above, plus cart (reserves stock for 5 minutes), checkout, order history, live order tracking |
| Staff | restock or write off stock, see all orders, mark shipped orders delivered, reports and CSV export |
| Admin | everything, plus add/edit/remove products, manage user roles, live system settings, audit trail, consistency audit |

Pages (all under `/cgi-bin/`): `catalog.cgi` (shop), `cart.cgi`, `checkout.cgi` (place and track orders), `login.cgi`, `admin.cgi` (Inventory, Orders, Users, System tabs), `reports.cgi`.

Command line client: `bin/storectl -u alice -P alice123 CART_ADD product_id=1 qty=2`. Run `bin/storectl PING` to check the daemon is up. All operations are listed in [src/common/rbac.h](src/common/rbac.h).

## Demos and tests

```
demo/demo_rbac.sh       roles and denials
demo/demo_race.sh       flash sale: safe vs unsafe (overselling, dirty reads)
demo/demo_deadlock.sh   ordered locking vs cart-order locking
demo/demo_crash.sh      kill -9 during payments, recovery, audit
tests/run_tests.sh      50+ integration checks (add --full for the crash scenario)
tests/stress.sh         randomised flash sales, CPU starvation, kill -9 chaos, lock-recovery fault injection
bin/loadgen -n 1000 -S 50     your own flash sale
bin/auditor                   invariant audit of the whole store
```

The suite also passes under AddressSanitizer and UBSan: `make clean && make SAN=address`.

## Layout

```
src/common/    wire protocol, RBAC table, logging, client helpers
src/daemon/    stored: shared-memory inventory, auth, orders, WAL, ledger, queues, reports, handler, main
src/workers/   payment_worker, fulfilment_worker, gateway (simulated provider)
src/cgi/       thin CGI programs for Apache
src/tools/     storectl, loadgen, auditor
sql/           schema and seed data        conf/   daemon and Apache configuration
scripts/       db / daemon / apache control   demo/   demo scripts   tests/   integration tests
docs/          DESIGN.md  CONCEPTS.md  VIVA.md  REPORT.md
```

Start with [docs/DESIGN.md](docs/DESIGN.md) for the architecture and the reasoning, [docs/CONCEPTS.md](docs/CONCEPTS.md) to find each lab concept in the code, and [docs/VIVA.md](docs/VIVA.md) for viva preparation.
