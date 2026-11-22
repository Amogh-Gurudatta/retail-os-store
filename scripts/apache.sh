#!/usr/bin/env bash
# Run Apache (httpd) unprivileged on 127.0.0.1:8080 with the project's CGI programs.
#   scripts/apache.sh start | stop | status
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; cd "$ROOT"
CONF=run/httpd.conf; PIDF=run/httpd.pid
export PATH="$PATH:/usr/sbin:/sbin:/usr/local/sbin"
first() { for c in "$@"; do command -v "$c" && return 0; done; return 1; }
HTTPD=$(first httpd apache2) || { echo "Apache not found (install apache / httpd / apache2)" >&2; exit 1; }
# the module directory and mime.types location differ per distro
MODDIR=""; for d in /usr/lib/httpd/modules /usr/lib64/httpd/modules /usr/lib/apache2/modules /usr/lib/apache2 /usr/libexec/apache2; do
  [ -f "$d/mod_cgi.so" ] && MODDIR=$d && break; done
[ -n "$MODDIR" ] || { echo "mod_cgi.so not found; install the Apache CGI module" >&2; exit 1; }
MIME=""; for f in /etc/httpd/conf/mime.types /etc/apache2/mime.types /etc/mime.types /etc/httpd/mime.types; do
  [ -f "$f" ] && MIME=$f && break; done
[ -n "$MIME" ] || { echo "mime.types not found" >&2; exit 1; }
# load each needed module as a shared object when the distro ships one; otherwise it is built in
LOADMODULES=""
for m in mpm_prefork authz_core unixd log_config mime dir alias env headers cgi; do
  [ -f "$MODDIR/mod_$m.so" ] && LOADMODULES="${LOADMODULES}LoadModule ${m}_module $MODDIR/mod_$m.so\n"
done
alive() { [ -f "$PIDF" ] && kill -0 "$(cat $PIDF)" 2>/dev/null; }
case "${1:-}" in
  start)
    alive && { echo "apache already running (pid $(cat $PIDF))"; exit 0; }
    mkdir -p run
    sed -e "s|@ROOT@|$ROOT|g" -e "s|@MODDIR@|$MODDIR|g" -e "s|@MIME@|$MIME|g" -e "s|@LOADMODULES@|$LOADMODULES|" -e "s|@LISTEN@|${STORE_LISTEN:-127.0.0.1:8080}|g" conf/httpd-store.conf.in > "$CONF"
    "$HTTPD" -f "$ROOT/$CONF" -k start
    for _ in $(seq 1 30); do alive && { echo "apache up: http://127.0.0.1:8080/"; exit 0; }; sleep 0.2; done
    echo "apache failed to start, see run/httpd-error.log" >&2; tail -5 run/httpd-error.log >&2; exit 1 ;;
  stop)
    alive || { echo "apache not running"; exit 0; }
    "$HTTPD" -f "$ROOT/$CONF" -k stop; sleep 1; echo "apache stopped" ;;
  status) alive && echo "running (pid $(cat $PIDF))" || echo "stopped" ;;
  *) echo "usage: $0 start|stop|status"; exit 1 ;;
esac
