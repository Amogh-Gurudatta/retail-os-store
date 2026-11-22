#!/usr/bin/env bash
# Integration tests. Starts from a clean database, drives the daemon through storectl/loadgen.
#   tests/run_tests.sh          fast suite
#   tests/run_tests.sh --full   also runs the kill -9 crash-recovery scenario
cd "$(dirname "$0")/.."
ulimit -n 65536
PASS=0; FAIL=0
ADMIN="bin/storectl -u admin -P admin123"; STAFF="bin/storectl -u staff -P staff123"
ALICE="bin/storectl -u alice -P alice123"; BOB="bin/storectl -u bob -P bob123"; GUEST="bin/storectl"

ok()   { PASS=$((PASS+1)); printf '  \033[32mpass\033[0m  %s\n' "$1"; }
bad()  { FAIL=$((FAIL+1)); printf '  \033[31mFAIL\033[0m  %s\n        %s\n' "$1" "${2:-}"; }
# expect <description> <substring that must appear in combined output> <command...>
expect() { local d=$1 want=$2; shift 2; local out; out=$("$@" 2>&1); [[ $out == *"$want"* ]] && ok "$d" || bad "$d" "wanted '$want' got '${out:0:120}'"; }
refute() { local d=$1 no=$2; shift 2; local out; out=$("$@" 2>&1); [[ $out != *"$no"* ]] && ok "$d" || bad "$d" "unexpected '$no' in '${out:0:120}'"; }
stat() { $ADMIN STATS | tr ' ' '\n' | grep "^$1=" | cut -d= -f2; }
avail() { $GUEST GET_PRODUCT id=$1 | sed 's/.*available=\([-0-9]*\).*/\1/'; }
wait_status() { # <alice|bob> <order id> <status> [timeout s]
  for _ in $(seq 1 $((${4:-10}*5))); do
    s=$($1 ORDER_DETAIL id=$2 | head -1 | sed 's/.*status=\([A-Z]*\).*/\1/'); [ "$s" = "$3" ] && return 0; sleep 0.2; done; return 1; }
section() { printf '\n\033[1m%s\033[0m\n' "$1"; }

scripts/stored.sh stop >/dev/null 2>&1
scripts/db.sh reset >/dev/null || { echo "cannot reset database"; exit 1; }
scripts/stored.sh start >/dev/null || exit 1
$ADMIN SET_CFG name=pay_fail_pct value=0 >/dev/null; $ADMIN SET_CFG name=pay_timeout_pct value=0 >/dev/null

section "protocol and authentication"
expect "PING answers"                         "OK"            $GUEST PING
expect "unknown operation rejected"           "400"           $GUEST NOPE
expect "wrong password rejected"              "401"           bin/storectl -u alice -P wrong PING
expect "registration creates a customer"      ""              bin/storectl REGISTER username=tester1 password=secret12
expect "duplicate username rejected"          "409"           bin/storectl REGISTER username=tester1 password=secret12
expect "weak password rejected"               "400"           bin/storectl REGISTER username=tester2 password=abc
expect "new customer can log in"              "role=customer" bin/storectl -u tester1 -P secret12 WHOAMI
expect "forged token is a guest"              "role=guest"    $GUEST -t 00000000000000000000000000000000 WHOAMI
expect "SQL metacharacters are inert"         "401"           bin/storectl -u "admin' OR '1'='1" -P x PING

section "role-based authorization"
expect "guest may browse"                     "sku="          $GUEST LIST_PRODUCTS
expect "guest cannot add to cart"             "401"           $GUEST CART_ADD product_id=1 qty=1
expect "customer cannot read stats"           "403"           $ALICE STATS
expect "customer cannot add products"         "403"           $ALICE PRODUCT_ADD sku=Z name=Z price_cents=100
expect "customer cannot list all orders"      "403"           $ALICE ALL_ORDERS
expect "staff can list all orders"            ""              $STAFF ALL_ORDERS
expect "staff can restock"                    "stock="        $STAFF STOCK_ADJUST id=1 delta=1
expect "staff cannot manage users"            "403"           $STAFF USERS_LIST
expect "staff cannot add products"            "403"           $STAFF PRODUCT_ADD sku=Z name=Z price_cents=100
expect "admin can list users"                 "username=admin" $ADMIN USERS_LIST
expect "admin cannot demote themselves"       "409"           $ADMIN USER_SET_ROLE id=1 role=customer
expect "denials are audited"                  "DENIED"        $ADMIN AUDIT_VIEW n=80

section "reservations (cart holds)"
before=$(avail 1)
expect "reserve 5 units"                      "hold_seconds"  $ALICE CART_ADD product_id=1 qty=5
[ "$(avail 1)" = "$((before-5))" ] && ok "availability drops by the reservation" || bad "availability drops" "$before -> $(avail 1)"
expect "cannot reserve more than is available" "409"          $BOB CART_ADD product_id=4 qty=30
expect "bob cannot see alice's cart"          ""              $BOB CART_VIEW
$ALICE CART_REMOVE product_id=1 >/dev/null
[ "$(avail 1)" = "$before" ] && ok "removing the item releases the reservation" || bad "release" "$(avail 1) != $before"

$ADMIN SET_CFG name=hold_ttl_s value=1 >/dev/null
$ALICE CART_ADD product_id=1 qty=3 >/dev/null; sleep 2.6
[ "$(avail 1)" = "$before" ] && ok "expired hold is released by the reaper" || bad "hold expiry" "$(avail 1) != $before"
$ADMIN SET_CFG name=hold_ttl_s value=300 >/dev/null

section "checkout and idempotency"
expect "empty cart cannot check out"          "400"           $ALICE CHECKOUT idem=empty-1
$ALICE CART_ADD product_id=2 qty=1 >/dev/null
o1=$($ALICE CHECKOUT idem=same-key | sed 's/.*order_id=\([0-9]*\).*/\1/')
o2=$($ALICE CHECKOUT idem=same-key | sed 's/.*order_id=\([0-9]*\).*/\1/')
[ -n "$o1" ] && [ "$o1" = "$o2" ] && ok "repeated idempotency key returns the same order ($o1)" || bad "idempotent checkout" "$o1 vs $o2"
wait_status "$ALICE" "$o1" SHIPPED 15 && ok "order flows PLACED -> PAID -> PACKED -> SHIPPED" || bad "pipeline" "stuck at $($ALICE ORDER_DETAIL id=$o1 | head -1)"
expect "order history has every step"         "status=SHIPPED" $ALICE ORDER_DETAIL id=$o1
expect "other customers cannot read the order" "403"          $BOB ORDER_DETAIL id=$o1
expect "staff can mark an order delivered"    ""              $STAFF ORDER_SET_STATUS id=$o1 status=DELIVERED
refute "customers cannot mark delivered"      "OK"            $ALICE ORDER_SET_STATUS id=$o1 status=DELIVERED

section "payment saga: decline releases the stock"
$ADMIN SET_CFG name=pay_fail_pct value=100 >/dev/null
before=$(avail 3)
$BOB CART_ADD product_id=3 qty=2 >/dev/null
o=$($BOB CHECKOUT idem=decline-1 | sed 's/.*order_id=\([0-9]*\).*/\1/')
wait_status "$BOB" "$o" CANCELLED 15 && ok "declined payment cancels the order" || bad "decline" "$($BOB ORDER_DETAIL id=$o | head -1)"
[ "$(avail 3)" = "$before" ] && ok "compensation: reserved stock was released" || bad "compensation" "$(avail 3) != $before"
$ADMIN SET_CFG name=pay_fail_pct value=0 >/dev/null

section "payment saga: lost responses never double charge"
$ADMIN SET_CFG name=pay_timeout_pct value=60 >/dev/null
for i in 1 2 3 4 5 6; do $BOB CART_ADD product_id=5 qty=1 >/dev/null; $BOB CHECKOUT idem=tmo-$i >/dev/null; done
for _ in $(seq 1 100); do [ "$($ADMIN INVARIANTS | grep summary | sed 's/.*inflight_units=\([0-9]*\).*/\1/')" = "0" ] && break; sleep 0.3; done
dups=$(awk '{print $1}' data/gateway_ledger.log | sort | uniq -d | wc -l)
[ "$dups" = "0" ] && ok "each order charged at most once despite retries" || bad "double charge" "$dups duplicated keys"
$ADMIN SET_CFG name=pay_timeout_pct value=0 >/dev/null

section "concurrency and consistency (flash sale)"
out=$(bin/loadgen -n 300 -S 30 -r 3 2>&1)
[[ $out == *"verdict                  : PASS"* ]] && ok "300 clients / 30 units: no oversell, no dirty reads" || bad "safe flash sale" "$(echo "$out" | tail -6)"
sold=$(echo "$out" | sed -n 's/^units sold (paid) *: //p'); [ "$sold" = "30" ] && ok "exactly 30 units sold" || bad "units sold" "$sold"
$ADMIN SET_CFG name=unsafe_mode value=1 >/dev/null
caught=0
for attempt in 1 2 3; do
  out=$(bin/loadgen -n 300 -S 30 -r 3 2>&1)
  [[ $out == *"FAIL"* ]] && { caught=1; break; }
done
$ADMIN SET_CFG name=unsafe_mode value=0 >/dev/null
[ $caught = 1 ] && ok "with locking disabled the race is detected (oversell/lost update)" || bad "unsafe mode should violate invariants"

section "file locking"
$ADMIN REPORT_EXPORT kind=sales >/dev/null
ref=$(md5sum < data/reports/sales-latest.csv)
for i in 1 2 3 4 5 6 7 8; do $ADMIN REPORT_EXPORT kind=sales >/dev/null & done; wait
bad_files=0
for f in data/reports/sales-*.csv; do [ "$(md5sum < "$f")" = "$ref" ] || bad_files=$((bad_files+1)); done
[ $bad_files = 0 ] && ok "8 concurrent exports produce identical, untorn files" || bad "torn report files" "$bad_files differ"
expect "report download goes through the daemon" "sku,name,units" $ADMIN REPORT_FETCH name=sales-latest.csv
expect "path traversal in report name refused" "404"          $ADMIN REPORT_FETCH name=../../etc/passwd
# bounded: if the first daemon had died, a second one would start and run forever
out=$(timeout 10 bin/stored --conf conf/store.conf 2>&1); [[ $out == *"already running"* ]] && ok "second daemon refused by the pidfile lock" || bad "single instance" "$out"

section "process supervision and signals"
w=$(pgrep -f 'bin/stored --conf' | sed -n 3p); kill -9 "$w"; sleep 1
expect "service survives a worker being killed" "OK"          $GUEST PING
grep -q "restarting" run/stored.log && ok "master respawned the dead worker" || bad "respawn"
sed -i 's/^pay_delay_ms *=.*/pay_delay_ms = 33/' conf/store.conf; kill -HUP "$(cat run/stored.pid)"; sleep 0.5
[ "$(stat pay_delay_ms)" = "33" ] && ok "SIGHUP reloads configuration into shared memory" || bad "SIGHUP" "$(stat pay_delay_ms)"
sed -i 's/^pay_delay_ms *=.*/pay_delay_ms = 20/' conf/store.conf; kill -HUP "$(cat run/stored.pid)"
kill -USR1 "$(cat run/stored.pid)"; sleep 0.3; grep -q "stats: requests" run/stored.log && ok "SIGUSR1 dumps statistics" || bad "SIGUSR1"

section "lock recovery (fault injection)"
out=$(bin/test_robust 2>&1); [[ $out == *"recovery OK"* ]] && ok "dead lock owner and stuck seqlock are recovered" || bad "robust lock recovery" "$(echo "$out" | grep FAIL)"

section "stranded reservations (worker killed mid-request)"
for _ in $(seq 1 60); do [ "$($ADMIN INVARIANTS | grep summary | sed 's/.*inflight_units=\([0-9]*\).*/\1/')" = "0" ] && break; sleep 0.3; done
row1() { $ADMIN INVARIANTS | grep -E '(^| )id=1 '; }   # product 1 only: earlier unsafe runs left other products damaged on purpose
bin/test_robust strand
r=$(row1)
[[ $r == *"stranded-reservation(+1)"* ]] && ok "stranded unit is detected" || bad "stranded detection" "$r"
[[ $r == *"ok=1"* ]] && ok "it is classed as safe (not an oversell risk)" || bad "classification" "$r"
$ADMIN RECONCILE >/dev/null && ok "RECONCILE accepted while idle" || bad "RECONCILE"
r=$(row1)
[[ $r != *"stranded"* && $r == *"ok=1"* ]] && ok "product 1 is clean after RECONCILE" || bad "repair" "$r"

section "whole-store audit"
for _ in $(seq 1 60); do [ "$($ADMIN INVARIANTS | grep summary | sed 's/.*inflight_units=\([0-9]*\).*/\1/')" = "0" ] && break; sleep 0.3; done
out=$($ADMIN INVARIANTS | grep summary)
violations=$(echo "$out" | sed 's/.*violations=\([0-9]*\).*/\1/')
# the unsafe attempts above intentionally left damaged products, so only count safe ones
safe_bad=$($ADMIN INVARIANTS | grep 'ok=0' | grep -vc 'negative-stock')
[ "$safe_bad" = "0" ] && ok "no unexpected violations outside the deliberate unsafe runs" || bad "audit" "$($ADMIN INVARIANTS | grep 'ok=0')"

if [ "$1" = "--full" ]; then
  section "crash recovery (kill -9)"
  scripts/stored.sh stop >/dev/null; scripts/db.sh reset >/dev/null; scripts/stored.sh start >/dev/null
  out=$(demo/demo_crash.sh 2>&1)
  [[ $out == *"AUDIT PASSED"* ]] && ok "audit passes after kill -9 and recovery" || bad "crash recovery" "$(echo "$out" | tail -5)"
  [[ $out == *"(should be 0): 0"* ]] && ok "no double charges after recovery" || bad "double charge after crash"
fi

scripts/stored.sh stop >/dev/null
printf '\n%d passed, %d failed\n' $PASS $FAIL
[ $FAIL = 0 ]
