// SPDX-License-Identifier: GPL-3.0-or-later
#include "config_store_flashdb.h"
#include <string.h>

static const char *const bench_keys[2] = { "bench_cfg_v1_0", "bench_cfg_v1_1" };
static const char *const production_keys[2] = { "cfg_v1_0", "cfg_v1_1" };

typedef struct {
    fdb_kvdb_t db;
    const char *const *keys;
} FlashdbSlots;

static const char *const *keys_for_domain(ConfigStoreFlashdbDomain domain)
{
    switch (domain) {
    case CONFIG_STORE_FLASHDB_BENCH:
        return bench_keys;
    case CONFIG_STORE_FLASHDB_PRODUCTION:
        return production_keys;
    }
    return NULL;
}

/* Called only at boot. An invalid singleton looks like defaults in
 * load_state, and a failed key lookup alone does not establish absence. */
bool config_store_flashdb_production_empty(fdb_kvdb_t db)
{
    if (!db || !db->parent.init_ok || fdb_kvdb_check(db) != FDB_NO_ERR)
        return false;
    struct fdb_kv_iterator it;
    fdb_kv_iterator_init(db, &it);
    bool saw_setting = false;
    while (fdb_kv_iterate(db, &it)) {
        const char *name = it.curr_kv.name;
        if (!strcmp(name, production_keys[0]) || !strcmp(name, production_keys[1]))
            return false;
        if (!strcmp(name, "kv_blob_setting"))
            saw_setting = true;
    }
    return saw_setting;
}

static int read_slot(void *context, unsigned slot, uint8_t out[CONFIG_STORE_RECORD_SIZE])
{
    const FlashdbSlots *slots = context;
    struct fdb_kv kv;
    struct fdb_blob blob;

    if (!fdb_kv_get_obj(slots->db, slots->keys[slot], &kv))
        return 0;
    if (kv.value_len != CONFIG_STORE_RECORD_SIZE) {
        memset(out, 0, CONFIG_STORE_RECORD_SIZE);
        return 1; /* An existing record with the wrong size cannot validate. */
    }
    /* fdb_kv_get_blob ignores read errors in this vendored release. Using
     * fdb_blob_read guarantees that a failed read cannot authorize success. */
    fdb_blob_make(&blob, out, CONFIG_STORE_RECORD_SIZE);
    fdb_kv_to_blob(&kv, &blob);
    return fdb_blob_read((fdb_db_t)slots->db, &blob) == CONFIG_STORE_RECORD_SIZE ? 1 : -1;
}

static bool write_slot(void *context, unsigned slot, const uint8_t data[CONFIG_STORE_RECORD_SIZE])
{
    const FlashdbSlots *slots = context;
    struct fdb_blob blob;
    return fdb_kv_set_blob(slots->db, slots->keys[slot],
                          fdb_blob_make(&blob, data, CONFIG_STORE_RECORD_SIZE)) == FDB_NO_ERR;
}

ConfigStoreResult config_store_flashdb_load_state(fdb_kvdb_t db, ConfigStoreFlashdbDomain domain,
                                                  ConfigStore *out, bool *present, bool *both_invalid)
{
    if (both_invalid)
        *both_invalid = false;
    const char *const *keys = keys_for_domain(domain);
    if (!keys)
        return CONFIG_STORE_INVALID;
    if (!db || !db->parent.init_ok)
        return CONFIG_STORE_IO_ERROR;
    FlashdbSlots context = { db, keys };
    const ConfigStoreSlots slots = { &context, read_slot, write_slot };
    return config_store_load_state(&slots, out, present, both_invalid);
}

ConfigStoreResult config_store_flashdb_load_domain(fdb_kvdb_t db, ConfigStoreFlashdbDomain domain,
                                                    ConfigStore *out, bool *present)
{
    return config_store_flashdb_load_state(db, domain, out, present, NULL);
}

ConfigStoreResult config_store_flashdb_save_domain(fdb_kvdb_t db, ConfigStoreFlashdbDomain domain,
                                                    const ConfigStore *next)
{
    const char *const *keys = keys_for_domain(domain);
    if (!keys)
        return CONFIG_STORE_INVALID;
    if (!db || !db->parent.init_ok)
        return CONFIG_STORE_IO_ERROR;
    FlashdbSlots context = { db, keys };
    const ConfigStoreSlots slots = { &context, read_slot, write_slot };
    return config_store_save(&slots, next);
}

ConfigStoreResult config_store_flashdb_load_present(fdb_kvdb_t db, ConfigStore *out, bool *present)
{
    return config_store_flashdb_load_domain(db, CONFIG_STORE_FLASHDB_BENCH, out, present);
}

ConfigStoreResult config_store_flashdb_save(fdb_kvdb_t db, const ConfigStore *next)
{
    return config_store_flashdb_save_domain(db, CONFIG_STORE_FLASHDB_BENCH, next);
}

ConfigStoreResult config_store_flashdb_load(fdb_kvdb_t db, ConfigStore *out)
{
    return config_store_flashdb_load_present(db, out, NULL);
}
