#!/usr/bin/env bash
# Private MariaDB instance living under run/ (no system-wide changes, no TCP).
#   scripts/db.sh init    first-time setup: data dir, schema, seed data, app user
#   scripts/db.sh start|stop|status|reset
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
RUN="$ROOT/run"; DATA="$RUN/mysql"; SOCK="$RUN/mysql.sock"; PIDF="$RUN/mysqld.pid"
mkdir -p "$RUN"

root_sql() { mariadb --socket="$SOCK" -uroot "$@"; }

start() {
  if [ -S "$SOCK" ] && root_sql -e 'select 1' >/dev/null 2>&1; then echo "mariadb already running"; return; fi
  nohup mariadbd --no-defaults --datadir="$DATA" --socket="$SOCK" --pid-file="$PIDF" \
        --skip-networking --innodb-flush-log-at-trx-commit=2 --max-connections=400 \
        >"$RUN/mysqld.log" 2>&1 &
  for _ in $(seq 1 60); do root_sql -e 'select 1' >/dev/null 2>&1 && { echo "mariadb up"; return; }; sleep 0.5; done
  echo "mariadb failed to start, see $RUN/mysqld.log" >&2; exit 1
}

stop() {
  if [ -f "$PIDF" ]; then kill "$(cat "$PIDF")" 2>/dev/null || true
    for _ in $(seq 1 40); do [ -S "$SOCK" ] || break; sleep 0.25; done; fi
  echo "mariadb stopped"
}

load() {
  root_sql <"$ROOT/sql/schema.sql"
  root_sql <"$ROOT/sql/seed.sql"
  root_sql -e "CREATE USER IF NOT EXISTS 'retail'@'localhost' IDENTIFIED BY 'retail';
               GRANT ALL ON retail.* TO 'retail'@'localhost'; FLUSH PRIVILEGES;"
}

case "${1:-}" in
  init)
    [ -d "$DATA/mysql" ] || mariadb-install-db --no-defaults --datadir="$DATA" --auth-root-authentication-method=normal >"$RUN/install.log" 2>&1
    start; load; echo "database initialised" ;;
  start) start ;;
  stop) stop ;;
  status) root_sql -e 'select count(*) as products from retail.products' ;;
  reset)
    if [ -f "$RUN/stored.pid" ] && kill -0 "$(cat "$RUN/stored.pid" 2>/dev/null)" 2>/dev/null; then
      echo "stored is running: stop it first (scripts/stop.sh), then reset" >&2; exit 1; fi
    start; load; rm -f "$ROOT"/data/wal.log "$ROOT"/data/gateway_ledger.log "$ROOT"/data/audit.log "$ROOT"/data/reports/*
    echo "database and journals reset to seed state" ;;
  *) echo "usage: $0 init|start|stop|status|reset"; exit 1 ;;
esac
