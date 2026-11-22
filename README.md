# Online Retail Store Management System

[![CI](https://github.com/Amogh-Gurudatta/retail-os-store/actions/workflows/ci.yml/badge.svg)](https://github.com/Amogh-Gurudatta/retail-os-store/actions/workflows/ci.yml)
![Language: C11](https://img.shields.io/badge/language-C11-00599C?logo=c&logoColor=white)
![Platform: Linux](https://img.shields.io/badge/platform-Linux-FCC624?logo=linux&logoColor=black)
![Database: MariaDB](https://img.shields.io/badge/database-MariaDB-003545?logo=mariadb&logoColor=white)
![Web server: Apache](https://img.shields.io/badge/web%20server-Apache%202.4-D22128?logo=apache&logoColor=white)
![Docker](https://img.shields.io/badge/docker-supported-2496ED?logo=docker&logoColor=white)
![Tested on: Arch, Debian, Ubuntu, Fedora, Alpine](https://img.shields.io/badge/tested%20on-Arch%20%7C%20Debian%20%7C%20Ubuntu%20%7C%20Fedora%20%7C%20Alpine-informational)
![Sanitizers: ASan, UBSan](https://img.shields.io/badge/sanitizers-ASan%20%7C%20UBSan%20clean-brightgreen)
![Last commit](https://img.shields.io/github/last-commit/Amogh-Gurudatta/retail-os-store)
![Repo size](https://img.shields.io/github/repo-size/Amogh-Gurudatta/retail-os-store)

A retail store written in C on Linux with MariaDB (MySQL-compatible) and Apache. It manages inventory, customers, orders, payments and reports, and is built around a multi-process daemon that demonstrates the operating-systems concepts of the lab: role-based authorization, file locking, concurrency control, data consistency, sockets and inter-process communication.

What makes it more than a CRUD shop:

- **Concurrency-safe stock engine.** Inventory lives in shared memory behind per-product robust mutexes, with seqlock reads and time-limited cart reservations. A built-in load generator and auditor prove there is no overselling.
- **Order pipeline across processes.** Message queues, pipes and a simulated payment gateway with idempotent charges, a compensating cancel step, and a write-ahead journal.
- **Crash recovery.** `kill -9` the daemon mid-payment; on restart it reconciles with the gateway's ledger and the audit still passes.
- **A switchable "unsafe mode"** that removes the locking so each concurrency failure can be seen, not just described.

## Requirements

**Platform: Linux.** The daemon uses Linux-specific features (open-file-description locks, `PR_SET_PDEATHSIG`, POSIX message queues, robust process-shared mutexes, `accept4`, `getrandom`), so it needs a Linux kernel 3.15 or newer, glibc or musl, and a C11 compiler.

You need: a C toolchain (`gcc`, `make`), the MariaDB client library headers (Connector/C) and `libcrypt` headers, a MariaDB server, Apache 2.4 with `mod_cgi`, and `curl`, `procps` (`pgrep`), `util-linux` and `gawk` for the scripts and tests. The database and Apache run as your own user under `run/`, so nothing is configured system-wide beyond installing the packages.

### Tested distributions

| Distribution | Install packages | Status |
|---|---|---|
| Arch / CachyOS / Manjaro | `sudo pacman -S base-devel apache mariadb mariadb-libs libxcrypt` | native; 50 checks + stress + sanitizers |
| Debian 12 | `sudo apt install build-essential pkg-config libmariadb-dev libcrypt-dev mariadb-server apache2 procps curl gawk` | container; 50 checks + Apache login |
| Ubuntu 24.04 | same as Debian | container; 50 checks + Apache login |
| Fedora 42 | `sudo dnf install gcc make pkgconf-pkg-config mariadb-connector-c-devel libxcrypt-devel mariadb-server httpd procps-ng curl gawk` | container; 50 checks + Apache login |
| Alpine 3.21 (musl) | `apk add build-base linux-headers pkgconf mariadb-connector-c-dev mariadb mariadb-client apache2 bash procps coreutils curl util-linux gawk` | container; 50 checks + Apache login |

"Container" means built and tested inside a clean image as an unprivileged user with `tests/distro_test.sh <image>` (needs Docker on the host). Containers share the host kernel, so older kernels were not exercised.

The scripts adapt to the distro: they look for `httpd` or `apache2`, `mariadbd` or `mysqld`, find Apache's module directory and `mime.types`, and load only the modules the distro ships as shared objects (Debian builds some in).

### Other Linux distributions (not tested)

These should work with the same components; package names are the part most likely to differ.

| Distribution | Likely packages |
|---|---|
| openSUSE | `gcc make pkg-config libmariadb-devel libxcrypt-devel mariadb apache2 procps curl gawk` |
| RHEL, Rocky, AlmaLinux | `dnf` packages as for Fedora (the MariaDB and Apache packages are in AppStream) |
| Gentoo, Void, NixOS and others | MariaDB Connector/C with headers, MariaDB server, Apache httpd with `mod_cgi`, libxcrypt |

Things to watch on distributions with mandatory access control: Ubuntu's AppArmor profile for `mariadbd` or SELinux on RHEL-family systems may block a MariaDB instance whose data directory is in your home folder; switch the profile to complain mode or point `scripts/db.sh` at an allowed path.

### macOS, Windows and the BSDs

| OS | Native? | How to run it |
|---|---|---|
| macOS | No. macOS lacks POSIX message queues, robust and process-shared mutexes, open-file-description locks and `PR_SET_PDEATHSIG`. | Run the Docker image below (Docker Desktop), or a Linux VM (Lima, UTM, Multipass) |
| Windows | No. | Docker Desktop, or WSL2 with any distribution above (keep the project inside the Linux filesystem, not under `/mnt/c`). Not tested. |
| FreeBSD, OpenBSD, NetBSD | No. These need a port (different process-death, file-lock and queue APIs). | Linux VM or Docker |

**Docker (any host that runs Linux containers):**

```
docker build -t retail-os-store .
docker run --rm -p 8080:8080 retail-os-store     # then open http://localhost:8080
```
The container runs MariaDB, the daemon and Apache together as an unprivileged user and shuts down cleanly on `docker stop`. The image was built and checked on a Linux host (catalogue, login, audit); Docker Desktop on macOS or Windows uses the same Linux image inside a VM.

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
