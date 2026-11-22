#!/usr/bin/env bash
# Build and test the project inside a clean container of another distribution.
#   tests/distro_test.sh debian:12 | ubuntu:24.04 | fedora:42 | alpine:3.21
# Needs Docker on the host. Installs the distro's packages, builds as an unprivileged user,
# then runs tests/run_tests.sh (the daemon, MariaDB and Apache all run inside the container).
set -euo pipefail
IMAGE=${1:?usage: $0 <docker image>}
cd "$(dirname "$0")/.."
SRC=$(mktemp -d); trap 'rm -rf "$SRC"' EXIT
git ls-files -co --exclude-standard | tar -cf - -T - | tar -xf - -C "$SRC"

case "$IMAGE" in
  debian:*|ubuntu:*) INSTALL='export DEBIAN_FRONTEND=noninteractive; apt-get update -qq && apt-get install -y -qq build-essential pkg-config libmariadb-dev libcrypt-dev mariadb-server apache2 procps curl util-linux gawk coreutils >/dev/null' ;;
  fedora:*)          INSTALL='dnf install -y -q gcc make pkgconf-pkg-config mariadb-connector-c-devel libxcrypt-devel mariadb-server httpd procps-ng curl util-linux gawk findutils diffutils shadow-utils >/dev/null' ;;
  alpine:*)          INSTALL='apk add --no-cache -q build-base linux-headers pkgconf mariadb-connector-c-dev mariadb mariadb-client apache2 bash procps coreutils curl util-linux gawk shadow >/dev/null' ;;
  *) echo "unsupported image $IMAGE" >&2; exit 2 ;;
esac

docker run --rm -e QUICK="${QUICK:-}" -v "$SRC":/src:ro "$IMAGE" sh -c "
  set -e
  $INSTALL
  useradd -m dev 2>/dev/null || adduser -D dev
  mkdir -p /home/dev/app && cp -r /src/. /home/dev/app/ && chown -R dev /home/dev
  . /etc/os-release; echo \"== \$PRETTY_NAME  kernel \$(uname -r)  gcc \$(gcc -dumpversion)\"
  su dev -s /bin/bash -c 'cd /home/dev/app && make -j4 2>&1 | grep -E \"error|warning\" ; echo build-done; scripts/db.sh init >/dev/null && echo db-ok; [ -n \"\$QUICK\" ] || tests/run_tests.sh 2>&1 | sed \"s/\\x1b\\[[0-9;]*m//g\" | grep -E \"FAIL|passed|wanted|got\"; scripts/db.sh start >/dev/null; scripts/stored.sh start >/dev/null; scripts/apache.sh start || true; curl -s -o /dev/null -w \"apache catalogue: HTTP %{http_code}\\n\" http://127.0.0.1:8080/cgi-bin/catalog.cgi; curl -s -c /tmp/j -o /dev/null -w \"apache login:     HTTP %{http_code}\\n\" -d \"action=login&username=alice&password=alice123\" http://127.0.0.1:8080/cgi-bin/login.cgi; curl -s -b /tmp/j http://127.0.0.1:8080/cgi-bin/catalog.cgi | grep -o \"customer</span> alice\" | head -1; tail -3 run/httpd-error.log 2>/dev/null; true'
"
