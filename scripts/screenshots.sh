#!/usr/bin/env bash
# Capture report screenshots: fetches pages as logged-in users with curl, inlines the stylesheet and
# renders them with headless Chrome. Needs the stack running (stored + apache) and google-chrome-stable.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=docs/screenshots; TMP=$(mktemp -d); mkdir -p "$OUT"
B=http://127.0.0.1:8080/cgi-bin
login() { curl -s -c "$TMP/$1.jar" -d "action=login&username=$1&password=$2" $B/login.cgi -o /dev/null; }
page() { # <user> <url> <name> [width] [height]
  curl -s -b "$TMP/$1.jar" "$2" | python3 -c "
import sys; css=open('www/style.css').read(); html=sys.stdin.read()
print(html.replace('<link rel=\"stylesheet\" href=\"/style.css\">','<style>'+css+'</style>').replace('<meta http-equiv=\"refresh\" content=\"2\">',''))" > "$TMP/$3.html"
  google-chrome-stable --headless=new --no-sandbox --disable-gpu --hide-scrollbars \
    --screenshot="$PWD/$OUT/$3.png" --window-size="${4:-1200},${5:-800}" "file://$TMP/$3.html" >/dev/null 2>&1
  echo "  $OUT/$3.png"; }

ADMIN="bin/storectl -u admin -P admin123"; ALICE="bin/storectl -u alice -P alice123"
$ADMIN SET_CFG name=pay_fail_pct value=0 >/dev/null; $ADMIN SET_CFG name=pay_timeout_pct value=0 >/dev/null
$ALICE CART_ADD product_id=2 qty=1 >/dev/null; $ALICE CART_ADD product_id=8 qty=2 >/dev/null
login alice alice123; login admin admin123; login staff staff123
$ALICE CART_ADD product_id=1 qty=1 >/dev/null
page alice "$B/catalog.cgi" 01-catalog 1200 900
page alice "$B/cart.cgi" 02-cart 1200 600
IDEM=$(curl -s -b "$TMP/alice.jar" $B/cart.cgi | grep -o 'name="idem" value="[a-f0-9]*"' | cut -d'"' -f4)
LOC=$(curl -s -b "$TMP/alice.jar" -d "idem=$IDEM" $B/checkout.cgi -D - -o /dev/null | grep -i '^location' | tr -d '\r' | awk '{print $2}')
sleep 3
page alice "http://127.0.0.1:8080${LOC%%&*}" 03-order-tracking 1200 700
page admin "$B/admin.cgi?t=products" 04-admin-inventory 1300 800
page admin "$B/admin.cgi?t=orders" 05-admin-orders 1200 700
$ADMIN REPORT_EXPORT kind=sales >/dev/null
page admin "$B/reports.cgi" 06-reports 1200 1000
page admin "$B/admin.cgi?t=system&audit=1" 07-admin-system 1200 1400
page alice "$B/admin.cgi?t=system" 08-denied-for-customer 1200 400
rm -rf "$TMP"
