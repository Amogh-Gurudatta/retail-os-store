#include "common/rbac.h"

#include <string.h>

static const struct {
    const char *name;
    unsigned roles;
} op_info[] = {
#define X(e, n, m) { n, m },
    OP_TABLE(X)
#undef X
};

static const char *role_names[] = { "guest", "customer", "staff", "admin" };

const char *role_name(role_t r)
{
    return (r >= 0 && r <= ROLE_ADMIN) ? role_names[r] : "guest";
}

role_t role_from_name(const char *name)
{
    for (int i = 0; i <= ROLE_ADMIN; i++)
        if (strcmp(role_names[i], name) == 0)
            return (role_t)i;
    return ROLE_GUEST;
}

op_t op_lookup(const char *name)
{
    for (int i = 0; i < OP__COUNT; i++)
        if (strcmp(op_info[i].name, name) == 0)
            return (op_t)i;
    return OP_UNKNOWN;
}

const char *op_name(op_t op)
{
    return (op >= 0 && op < OP__COUNT) ? op_info[op].name : "?";
}

int rbac_allowed(role_t role, op_t op)
{
    if (op < 0 || op >= OP__COUNT)
        return 0;
    return (op_info[op].roles >> role) & 1u;
}
