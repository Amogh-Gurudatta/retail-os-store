#include "daemon/config.h"

#include <stdlib.h>
#include <string.h>

#include "common/util.h"

config_t g_cfg;

void config_defaults(config_t *c)
{
    memset(c, 0, sizeof *c);
    str_copy(c->db_socket, sizeof c->db_socket, "run/mysql.sock");
    str_copy(c->db_user, sizeof c->db_user, "retail");
    str_copy(c->db_pass, sizeof c->db_pass, "retail");
    str_copy(c->db_name, sizeof c->db_name, "retail");
    str_copy(c->unix_socket, sizeof c->unix_socket, "run/stored.sock");
    str_copy(c->tcp_host, sizeof c->tcp_host, "127.0.0.1");
    c->tcp_port = 9090;
    c->workers = 8;
    c->payment_workers = 4;
    c->fulfil_workers = 2;
    c->max_connections = 1024;
    str_copy(c->wal_file, sizeof c->wal_file, "data/wal.log");
    str_copy(c->audit_file, sizeof c->audit_file, "data/audit.log");
    str_copy(c->ledger_file, sizeof c->ledger_file, "data/gateway_ledger.log");
    str_copy(c->report_dir, sizeof c->report_dir, "data/reports");
    c->hold_ttl_s = 300;
    c->pay_fail_pct = 10;
    c->pay_timeout_pct = 10;
    c->pay_delay_ms = 20;
    c->ful_delay_ms = 100;
    c->unsafe_mode = 0;
}

static void on_pair(const char *k, const char *v, void *ud)
{
    config_t *c = ud;
#define S(name) if (strcmp(k, #name) == 0) { str_copy(c->name, sizeof c->name, v); return; }
#define I(name) if (strcmp(k, #name) == 0) { c->name = atoi(v); return; }
    S(db_socket) S(db_user) S(db_pass) S(db_name)
    S(unix_socket) S(tcp_host) I(tcp_port)
    I(workers) I(payment_workers) I(fulfil_workers) I(max_connections)
    S(wal_file) S(audit_file) S(ledger_file) S(report_dir)
    I(hold_ttl_s) I(pay_fail_pct) I(pay_timeout_pct) I(pay_delay_ms) I(ful_delay_ms) I(unsafe_mode)
#undef S
#undef I
}

int config_load(config_t *c, const char *path)
{
    return conf_parse(path, on_pair, c);
}
