// SPDX-License-Identifier: GPL-3.0-or-later
#if defined(WIDETEMP_MODBUS_CONFIG_WRITE_BENCH) || defined(WIDETEMP_CONFIG_STORE_HOST_TEST)
#include "config_store_flashdb.h"

static const char *const slot_key[2] = { "bench_cfg_v1_0", "bench_cfg_v1_1" };

static int read_slot(void *context, unsigned slot, uint8_t out[CONFIG_STORE_RECORD_SIZE])
{
    fdb_kvdb_t db = context;
    struct fdb_kv kv;
    struct fdb_blob blob;

    if (!fdb_kv_get_obj(db, slot_key[slot], &kv) || kv.value_len != CONFIG_STORE_RECORD_SIZE)
        return 0;
    /* fdb_kv_get_blob ignores read errors in this vendored release. Using
     * fdb_blob_read guarantees that a failed read cannot authorize success. */
    fdb_blob_make(&blob, out, CONFIG_STORE_RECORD_SIZE);
    fdb_kv_to_blob(&kv, &blob);
    return fdb_blob_read((fdb_db_t)db, &blob) == CONFIG_STORE_RECORD_SIZE ? 1 : -1;
}

static bool write_slot(void *context, unsigned slot, const uint8_t data[CONFIG_STORE_RECORD_SIZE])
{
    struct fdb_blob blob;
    return fdb_kv_set_blob(context, slot_key[slot],
                          fdb_blob_make(&blob, data, CONFIG_STORE_RECORD_SIZE)) == FDB_NO_ERR;
}

ConfigStoreResult config_store_flashdb_load_present(fdb_kvdb_t db, ConfigStore *out, bool *present)
{
    if (!db || !db->parent.init_ok)
        return CONFIG_STORE_IO_ERROR;
    const ConfigStoreSlots slots = { db, read_slot, write_slot };
    return config_store_load_present(&slots, out, present);
}

ConfigStoreResult config_store_flashdb_save(fdb_kvdb_t db, const ConfigStore *next)
{
    if (!db || !db->parent.init_ok)
        return CONFIG_STORE_IO_ERROR;
    const ConfigStoreSlots slots = { db, read_slot, write_slot };
    return config_store_save(&slots, next);
}
#endif

#if defined(WIDETEMP_MODBUS_CONFIG_WRITE_BENCH) || defined(WIDETEMP_CONFIG_STORE_HOST_TEST)
ConfigStoreResult config_store_flashdb_load(fdb_kvdb_t db, ConfigStore *out)
{
    return config_store_flashdb_load_present(db, out, NULL);
}
#endif
