#!/usr/bin/env bash
# Crash-recovery demo: kill -9 the daemon while orders are mid-payment, restart it,
# and show that the journal + gateway ledger bring the system back to a consistent state.
cd "$(dirname "$0")/.."
ADMIN="bin/storectl -u admin -P admin123"
ulimit -n 65536

scripts/stored.sh start >/dev/null
echo "== 1. start a flash sale with a slow, flaky payment gateway"
bin/loadgen -n 300 -S 300 -r 0 -d 150 -f 10 -t 25 >run/crash_loadgen.log 2>&1 &
LG=$!

echo "== 2. wait until many orders are in flight"
for _ in $(seq 1 100); do
  placed=$($ADMIN STATS 2>/dev/null | tr ' ' '\n' | grep '^orders_placed=' | cut -d= -f2)
  paid=$($ADMIN STATS 2>/dev/null | tr ' ' '\n' | grep '^orders_paid=' | cut -d= -f2)
  [ -n "$placed" ] && [ "$placed" -ge 250 ] && [ $((placed - paid)) -ge 40 ] && break
  sleep 0.1
done
echo "   orders placed=$placed paid=$paid (so $((placed - paid)) are mid-pipeline)"

echo "== 3. kill -9 the daemon master (no chance to clean up)"
kill -9 "$(cat run/stored.pid)"
sleep 1
kill $LG 2>/dev/null; wait $LG 2>/dev/null
echo "   surviving daemon processes: $(pgrep -fc 'bin/(stored|payment_worker|fulfilment_worker|gateway)' || true) (children exit via PDEATHSIG)"
echo "   journal records written so far: $(wc -l < data/wal.log)"

echo "== 4. restart: the daemon replays the journal and reconciles with the gateway ledger"
rm -f run/stored.pid
scripts/stored.sh start >/dev/null
grep -E "recovery|RECOVER" run/stored.log | tail -3

echo "== 5. let the pipeline drain, then audit"
for _ in $(seq 1 120); do
  inflight=$($ADMIN INVARIANTS 2>/dev/null | grep summary | sed 's/.*inflight_units=\([0-9]*\).*/\1/')
  [ "${inflight:-1}" = "0" ] && break
  sleep 0.5
done
for _ in $(seq 1 20); do
  audit_out=$(bin/auditor 2>&1)
  [[ $audit_out == *"AUDIT PASSED"* ]] && break
  sleep 0.25
done
echo "$audit_out" | tail -3
echo "== double charges in the gateway ledger (should be 0): $(awk '{print $1}' data/gateway_ledger.log | sort | uniq -d | wc -l)"
