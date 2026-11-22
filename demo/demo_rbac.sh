#!/usr/bin/env bash
# Role-based authorization demo: the same operations as guest, customer, staff and admin.
. "$(dirname "$0")/common.sh"
STAFF="bin/storectl -u staff -P staff123"
# as <label> <client command> <OP> [k=v ...]
as() { local label=$1 pre=$2 op=$3; shift 3
       printf '%-9s %-16s -> ' "$label" "$op"
       out=$($pre "$op" "$@" 2>&1 | head -1 | cut -c1-90); echo "${out:-ok}"; }

say "Guest (not logged in)"
as guest bin/storectl LIST_PRODUCTS
as guest bin/storectl CART_ADD product_id=1 qty=1
as guest bin/storectl STATS

say "Customer alice"
as customer "$ALICE" CART_VIEW
as customer "$ALICE" ALL_ORDERS
as customer "$ALICE" PRODUCT_ADD sku=X name=X price_cents=100
as customer "$ALICE" STATS

say "Ownership check: alice reads bob's order"
$BOB CART_ADD product_id=1 qty=1 >/dev/null
id=$($BOB CHECKOUT idem=rbac-$RANDOM | sed 's/.*order_id=\([0-9]*\).*/\1/')
echo "bob placed order $id"
as alice "$ALICE" ORDER_DETAIL id=$id
as bob "$BOB" ORDER_DETAIL id=$id

say "Staff"
as staff "$STAFF" ALL_ORDERS limit=1
as staff "$STAFF" STOCK_ADJUST id=1 delta=5
as staff "$STAFF" PRODUCT_ADD sku=X name=X price_cents=100
as staff "$STAFF" USERS_LIST
as staff "$STAFF" STATS

say "Admin"
as admin "$ADMIN" USERS_LIST
as admin "$ADMIN" STATS
as admin "$ADMIN" USER_SET_ROLE id=1 role=customer

say "Every denial lands in the audit trail"
$ADMIN AUDIT_VIEW n=60 | grep DENIED | tail -8
