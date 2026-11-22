#ifndef RBAC_H
#define RBAC_H

typedef enum { ROLE_GUEST = 0, ROLE_CUSTOMER = 1, ROLE_STAFF = 2, ROLE_ADMIN = 3 } role_t;

#define R_G (1u << ROLE_GUEST)
#define R_C (1u << ROLE_CUSTOMER)
#define R_S (1u << ROLE_STAFF)
#define R_A (1u << ROLE_ADMIN)
#define R_ALL (R_G | R_C | R_S | R_A)

/* X(enum, wire name, roles allowed to invoke it) -- the single permission table */
#define OP_TABLE(X)                                    \
    X(OP_PING,            "PING",            R_ALL)    \
    X(OP_LOGIN,           "LOGIN",           R_ALL)    \
    X(OP_REGISTER,        "REGISTER",        R_G)      \
    X(OP_LOGOUT,          "LOGOUT",          R_C | R_S | R_A) \
    X(OP_WHOAMI,          "WHOAMI",          R_ALL)    \
    X(OP_LIST_PRODUCTS,   "LIST_PRODUCTS",   R_ALL)    \
    X(OP_GET_PRODUCT,     "GET_PRODUCT",     R_ALL)    \
    X(OP_CART_ADD,        "CART_ADD",        R_C)      \
    X(OP_CART_REMOVE,     "CART_REMOVE",     R_C)      \
    X(OP_CART_VIEW,       "CART_VIEW",       R_C)      \
    X(OP_CHECKOUT,        "CHECKOUT",        R_C)      \
    X(OP_MY_ORDERS,       "MY_ORDERS",       R_C | R_S | R_A) \
    X(OP_ORDER_DETAIL,    "ORDER_DETAIL",    R_C | R_S | R_A) \
    X(OP_ALL_ORDERS,      "ALL_ORDERS",      R_S | R_A) \
    X(OP_ORDER_SET_STATUS,"ORDER_SET_STATUS",R_S | R_A) \
    X(OP_PRODUCT_ADD,     "PRODUCT_ADD",     R_A)      \
    X(OP_PRODUCT_UPDATE,  "PRODUCT_UPDATE",  R_A)      \
    X(OP_PRODUCT_DELETE,  "PRODUCT_DELETE",  R_A)      \
    X(OP_STOCK_ADJUST,    "STOCK_ADJUST",    R_S | R_A) \
    X(OP_REPORT_SALES,    "REPORT_SALES",    R_S | R_A) \
    X(OP_REPORT_EXPORT,   "REPORT_EXPORT",   R_S | R_A) \
    X(OP_REPORT_LIST,     "REPORT_LIST",     R_S | R_A) \
    X(OP_REPORT_FETCH,    "REPORT_FETCH",    R_S | R_A) \
    X(OP_STATS,           "STATS",           R_A)      \
    X(OP_AUDIT_VIEW,      "AUDIT_VIEW",      R_A)      \
    X(OP_SET_CFG,         "SET_CFG",         R_A)      \
    X(OP_INVARIANTS,      "INVARIANTS",      R_A)      \
    X(OP_RECONCILE,       "RECONCILE",       R_A)      \
    X(OP_USERS_LIST,      "USERS_LIST",      R_A)      \
    X(OP_USER_SET_ROLE,   "USER_SET_ROLE",   R_A)

typedef enum {
#define X(e, n, m) e,
    OP_TABLE(X)
#undef X
    OP__COUNT,
    OP_UNKNOWN
} op_t;

const char *role_name(role_t r);
role_t role_from_name(const char *name);
op_t op_lookup(const char *name);
const char *op_name(op_t op);
int rbac_allowed(role_t role, op_t op);

#endif
