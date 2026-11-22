#!/usr/bin/env bash
# Container entry point: database, daemon, web server, then follow the logs.
set -euo pipefail
cd "$(dirname "$0")/.."
scripts/db.sh init
scripts/stored.sh start
scripts/apache.sh start
echo "store ready: http://localhost:8080  (admin/admin123, staff/staff123, alice/alice123)"
trap 'scripts/apache.sh stop; scripts/stored.sh stop; scripts/db.sh stop; exit 0' TERM INT
tail -F run/stored.log run/httpd-error.log &
wait $!
