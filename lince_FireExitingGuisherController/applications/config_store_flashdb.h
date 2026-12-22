// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_CONFIG_STORE_FLASHDB_H
#define WIDETEMP_CONFIG_STORE_FLASHDB_H

#include <flashdb.h>
#include "config_store.h"

typedef enum {
    CONFIG_STORE_FLASHDB_BENCH,
    CONFIG_STORE_FLASHDB_PRODUCTION
} ConfigStoreFlashdbDomain;

/* The two domains never read or write one another's slots. */
bool config_store_flashdb_production_empty(fdb_kvdb_t db);

ConfigStoreResult config_store_flashdb_load_state(fdb_kvdb_t db, ConfigStoreFlashdbDomain domain,
                                                  ConfigStore *out, bool *present, bool *both_invalid);
ConfigStoreResult config_store_flashdb_load_domain(fdb_kvdb_t db, ConfigStoreFlashdbDomain domain,
                                                    ConfigStore *out, bool *present);
ConfigStoreResult config_store_flashdb_save_domain(fdb_kvdb_t db, ConfigStoreFlashdbDomain domain,
                                                    const ConfigStore *next);

/* Caller holds the production DB lock across a possible two-slot recheck. */
ConfigStoreResult config_store_flashdb_read_production(fdb_kvdb_t db, ConfigStoreCache *cache,
                                                       ConfigStore *out);

ConfigStoreResult config_store_flashdb_write_production(fdb_kvdb_t db, ConfigStoreCache *cache,
                                                        const ConfigStore *next);

/* Caller serializes this transaction with all other mutations in the same DB. */
ConfigStoreResult config_store_flashdb_load_present(fdb_kvdb_t db, ConfigStore *out, bool *present);
ConfigStoreResult config_store_flashdb_load(fdb_kvdb_t db, ConfigStore *out);
ConfigStoreResult config_store_flashdb_save(fdb_kvdb_t db, const ConfigStore *next);

#endif
