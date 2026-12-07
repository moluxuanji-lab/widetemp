// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_CONFIG_STORE_FLASHDB_H
#define WIDETEMP_CONFIG_STORE_FLASHDB_H

#include <flashdb.h>
#include "config_store.h"

/* Caller serializes this transaction with all other mutations in the same DB. */
ConfigStoreResult config_store_flashdb_load_present(fdb_kvdb_t db, ConfigStore *out, bool *present);
ConfigStoreResult config_store_flashdb_load(fdb_kvdb_t db, ConfigStore *out);
ConfigStoreResult config_store_flashdb_save(fdb_kvdb_t db, const ConfigStore *next);

#endif
