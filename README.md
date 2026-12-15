<div align="center">

# retail-os-store

**A concurrency-safe online retail backend written in C.**<br>
Shared-memory inventory, a multi-process order pipeline, crash recovery, and a web storefront served by Apache.

[![CI](https://github.com/Amogh-Gurudatta/retail-os-store/actions/workflows/ci.yml/badge.svg)](https://github.com/Amogh-Gurudatta/retail-os-store/actions/workflows/ci.yml)
![Language: C11](https://img.shields.io/badge/language-C11-00599C?logo=c&logoColor=white)
![Platform: Linux](https://img.shields.io/badge/platform-Linux-FCC624?logo=linux&logoColor=black)
![Docker](https://img.shields.io/badge/docker-supported-2496ED?logo=docker&logoColor=white)

<br>

<img src="docs/screenshots/01-catalog.png" alt="Storefront" width="860">

</div>

## Overview

Most shop backends hand correctness to the database and hope for the best. This one treats the hard part, many customers fighting over the same scarce stock at the same instant, as the main problem and solves it with operating-system primitives: process-shared locks, shared memory, message queues, pipes, signals and file locks.

It is a complete store (catalogue, carts, checkout, payments, fulfilment, reports, roles) in about 6,600 lines of C with no application framework. MariaDB holds the durable data, Apache serves the pages, and a multi-process daemon in between owns every business rule.

### Highlights

- **No overselling.** Stock lives in shared memory behind per-product, crash-tolerant mutexes. Readers use a seqlock, so they never observe a half-applied update.
- **Carts are reservations.** Adding to the cart holds stock for five minutes. Abandoned carts are released automatically.
- **Idempotent payments.** A saga across separate processes (message queues, pipes, a simulated payment gateway). A declined payment releases the stock. A retried charge can never bill twice.
- **Survives `kill -9`.** A checksummed write-ahead journal and the gateway's ledger let the daemon resolve in-flight payments after a crash.
- **Role-based access.** Guest, customer, staff and admin, enforced in one place with every denial audited.
- **Provably correct.** A built-in auditor checks stock conservation across the database and shared memory, and a switchable *unsafe mode* shows what goes wrong without the locking.
- **Observable.** Live statistics, an audit trail, a consistency audit page, and runtime-tunable settings.

## Quick start

### With Docker (any OS)

```sh
docker compose up --build
```

Open <http://localhost:8080>. Press `Ctrl+C` to stop the service; run
`docker compose down` to remove its container.
If port 8080 is already in use, run
`STORE_HTTP_PORT=18080 docker compose up --build` and open
<http://localhost:18080>.

### On Linux

```sh
sudo pacman -S base-devel apache mariadb mariadb-libs libxcrypt   # see Requirements for other distros

make                        # builds bin/
scripts/db.sh init          # private MariaDB under run/, schema and demo data
scripts/stored.sh start     # the store daemon
scripts/apache.sh start     # web front end on http://127.0.0.1:8080
```

Stop everything with `scripts/apache.sh stop`, `scripts/stored.sh stop` and `scripts/db.sh stop`. Nothing is installed system-wide beyond the packages: the database and web server run as your user under `run/`.

### Demo accounts

| Username | Password | Role |
|---|---|---|
| `admin` | `admin123` | Administrator |
| `staff` | `staff123` | Warehouse staff |
| `alice`, `bob` | `alice123`, `bob123` | Customers |

Anyone can also register as a customer from the login page.

## Screenshots

<table>
  <tr>
    <td width="50%"><img src="docs/screenshots/03-order-tracking.png" alt="Order tracking"><br><sub><b>Order tracking</b>: PLACED, PAID, PACKED, SHIPPED, with a payment reference and history</sub></td>
    <td width="50%"><img src="docs/screenshots/04-admin-inventory.png" alt="Admin inventory"><br><sub><b>Inventory management</b>: live stock and reservations, restock, pricing</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/screenshots/07-admin-system.png" alt="System page"><br><sub><b>System page</b>: counters, live settings and the consistency audit</sub></td>
    <td width="50%"><img src="docs/screenshots/06-reports.png" alt="Reports"><br><sub><b>Reports</b>: revenue by product, order status, low stock, CSV export</sub></td>
  </tr>
</table>

## How it works

```mermaid
flowchart TB
    B[Browser] -->|HTTP| A[Apache + CGI programs]
    A -->|UNIX socket| D
    T[storectl, loadgen, auditor] -->|TCP| D
    subgraph D [stored daemon]
        direction LR
        W[8 socket workers] ~~~ R[hold reaper] ~~~ P[4 payment workers] ~~~ F[2 fulfilment workers] ~~~ G[payment gateway]
    end
    D --> S[(Shared memory: stock, carts, sessions)]
    D --> Q[(POSIX message queues)]
    D --> M[(MariaDB)]
```

A purchase moves through these steps:

1. **Add to cart** reserves stock under that product's mutex (`available = stock - reserved`) and records a hold with an expiry.
2. **Checkout** locks the cart's products in ascending id order, converts the holds into an order and commits it to MariaDB in one transaction.
3. **Payment** runs in a separate process. It journals its intent, charges through the gateway, then commits the sale (stock and order status in one transaction). A decline cancels the order and releases the stock.
4. **Fulfilment** packs and ships the order. Every transition is a compare-and-set, so replays and duplicate messages are harmless.

[docs/DESIGN.md](docs/DESIGN.md) covers the lock hierarchy and the reasoning behind each decision, including the alternatives that were rejected.

## Correctness under load

`loadgen` fires hundreds of concurrent customers at a small amount of stock, then the auditor checks that `stock + units sold = units received` holds in the database and in shared memory.

500 customers, 50 units, one run each:

| | Units sold | Stock left | Inconsistent reads |
|---|---|---|---|
| **Safe mode** (default) | 50 | 0 | 0 |
| Unsafe mode (locks removed) | 56 | -6 | 156 |

```sh
bin/loadgen -n 1000 -S 50          # your own flash sale
bin/auditor                        # audit the whole store
demo/demo_race.sh                  # the safe vs unsafe comparison above
```

Other checks that back this up (`tests/stress.sh`, `tests/test_robust.c`):

- Randomised flash sales with varying client counts, stock and quantities.
- The same sales with the daemon pinned to one CPU against six busy loops.
- Random workers killed with `kill -9` every ~120 ms during a sale.
- A deterministic fault-injection test where a process dies holding a lock.
- The full suite under AddressSanitizer and UBSan.

Stress testing shows no violations under adversarial scheduling. It cannot prove their absence.

## Features

**Storefront.** Search and filter, product pages with live availability, cart with reservation countdown, one-click checkout (double-submit safe), live order tracking, order history.

**Administration.** Product add, edit and soft-delete, restock and write-off, order management, user roles, sales reports with CSV export, live-tunable settings (cart hold time, gateway failure rates, delays), and a consistency audit.

**Roles.**

| Role | Can do |
|---|---|
| Guest | browse and search, register, log in |
| Customer | all of the above, plus cart, checkout, own orders |
| Staff | restock, see all orders, mark delivered, reports and export |
| Admin | everything, plus catalogue, users, system settings, audit trail |

**Security basics.** Salted SHA-512 password hashes with constant-time comparison, random 128-bit session tokens, `HttpOnly` and `SameSite=Strict` cookies, parameter escaping on every SQL value, escaped HTML output, ownership checks on orders, and an append-only audit log.

## Command-line tools

```sh
bin/storectl -u alice -P alice123 CART_ADD product_id=1 qty=2
bin/storectl -u admin -P admin123 STATS
bin/storectl -u admin -P admin123 SET_CFG name=pay_fail_pct value=30
```

All 30 operations are listed in [src/common/rbac.h](src/common/rbac.h).

## Demos

```sh
demo/demo_rbac.sh        # the same operations as guest, customer, staff and admin
demo/demo_race.sh        # flash sale, safe vs unsafe
demo/demo_deadlock.sh    # ordered locking vs cart-order locking
demo/demo_crash.sh       # kill -9 during payments, recovery, audit
```

Captured output of each is in [docs/outputs/](docs/outputs/).

## Testing and CI

```sh
tests/run_tests.sh               # integration suite (add --full for the crash-recovery scenario)
tests/stress.sh                  # stress, CPU starvation, kill -9 chaos, lock-recovery fault injection
tests/distro_test.sh debian:12   # build and test in a clean container of another distro
```

GitHub Actions runs the build with warnings as errors, the integration suite, both sanitizers, the stress run, a Debian / Fedora / Alpine container matrix and the Docker image on every push.

## Requirements

**Linux** with kernel 3.15 or newer, a C11 compiler, `make`, MariaDB (server and Connector/C headers), `libcrypt` headers, Apache 2.4 with `mod_cgi`, and `curl`, `procps`, `util-linux` and `gawk` for the scripts and tests.

| Distribution | Install packages | Verified |
|---|---|---|
| Arch, CachyOS, Manjaro | `sudo pacman -S base-devel apache mariadb mariadb-libs libxcrypt` | native |
| Debian 12, Ubuntu 24.04 | `sudo apt install build-essential pkg-config libmariadb-dev libcrypt-dev mariadb-server apache2 procps curl gawk` | container + CI |
| Fedora 42 | `sudo dnf install gcc make pkgconf-pkg-config mariadb-connector-c-devel libxcrypt-devel mariadb-server httpd procps-ng curl gawk` | container + CI |
| Alpine 3.21 | `apk add build-base linux-headers pkgconf mariadb-connector-c-dev mariadb mariadb-client apache2 bash procps coreutils curl util-linux gawk` | container + CI |

The scripts adapt to the distribution: they find `httpd` or `apache2`, `mariadbd` or `mysqld`, and Apache's module directory, and load only the modules a distro ships as shared objects. Other Linux distributions should work with the same components but are untested; on systems with AppArmor or SELinux, a MariaDB data directory in your home folder may need a policy exception.

**macOS, Windows and the BSDs** are not supported natively. The daemon relies on Linux features (open-file-description locks, parent-death signals, POSIX message queues, robust process-shared mutexes). Use the Docker image, which runs the same Linux build inside Docker Desktop's VM, or a Linux VM or WSL2.

## Project layout

```
src/common/    wire protocol, role table, logging, client helpers
src/daemon/    stored: shared-memory inventory, auth, orders, journal, ledger, queues, reports
src/workers/   payment worker, fulfilment worker, simulated payment gateway
src/cgi/       thin CGI programs behind Apache
src/tools/     storectl, loadgen, auditor
sql/           schema and demo data          conf/      daemon and Apache configuration
scripts/       database, daemon and Apache control          demo/    demo scripts
tests/         integration, stress and fault-injection tests        docs/    design notes and reports
```

## Documentation

| Document | What it covers |
|---|---|
| [docs/PROJECT_REPORT.pdf](docs/PROJECT_REPORT.pdf) | Compiled project report |
| [docs/PROJECT_REPORT.tex](docs/PROJECT_REPORT.tex) | LaTeX source for the project report |
| [docs/DESIGN.md](docs/DESIGN.md) | Architecture, the life of an order, lock hierarchy, and every design decision with its rejected alternatives |
| [docs/CONCEPTS.md](docs/CONCEPTS.md) | Where each operating-system mechanism is used, with file and function references |
| [docs/REPORT.md](docs/REPORT.md) | Project report: requirements, implementation, results and the bugs found along the way |
| [docs/VIVA.md](docs/VIVA.md) | Question-and-answer walkthrough of the design |

## Known limitations

- Single machine only. The Apache listener has no TLS; add `mod_ssl` or a reverse proxy for any real deployment.
- Payments go to a simulated gateway process, not a real provider.
- A worker killed halfway through a reservation can strand a few reserved units (held back, never oversold). The auditor flags them and `RECONCILE` or a restart repairs them.
- Product ids are capped at 1,023 by the shared-memory table size.
- File locks are advisory, so they only protect against cooperating processes.
