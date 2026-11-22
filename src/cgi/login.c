/* login.cgi: login, registration and logout. */
#include <stdio.h>
#include <string.h>

#include "cgi/cgi.h"
#include "common/util.h"

static void go(const char *base, const char *key, const char *msg)
{
    char enc[600], loc[700];
    url_encode(msg, enc, sizeof enc);
    snprintf(loc, sizeof loc, "%s?%s=%s", base, key, enc);
    cgi_redirect(loc, NULL);
}

static void set_session(const char *token)
{
    char cookie[160];
    snprintf(cookie, sizeof cookie, "sid=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=7200", token);
    cgi_redirect("/cgi-bin/catalog.cgi", cookie);
}

static int do_login(const char *user, const char *pass)
{
    reply_t rep = { 0 };
    if (cgi_call(&rep, "LOGIN", "username", user, "password", pass, NULL) != 0) {
        go("/cgi-bin/login.cgi", "err", "The store backend is not reachable.");
        return 1;
    }
    if (!rep.ok) {
        go("/cgi-bin/login.cgi", "err", rep.msg);
        reply_free(&rep);
        return 1;
    }
    set_session(fld(rep.rows[0], "token"));
    reply_free(&rep);
    return 1;
}

int main(void)
{
    cgi_init();
    if (cgi_is_post()) {
        const char *action = cgi_getd("action", "");
        if (!strcmp(action, "logout")) {
            reply_t rep = { 0 };
            if (cgi_call(&rep, "LOGOUT", NULL) == 0)
                reply_free(&rep);
            cgi_redirect("/cgi-bin/catalog.cgi?msg=Logged+out", "sid=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict");
            return 0;
        }
        if (!strcmp(action, "login") && do_login(cgi_getd("username", ""), cgi_getd("password", "")))
            return 0;
        if (!strcmp(action, "register")) {
            const char *u = cgi_getd("username", ""), *p = cgi_getd("password", "");
            reply_t rep = { 0 };
            if (cgi_call(&rep, "REGISTER", "username", u, "password", p, "full_name", cgi_getd("full_name", ""),
                         "email", cgi_getd("email", ""), NULL) != 0) {
                go("/cgi-bin/login.cgi", "err", "The store backend is not reachable.");
                return 0;
            }
            int ok = rep.ok;
            char msg[200];
            str_copy(msg, sizeof msg, rep.msg);
            reply_free(&rep);
            if (!ok) {
                go("/cgi-bin/login.cgi", "err", msg);
                return 0;
            }
            do_login(u, p);
            return 0;
        }
    }

    cgi_page("Welcome");
    if (cgi_role != ROLE_GUEST) {
        printf("<p>You are signed in as <b>");
        h(cgi_user);
        printf("</b>.</p>");
        cgi_page_end();
        return 0;
    }
    printf("<div class=\"grid two\">"
           "<form class=\"card\" method=\"post\" action=\"/cgi-bin/login.cgi\"><h2>Log in</h2>"
           "<input type=\"hidden\" name=\"action\" value=\"login\">"
           "<label>Username<input name=\"username\" required autofocus></label>"
           "<label>Password<input name=\"password\" type=\"password\" required></label>"
           "<button class=\"btn\">Log in</button>"
           "<p class=\"muted\">Demo accounts: admin/admin123, staff/staff123, alice/alice123</p></form>"
           "<form class=\"card\" method=\"post\" action=\"/cgi-bin/login.cgi\"><h2>Create an account</h2>"
           "<input type=\"hidden\" name=\"action\" value=\"register\">"
           "<label>Username<input name=\"username\" required pattern=\"[A-Za-z0-9_.]{3,32}\"></label>"
           "<label>Full name<input name=\"full_name\"></label>"
           "<label>Email<input name=\"email\" type=\"email\"></label>"
           "<label>Password (6+ characters)<input name=\"password\" type=\"password\" minlength=\"6\" required></label>"
           "<button class=\"btn\">Register</button></form></div>");
    cgi_page_end();
    return 0;
}
