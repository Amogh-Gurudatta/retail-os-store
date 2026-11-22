#ifndef CGI_H
#define CGI_H

#include <stddef.h>

#include "common/protocol.h"
#include "common/rbac.h"

/*
 * Thin CGI helpers. The CGI programs hold no state and no business rules:
 * they parse the HTTP request, forward an operation to the store daemon over
 * its UNIX socket (the session token comes from the cookie) and render HTML.
 */

void cgi_init(void);
const char *cgi_get(const char *name);         /* query string or form field, NULL if absent */
const char *cgi_getd(const char *name, const char *def);
int cgi_is_post(void);
const char *cgi_sid(void);

/* Talks to the daemon, adding the session token. 0 = got a reply (check rep->ok), -1 = daemon down. */
int cgi_call(reply_t *rep, const char *op, ...);

/* Page skeleton: headers, nav (shows who is logged in) and footer. */
void cgi_page(const char *title);
void cgi_page_end(void);
extern const char *cgi_head_extra;            /* extra markup for <head>, e.g. a refresh tag */
extern role_t cgi_role;
extern char cgi_user[40];

void cgi_redirect(const char *location, const char *set_cookie);
void cgi_plain_start(const char *content_type, const char *filename);
void cgi_error_page(int status, const char *msg);

void h(const char *s);                         /* print HTML-escaped */
void hf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  /* printf, args NOT escaped */
void money(long long cents);
const char *fld(const char *row, const char *key);   /* decoded field of a reply row (rotating buffer) */
long long fldi(const char *row, const char *key);
void banner_from_query(void);                  /* shows ?msg= / ?err= as a banner */
void url_encode(const char *in, char *out, size_t cap);

#endif
