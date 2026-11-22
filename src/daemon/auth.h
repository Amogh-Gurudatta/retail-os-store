#ifndef AUTH_H
#define AUTH_H

#include "common/rbac.h"
#include "daemon/db.h"

typedef struct {
    int valid;                 /* 0 = guest */
    int user_id;
    role_t role;
    char username[33];
} ident_t;

/* 0 ok (token_out filled), -1 bad credentials, -2 internal error */
int auth_login(db_t *db, const char *user, const char *pass, char *token_out, ident_t *id);
/* 0 ok, -1 username taken, -2 invalid input, -3 internal error */
int auth_register(db_t *db, const char *user, const char *pass, const char *full, const char *email);
ident_t auth_session(const char *token);
void auth_logout(const char *token);
void auth_update_role(int user_id, role_t role);
int auth_valid_username(const char *u);

#endif
