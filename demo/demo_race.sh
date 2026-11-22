#!/usr/bin/env bash
# Race-condition demo: 500 customers fight over 50 units, first with the real locking, then without.
. "$(dirname "$0")/common.sh"
ulimit -n 65536

say "SAFE: process-shared robust mutexes + seqlock reads"
$ADMIN SET_CFG name=unsafe_mode value=0 >/dev/null
bin/loadgen -n 500 -S 50 -r 4 | sed -n '/flash sale result/,$p'

say "UNSAFE: locks removed (check-then-act race, torn reads)"
$ADMIN SET_CFG name=unsafe_mode value=1 >/dev/null
bin/loadgen -n 500 -S 50 -r 4 | sed -n '/flash sale result/,$p'
$ADMIN SET_CFG name=unsafe_mode value=0 >/dev/null
echo
echo "Leftover unsafe-run products show up in the audit; reset with: scripts/stored.sh stop && scripts/db.sh reset"
