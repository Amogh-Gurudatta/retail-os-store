#include "daemon/auth.h"

#include <crypt.h>
#include <stdio.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "common/log.h"
#include "common/util.h"
#include "daemon/inventory.h"

#define SESSION_TTL_MS (2LL * 60 * 60 * 1000)
#define MAX_SESSIONS_PER_USER 8

int auth_valid_username(const char *u)
{
    size_t n = strlen(u);
    if (n < 3 || n > 32)
        return 0;
    for (; *u; u++)
        if (!isalnum((unsigned char)*u) && *u != '_' && *u != '.')
            return 0;
    return 1;
}

static int make_hash(const char *pass, char *out, size_t cap)
{
    static const char alphabet[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    unsigned char raw[16];
    char salt[48];
    char hex[33];
    rand_hex(hex, sizeof raw);
    for (int i = 0; i < 16; i++)
        raw[i] = (unsigned char)((hex[2 * i] * 7 + hex[2 * i + 1]) & 63);
    char s[17];
    for (int i = 0; i < 16; i++)
        s[i] = alphabet[raw[i]];
    s[16] = '\0';
    snprintf(salt, sizeof salt, "$6$rounds=2000$%s", s);
    struct crypt_data *cd = calloc(1, sizeof *cd);
    if (!cd)
        return -1;
    char *h = crypt_r(pass, salt, cd);
    int rc = -1;
    if (h && h[0] == '$') {
        str_copy(out, cap, h);
        rc = 0;
    }
    free(cd);
    return rc;
}

static int check_hash(const char *pass, const char *stored)
{
    struct crypt_data *cd = calloc(1, sizeof *cd);
    if (!cd)
        return 0;
    char *h = crypt_r(pass, stored, cd);
    int ok = 0;
    if (h && strlen(h) == strlen(stored)) {
        unsigned diff = 0;                   /* constant-time compare */
        for (size_t i = 0; stored[i]; i++)
            diff |= (unsigned)(h[i] ^ stored[i]);
        ok = diff == 0;
    }
    free(cd);
    return ok;
}

int auth_login(db_t *db, const char *user, const char *pass, char *token_out, ident_t *id)
{
    if (!auth_valid_username(user))
        return -1;
    MYSQL_RES *r = db_query(db, "SELECT id, pw_hash, role FROM users WHERE username=%q", user);
    if (!r)
        return -2;
    MYSQL_ROW row = mysql_fetch_row(r);
    int ok = 0, uid = 0;
    role_t role = ROLE_GUEST;
    if (row && check_hash(pass, row[1])) {
        ok = 1;
        uid = atoi(row[0]);
        role = role_from_name(row[2]);
    }
    mysql_free_result(r);
    if (!ok)
        return -1;

    char tok[33];
    rand_hex(tok, 16);
    plock(&g_shm->sess_mu);
    session_t *slot = NULL, *oldest = NULL, *user_oldest = NULL;
    int user_count = 0;
    long long now = mono_ms();
    for (int i = 0; i < MAX_SESSIONS; i++) {
        session_t *s = &g_shm->sessions[i];
        if (!s->used || s->expires_ms <= now) {
            if (!slot)
                slot = s;
            continue;
        }
        if (!oldest || s->expires_ms < oldest->expires_ms)
            oldest = s;
        if (s->user_id == uid) {
            user_count++;
            if (!user_oldest || s->expires_ms < user_oldest->expires_ms)
                user_oldest = s;
        }
    }
    /* A user may hold a bounded number of sessions, and a full table evicts the
     * least recently used one, so repeated logins can never lock everyone out. */
    if (user_count >= MAX_SESSIONS_PER_USER && user_oldest)
        slot = user_oldest;
    else if (!slot)
        slot = oldest;
    if (slot) {
        slot->used = 1;
        str_copy(slot->token, sizeof slot->token, tok);
        slot->user_id = uid;
        slot->role = role;
        str_copy(slot->username, sizeof slot->username, user);
        slot->expires_ms = now + SESSION_TTL_MS;
    }
    punlock(&g_shm->sess_mu);
    if (!slot)
        return -2;
    str_copy(token_out, 33, tok);
    id->valid = 1;
    id->user_id = uid;
    id->role = role;
    str_copy(id->username, sizeof id->username, user);
    return 0;
}

int auth_register(db_t *db, const char *user, const char *pass, const char *full, const char *email)
{
    if (!auth_valid_username(user) || strlen(pass) < 6 || strlen(pass) > 72)
        return -2;
    char hash[160];
    if (make_hash(pass, hash, sizeof hash) != 0)
        return -3;
    long long n = db_exec(db, "INSERT INTO users (username, pw_hash, role, full_name, email) "
                              "VALUES (%q, %q, 'customer', %q, %q)", user, hash, full, email);
    if (n < 0)
        return db_dup_key(db) ? -1 : -3;
    return 0;
}

ident_t auth_session(const char *token)
{
    ident_t id = { 0 };
    id.role = ROLE_GUEST;
    if (!token || strlen(token) != 32)
        return id;
    long long now = mono_ms();
    plock(&g_shm->sess_mu);
    for (int i = 0; i < MAX_SESSIONS; i++) {
        session_t *s = &g_shm->sessions[i];
        if (s->used && s->token[0] == token[0] && strcmp(s->token, token) == 0) {
            if (s->expires_ms > now) {
                s->expires_ms = now + SESSION_TTL_MS;     /* sliding expiry */
                id.valid = 1;
                id.user_id = s->user_id;
                id.role = (role_t)s->role;
                str_copy(id.username, sizeof id.username, s->username);
            } else {
                s->used = 0;
            }
            break;
        }
    }
    punlock(&g_shm->sess_mu);
    return id;
}

void auth_logout(const char *token)
{
    if (!token)
        return;
    plock(&g_shm->sess_mu);
    for (int i = 0; i < MAX_SESSIONS; i++) {
        session_t *s = &g_shm->sessions[i];
        if (s->used && strcmp(s->token, token) == 0)
            s->used = 0;
    }
    punlock(&g_shm->sess_mu);
}

void auth_update_role(int user_id, role_t role)
{
    plock(&g_shm->sess_mu);
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (g_shm->sessions[i].used && g_shm->sessions[i].user_id == user_id)
            g_shm->sessions[i].role = role;
    punlock(&g_shm->sess_mu);
}
