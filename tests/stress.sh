#!/usr/bin/env bash
# Concurrency stress and fault injection. Needs the daemon running (scripts/stored.sh start).
#   tests/stress.sh [rounds]     default 20 randomised flash sales, then CPU-starved rounds, then worker-kill chaos
cd "$(dirname "$0")/.."
ulimit -n 65536
R=${1:-20}; bad=0
verdict() { [[ $1 == *"verdict                  : PASS"* ]]; }

echo "== 1. $R randomised flash sales (clients, stock and quantity vary)"
for i in $(seq 1 "$R"); do
  out=$(bin/loadgen -n $((100 + RANDOM % 500)) -S $((10 + RANDOM % 80)) -q $((1 + RANDOM % 3)) -r 3 2>&1)
  verdict "$out" || { bad=$((bad+1)); echo "$out" | tail -9; }
done

echo "== 2. daemon pinned to one CPU with 6 busy-loop competitors (forces preemption inside critical sections)"
HOGS=(); for _ in 1 2 3 4 5 6; do (while :; do :; done) & HOGS+=($!); done
master=$(cat run/stored.pid); for p in $master $(pgrep -P "$master"); do taskset -cp 0 "$p" >/dev/null 2>&1; done
for i in $(seq 1 $((R / 2))); do
  out=$(bin/loadgen -n $((100 + RANDOM % 300)) -S $((10 + RANDOM % 60)) -r 3 2>&1)
  verdict "$out" || { bad=$((bad+1)); echo "$out" | tail -9; }
done
kill "${HOGS[@]}" 2>/dev/null

echo "== 3. kill -9 a random worker every ~120 ms during flash sales"
for i in 1 2 3 4 5; do
  ( for _ in $(seq 1 14); do sleep 0.12; w=$(pgrep -P "$master" -f 'bin/stored' | shuf -n1); [ -n "$w" ] && kill -9 "$w" 2>/dev/null; done ) & K=$!
  out=$(bin/loadgen -n 300 -S 40 -r 0 2>&1); wait $K 2>/dev/null
  verdict "$out" || { bad=$((bad+1)); echo "$out" | tail -9; }
done
echo "   waiting for the pipeline to drain, then repairing any stranded reservations with RECONCILE"
for _ in $(seq 1 100); do
  [ "$(bin/storectl -u admin -P admin123 INVARIANTS | grep summary | sed 's/.*inflight_units=\([0-9]*\).*/\1/')" = "0" ] && break; sleep 0.3
done
bin/auditor -q -l >/dev/null || { echo "   hard violation after chaos"; bad=$((bad+1)); }
for _ in $(seq 1 20); do bin/storectl -u admin -P admin123 RECONCILE >/dev/null 2>&1 && break; sleep 0.5; done

echo "== 4. deterministic lock-recovery fault injection"
bin/test_robust || bad=$((bad+1))

echo "== final audit"
bin/auditor | tail -1; bin/auditor -q >/dev/null || bad=$((bad+1))
bin/storectl -u admin -P admin123 STATS | tr ' ' '\n' | grep -E "^(lock_contended|lock_recovered|lock_timeouts)="
[ $bad = 0 ] && echo "STRESS PASSED" || echo "STRESS FAILED ($bad)"
[ $bad = 0 ]
