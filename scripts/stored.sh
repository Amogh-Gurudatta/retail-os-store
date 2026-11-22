#!/usr/bin/env bash
# Start/stop the store daemon.  scripts/stored.sh start [--unsafe] | stop | status
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
PIDF=run/stored.pid
alive() { [ -f "$PIDF" ] && kill -0 "$(cat $PIDF)" 2>/dev/null; }
case "${1:-}" in
  start)
    shift
    alive && { echo "stored already running (pid $(cat $PIDF))"; exit 0; }
    scripts/db.sh start >/dev/null
    mkdir -p run data
    ulimit -n 65536 2>/dev/null || true
    rm -f run/stored.sock run/stored.pid     # leftovers from a crash (kill -9) must not look like a live daemon
    nohup bin/stored --conf conf/store.conf "$@" >>run/stored.log 2>&1 &
    for _ in $(seq 1 80); do
      alive && bin/storectl PING >/dev/null 2>&1 && { echo "stored up (pid $(cat $PIDF))"; exit 0; }
      sleep 0.25
    done
    echo "stored failed to start, see run/stored.log" >&2; tail -5 run/stored.log >&2; exit 1 ;;
  stop)
    alive || { echo "stored not running"; exit 0; }
    kill -TERM "$(cat $PIDF)"
    for _ in $(seq 1 60); do alive || break; sleep 0.25; done
    alive && { echo "forcing"; kill -KILL "$(cat $PIDF)"; } || echo "stored stopped" ;;
  status) alive && echo "running (pid $(cat $PIDF))" || echo "stopped" ;;
  *) echo "usage: $0 start [--unsafe] | stop | status"; exit 1 ;;
esac
