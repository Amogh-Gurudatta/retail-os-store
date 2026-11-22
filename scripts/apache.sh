#!/usr/bin/env bash
# Run Apache (httpd) unprivileged on 127.0.0.1:8080 with the project's CGI programs.
#   scripts/apache.sh start | stop | status
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
CONF=run/httpd.conf; PIDF=run/httpd.pid
alive() { [ -f "$PIDF" ] && kill -0 "$(cat $PIDF)" 2>/dev/null; }
case "${1:-}" in
  start)
    alive && { echo "apache already running (pid $(cat $PIDF))"; exit 0; }
    mkdir -p run
    sed "s|@ROOT@|$ROOT|g" conf/httpd-store.conf.in > "$CONF"
    httpd -f "$ROOT/$CONF" -k start
    for _ in $(seq 1 30); do alive && { echo "apache up: http://127.0.0.1:8080/"; exit 0; }; sleep 0.2; done
    echo "apache failed to start, see run/httpd-error.log" >&2; tail -5 run/httpd-error.log >&2; exit 1 ;;
  stop)
    alive || { echo "apache not running"; exit 0; }
    httpd -f "$ROOT/$CONF" -k stop; sleep 1; echo "apache stopped" ;;
  status) alive && echo "running (pid $(cat $PIDF))" || echo "stopped" ;;
  *) echo "usage: $0 start|stop|status"; exit 1 ;;
esac
