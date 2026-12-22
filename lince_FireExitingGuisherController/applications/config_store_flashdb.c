// SPDX-License-Identifier: GPL-3.0-or-later
#include "config_store_flashdb.h"
#include <string.h>
#include <fdb_low_lvl.h>

/* Private adapter result. In this FlashDB release set_kv propagates a
 * failed PRE_DELETE directly and skips create. GC ignores this result.
 * Evict only the affected address while the DB is still locked. */
#define CONFIG_PRE_DELETE_FAILED ((fdb_err_t)0x7e)
#if defined(__arm__) || defined(__ARMCC_VERSION) || defined(WIDETEMP_FLASHDB_FAULT_TEST)
#ifdef __ARMCC_VERSION
#define __real__fdb_write_status $Super$$_fdb_write_status
#define __wrap__fdb_write_status $Sub$$_fdb_write_status
#endif
#ifdef WIDETEMP_FLASHDB_FAULT_TEST
#define __real__fdb_write_status test_write_status
#endif
fdb_err_t __real__fdb_write_status(fdb_db_t, uint32_t, uint8_t *, size_t, size_t, bool);
fdb_err_t __wrap__fdb_write_status(fdb_db_t db, uint32_t addr, uint8_t *table,
                                   size_t count, size_t index, bool sync)
{
    fdb_err_t err = __real__fdb_write_status(db, addr, table, count, index, sync);
    if (err == FDB_NO_ERR || db->type != FDB_DB_TYPE_KV ||
        count != FDB_KV_STATUS_NUM || index != FDB_KV_PRE_DELETE)
        return err;
#ifdef FDB_KV_USING_CACHE
    fdb_kvdb_t kv = (fdb_kvdb_t)db;
    for (size_t i = 0; i < FDB_KV_CACHE_TABLE_SIZE; ++i)
        if (kv->kv_cache_table[i].addr == addr)
            kv->kv_cache_table[i].addr = FDB_DATA_UNUSED;
#endif
    return CONFIG_PRE_DELETE_FAILED;
}
#endif

static const char *const bench_keys[2] = { "bench_cfg_v1_0", "bench_cfg_v1_1" };
static const char *const production_keys[2] = { "cfg_v1_0", "cfg_v1_1" };

typedef struct {
    fdb_kvdb_t db;
    const char *const *keys;
    uint8_t verify_mask;
} FlashdbSlots;

typedef struct {
    FlashdbSlots slots;
    const ConfigStoreCache *cache;
} PendingRead;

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
    struct fdb_kv kv = {0};
    struct fdb_blob blob;

    if (!fdb_kv_get_obj(slots->db, slots->keys[slot], &kv))
        return 0;
    /* The FlashDB cache may point to a complete payload before the final
     * commit marker. A cache hit alone does not certify status or CRC. */
    if (kv.status != FDB_KV_WRITE || !kv.crc_is_ok)
        return -1;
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
    FlashdbSlots *slots = context;
    struct fdb_blob blob;
    const fdb_err_t result = fdb_kv_set_blob(slots->db, slots->keys[slot],
                                            fdb_blob_make(&blob, data, CONFIG_STORE_RECORD_SIZE));
    /* A late error can follow creation of the new key. On the other hand,
     * FDB_SAVED_FULL and FDB_INIT_FAILED reject the operation before it starts. */
    if (result != FDB_SAVED_FULL && result != FDB_INIT_FAILED &&
        result != CONFIG_PRE_DELETE_FAILED)
        slots->verify_mask = (uint8_t)(1u << slot);
    return result == FDB_NO_ERR;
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
    FlashdbSlots context = { db, keys, 0 };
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
    FlashdbSlots context = { db, keys, 0 };
    const ConfigStoreSlots slots = { &context, read_slot, write_slot };
    return config_store_save(&slots, next);
}

static int read_pending_slot(void *context, unsigned slot, uint8_t out[CONFIG_STORE_RECORD_SIZE])
{
    PendingRead *pending = context;
    const ConfigStoreCache *cache = pending->cache;
    const int result = read_slot(&pending->slots, slot, out);
    const bool target = (cache->verify_mask & (1u << slot)) != 0;
    /* Require both the attempted target and any previously confirmed slot.
     * A visible target may still contain its OLD, CRC-valid generation if
     * the write failed before commit. It must not displace the newer slot. */
    if (cache->verify_mask && (target || cache->persisted)) {
        if (result == 0)
            return -1;
        const uint32_t expected = target ? cache->next_generation : cache->next_generation - 1u;
        if (result == 1) {
            uint32_t generation;
            /* Do not let a failed record checksum turn a pending write into
             * a confirmed fallback. Normal boot selection remains separate. */
            if (!config_store_record_generation(out, &generation))
                return -1;
            if (generation != expected)
                return target ? 0 : -1;
        }
    }
    return result;
}

ConfigStoreResult config_store_flashdb_read_production(fdb_kvdb_t db, ConfigStoreCache *cache,
                                                       ConfigStore *out)
{
    if (!cache || !out)
        return CONFIG_STORE_INVALID;
    if (cache->verify_pending) {
        if (!db || !db->parent.init_ok)
            return CONFIG_STORE_IO_ERROR;
        PendingRead context = { { db, production_keys, 0 }, cache };
        const ConfigStoreSlots slots = { &context, read_pending_slot, NULL };
        ConfigStore stored;
        bool present = false;
        const ConfigStoreResult result = config_store_load_present(&slots, &stored, &present);
        if (result != CONFIG_STORE_OK)
            return result;
        /* Boot defaults are not evidence that a pending write was persisted. */
        if (!present)
            return CONFIG_STORE_INVALID;
        config_store_cache_commit(cache, CONFIG_STORE_OK, &stored);
    }
    return config_store_cache_read(cache, out);
}

ConfigStoreResult config_store_flashdb_write_production(fdb_kvdb_t db, ConfigStoreCache *cache,
                                                        const ConfigStore *next)
{
    if (!cache)
        return CONFIG_STORE_INVALID;
    if (cache->result != CONFIG_STORE_OK)
        return cache->result;
    if (!db || !db->parent.init_ok)
        return CONFIG_STORE_IO_ERROR;
    FlashdbSlots context = { db, production_keys, 0 };
    const ConfigStoreSlots slots = { &context, read_slot, write_slot };
    const ConfigStoreResult result = config_store_save_guarded(&slots, next, cache);
    if (result == CONFIG_STORE_OK || context.verify_mask) {
        config_store_cache_commit(cache, result, next);
        if (cache->verify_pending)
            cache->verify_mask = context.verify_mask;
    }
    return result;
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
