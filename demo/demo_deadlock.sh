#!/usr/bin/env bash
# Deadlock demo: two customers whose carts hold the same two products in opposite order
# check out at the same moment. Locking products in cart order deadlocks; locking them in
# ascending id order (the rule the daemon normally follows) cannot.
. "$(dirname "$0")/common.sh"
ulimit -n 65536

run_round() {
  $ALICE CART_ADD product_id=3 qty=1 >/dev/null; $ALICE CART_ADD product_id=4 qty=1 >/dev/null
  $BOB   CART_ADD product_id=4 qty=1 >/dev/null; $BOB   CART_ADD product_id=3 qty=1 >/dev/null
  $ALICE CHECKOUT idem=dl-a-$RANDOM >/dev/null 2>run/dl_a.err &
  $BOB   CHECKOUT idem=dl-b-$RANDOM >/dev/null 2>run/dl_b.err &
  wait
  for u in ALICE BOB; do
    $( eval echo \$$u ) CART_REMOVE product_id=3 >/dev/null 2>&1; $( eval echo \$$u ) CART_REMOVE product_id=4 >/dev/null 2>&1
  done
}

say "SAFE mode: products are locked in ascending id order"
$ADMIN SET_CFG name=unsafe_mode value=0 >/dev/null
before=$(stat lock_timeouts)
for i in 1 2 3; do run_round; done
echo "lock timeouts (deadlock suspected) during safe rounds: $(( $(stat lock_timeouts) - before ))"

say "UNSAFE mode: products are locked in cart order (alice 3,4 / bob 4,3)"
$ADMIN SET_CFG name=unsafe_mode value=1 >/dev/null
before=$(stat lock_timeouts)
for i in 1 2 3; do run_round; done
echo "lock timeouts (deadlock suspected) during unsafe rounds: $(( $(stat lock_timeouts) - before ))"
echo "(each timeout is a request that waited 2s on a lock cycle and was aborted)"
$ADMIN SET_CFG name=unsafe_mode value=0 >/dev/null
