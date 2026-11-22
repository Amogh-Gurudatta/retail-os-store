#ifndef CONFIG_H
#define CONFIG_H

typedef struct {
    char db_socket[160], db_user[32], db_pass[64], db_name[32];
    char unix_socket[160], tcp_host[40];
    int tcp_port;
    int workers, payment_workers, fulfil_workers, max_connections;
    char wal_file[160], audit_file[160], ledger_file[160], report_dir[160];
    /* live tunables (copied into shared memory) */
    int hold_ttl_s, pay_fail_pct, pay_timeout_pct, pay_delay_ms, ful_delay_ms, unsafe_mode;
} config_t;

extern config_t g_cfg;

void config_defaults(config_t *c);
int config_load(config_t *c, const char *path);

#endif
