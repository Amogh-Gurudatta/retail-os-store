#ifndef REPORTS_H
#define REPORTS_H

#include "common/protocol.h"
#include "daemon/db.h"

void report_sales(db_t *db, int days, resp_t *resp);
void report_status_counts(db_t *db, resp_t *resp);
void report_low_stock(db_t *db, resp_t *resp);

/* CSV export. Writes <dir>/<kind>-<timestamp>.csv and refreshes
 * <dir>/<kind>-latest.csv in place under an exclusive flock(2). */
int report_export(db_t *db, const char *kind, char *name_out, size_t cap);
void report_list(resp_t *resp);
int report_fetch(const char *name, resp_t *resp);       /* readers take a shared flock */

/* Cross-check database, shared memory and order state. Returns violation count. */
int report_invariants(db_t *db, resp_t *resp);

#endif
