// SPDX-License-Identifier: GPL-3.0-or-later
#include "config_store_flashdb.h"
#include <string.h>
#include <fdb_low_lvl.h>

/* Private adapter result. In this FlashDB release set_kv propagates a
 * failed PRE_DELETE directly and skips create. GC ignores this result.
 * Evict only the affected address while the DB is still locked. */
#define CONFIG_PRE_DELETE_FAILED ((fdb_err_t)0x7e)
/* Guard against FlashDB error enum collisions with private code 0x7e.
 * Assumes FDB_INIT_FAILED remains the final/highest enumerator; re-verify
 * this list whenever FlashDB is upgraded. */
typedef char config_pre_delete_code_guard[
    (CONFIG_PRE_DELETE_FAILED > FDB_INIT_FAILED &&
     CONFIG_PRE_DELETE_FAILED != FDB_NO_ERR &&
     CONFIG_PRE_DELETE_FAILED != FDB_ERASE_ERR &&
     CONFIG_PRE_DELETE_FAILED != FDB_READ_ERR &&
     CONFIG_PRE_DELETE_FAILED != FDB_WRITE_ERR &&
     CONFIG_PRE_DELETE_FAILED != FDB_PART_NOT_FOUND &&
     CONFIG_PRE_DELETE_FAILED != FDB_KV_NAME_ERR &&
     CONFIG_PRE_DELETE_FAILED != FDB_KV_NAME_EXIST &&
     CONFIG_PRE_DELETE_FAILED != FDB_SAVED_FULL &&
     CONFIG_PRE_DELETE_FAILED != FDB_INIT_FAILED) ? 1 : -1];
#if defined(__arm__) || defined(__ARMCC_VERSION) || defined(WIDETEMP_FLASHDB_FAULT_TEST)
#ifdef __ARMCC_VERSION
#define __real__fdb_write_status $Super$$_fdb_write_status
#define __wrap__fdb_write_status $Sub$$_fdb_write_status
#endif
#ifdef WIDETEMP_FLASHDB_FAULT_TEST
#define __real__fdb_write_status test_write_status
#endif
typedef struct {
    fdb_db_t db;
    uint32_t addr;
} FlashStatusReadCtx;

static bool read_status_raw(void *ctx, void *buf, size_t len)
{
    const FlashStatusReadCtx *r = ctx;
    return _fdb_flash_read(r->db, r->addr, buf, len) == FDB_NO_ERR;
}

static bool kv_status_is_pre_write(fdb_db_t db, uint32_t addr)
{
    uint8_t a[FDB_STATUS_TABLE_SIZE(FDB_KV_STATUS_NUM)];
    uint8_t b[FDB_STATUS_TABLE_SIZE(FDB_KV_STATUS_NUM)];
    FlashStatusReadCtx ctx = { db, addr };
    if (!config_store_double_read(read_status_raw, &ctx, a, b, sizeof(a)))
        return false;
    return _fdb_get_status(a, FDB_KV_STATUS_NUM) == FDB_KV_PRE_WRITE;
}

fdb_err_t __real__fdb_write_status(fdb_db_t, uint32_t, uint8_t *, size_t, size_t, bool);
fdb_err_t __wrap__fdb_write_status(fdb_db_t db, uint32_t addr, uint8_t *table,
                                   size_t count, size_t index, bool sync)
{
    if (db && db->type == FDB_DB_TYPE_KV && count == FDB_KV_STATUS_NUM &&
        index == FDB_KV_ERR_HDR) {
        if (!((fdb_kvdb_t)db)->in_recovery_check || !kv_status_is_pre_write(db, addr))
            return FDB_WRITE_ERR;
    }
    fdb_err_t err = __real__fdb_write_status(db, addr, table, count, index, sync);
    if (err == FDB_NO_ERR || !db || db->type != FDB_DB_TYPE_KV ||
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
    uint32_t meta_addr;
    uint32_t value_addr;
    uint32_t value_len;
    uint8_t status;
    bool crc_is_ok;
} ScannedSlot;

typedef struct {
    fdb_kvdb_t db;
    const char *const *keys;
    uint8_t verify_mask;
    uint8_t missing_mask;
    uint8_t scan_mask;
    uint8_t found_mask;
    ScannedSlot scanned[2];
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

/* Caller holds production_db_lock (or runs during boot before other DB users
 * start). A key lookup can miss a committed KV. Cross-check all misses in one
 * independent traversal. */
static bool production_keys_absent(fdb_kvdb_t db, unsigned mask, bool require_setting)
{
    struct fdb_kv_iterator it;
    fdb_kv_iterator_init(db, &it);
    bool saw_setting = false;
    while (fdb_kv_iterate(db, &it)) {
        const char *name = it.curr_kv.name;
        if (((mask & 1u) && !strcmp(name, production_keys[0])) ||
            ((mask & 2u) && !strcmp(name, production_keys[1])))
            return false;
        if (!strcmp(name, "kv_blob_setting"))
            saw_setting = true;
    }
    return !require_setting || saw_setting;
}

/* A malformed singleton is also unsuitable for full legacy replacement. */
bool config_store_flashdb_production_empty(fdb_kvdb_t db)
{
    return db && db->parent.init_ok && fdb_kvdb_check(db) == FDB_NO_ERR &&
        production_keys_absent(db, 3u, true);
}

static bool slot_in_cache(fdb_kvdb_t db, const char *key)
{
#ifdef FDB_KV_USING_CACHE
    const uint16_t crc = (uint16_t)(fdb_calc_crc32(0, key, strlen(key)) >> 16);
    for (size_t i = 0; i < FDB_KV_CACHE_TABLE_SIZE; ++i) {
        if (db->kv_cache_table[i].addr != FDB_DATA_UNUSED &&
            db->kv_cache_table[i].name_crc == crc)
            return true;
    }
#else
    (void)db;
    (void)key;
#endif
    return false;
}

/* When neither slot is cached, locate both in a single traversal so missing
 * pairs do not pay for two separate full-DB scans in fdb_kv_get_obj. */
static void scan_uncached_slots(FlashdbSlots *slots)
{
    fdb_kvdb_t db = slots->db;
    if (db->parent.lock)
        db->parent.lock((fdb_db_t)db);
    if (slot_in_cache(db, slots->keys[0]) || slot_in_cache(db, slots->keys[1])) {
        if (db->parent.unlock)
            db->parent.unlock((fdb_db_t)db);
        return;
    }
    const size_t key_len[2] = { strlen(slots->keys[0]), strlen(slots->keys[1]) };
    struct fdb_kv_iterator it;
    fdb_kv_iterator_init(db, &it);
    slots->found_mask = 0;
    while (fdb_kv_iterate(db, &it)) {
        for (unsigned i = 0; i < 2; ++i) {
            if (!(slots->found_mask & (1u << i)) &&
                it.curr_kv.name_len == key_len[i] &&
                memcmp(it.curr_kv.name, slots->keys[i], key_len[i]) == 0) {
                slots->scanned[i].meta_addr = it.curr_kv.addr.start;
                slots->scanned[i].value_addr = it.curr_kv.addr.value;
                slots->scanned[i].value_len = it.curr_kv.value_len;
                slots->scanned[i].status = (uint8_t)it.curr_kv.status;
                slots->scanned[i].crc_is_ok = it.curr_kv.crc_is_ok;
                slots->found_mask |= (uint8_t)(1u << i);
            }
        }
        if (slots->found_mask == 3u)
            break;
    }
    slots->scan_mask = 3u;
    if (db->parent.unlock)
        db->parent.unlock((fdb_db_t)db);
}

typedef struct {
    fdb_db_t db;
    const ScannedSlot *slot;
} BlobReadCtx;

static bool read_blob_raw(void *ctx, void *buf, size_t len)
{
    const BlobReadCtx *r = ctx;
    struct fdb_blob blob;
    fdb_blob_make(&blob, buf, len);
    blob.saved.meta_addr = r->slot->meta_addr;
    blob.saved.addr = r->slot->value_addr;
    blob.saved.len = r->slot->value_len;
    return fdb_blob_read(r->db, &blob) == len;
}

static int read_slot(void *context, unsigned slot, uint8_t out[CONFIG_STORE_RECORD_SIZE])
{
    FlashdbSlots *slots = context;
    ScannedSlot info;

    if (!slots->scan_mask)
        scan_uncached_slots(slots);
    if (slots->scan_mask & (1u << slot)) {
        if (!(slots->found_mask & (1u << slot))) {
            slots->missing_mask |= (uint8_t)(1u << slot);
            return 0;
        }
        info = slots->scanned[slot];
    } else {
        struct fdb_kv kv = {0};
        if (!fdb_kv_get_obj(slots->db, slots->keys[slot], &kv)) {
            slots->missing_mask |= (uint8_t)(1u << slot);
            return 0;
        }
        info.meta_addr = kv.addr.start;
        info.value_addr = kv.addr.value;
        info.value_len = kv.value_len;
        info.status = (uint8_t)kv.status;
        info.crc_is_ok = kv.crc_is_ok;
    }
    /* The FlashDB cache may point to a complete payload before the final
     * commit marker. A cache hit alone does not certify status or CRC. */
    if (info.status != FDB_KV_WRITE || !info.crc_is_ok)
        return -1;
    if (info.value_len != CONFIG_STORE_RECORD_SIZE) {
        memset(out, 0, CONFIG_STORE_RECORD_SIZE);
        return 1; /* An existing record with the wrong size cannot validate. */
    }
    /* As for legacy settings, the port can report a full transfer without
     * touching the buffer, or return all FF on a floating SPI line. Treat
     * either as an I/O failure so fallback or replacement is blocked. */
    uint8_t check[CONFIG_STORE_RECORD_SIZE];
    BlobReadCtx ctx = { (fdb_db_t)slots->db, &info };
    if (!config_store_double_read(read_blob_raw, &ctx, out, check, sizeof(check)) ||
        config_store_is_all_ff(out, sizeof(check)))
        return -1;
    return 1;
}

static bool write_slot(void *context, unsigned slot, const uint8_t data[CONFIG_STORE_RECORD_SIZE])
{
    FlashdbSlots *slots = context;
    struct fdb_blob blob;
    const fdb_err_t result = fdb_kv_set_blob(slots->db, slots->keys[slot],
                                            fdb_blob_make(&blob, data, CONFIG_STORE_RECORD_SIZE));
    slots->scan_mask = 0;
    slots->found_mask = 0;
    /* A late error can follow creation of the new key. On the other hand,
     * FDB_SAVED_FULL, FDB_INIT_FAILED and CONFIG_PRE_DELETE_FAILED reject
     * the operation before creating the replacement key. */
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
    FlashdbSlots context = { .db = db, .keys = keys };
    const ConfigStoreSlots slots = { &context, read_slot, write_slot };
    if (domain != CONFIG_STORE_FLASHDB_PRODUCTION || !out)
        return config_store_load_state(&slots, out, present, both_invalid);

    ConfigStore loaded;
    bool found;
    ConfigStoreResult result = config_store_load_state(&slots, &loaded, &found, both_invalid);
    if (result != CONFIG_STORE_OK)
        return result;
    if (context.missing_mask && !production_keys_absent(db, context.missing_mask, false))
        return CONFIG_STORE_IO_ERROR;
    *out = loaded;
    if (present)
        *present = found;
    return CONFIG_STORE_OK;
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
    FlashdbSlots context = { .db = db, .keys = keys };
    const ConfigStoreSlots slots = { &context, read_slot, write_slot };
    return config_store_save(&slots, next);
}

/* A verified target alone does not prove that boot will select it. Use
 * the same peer check for an immediate FC16 and a later FC03 confirmation. */
static bool verified_slots(FlashdbSlots *slots, ConfigStoreCache *cache)
{
    if (cache->peer_conflict || (slots->verify_mask != 1 && slots->verify_mask != 2))
        return false;
    const unsigned target = slots->verify_mask == 1 ? 0 : 1;
    uint8_t record[CONFIG_STORE_RECORD_SIZE];
    /* The synchronous path just compared the entire target in save_guarded.
     * After an uncertain result, recheck it before consulting the other slot. */
    if (cache->verify_pending &&
        (read_slot(slots, target, record) != 1 ||
         !config_store_record_matches(record, cache->next_generation, &cache->pending_value)))
        return false;
    const int prior = read_slot(slots, 1u - target, record);
    if (cache->persisted)
        return prior == 1 &&
            config_store_record_matches(record, cache->next_generation - 1u, &cache->value);

    /* Once a valid peer contradicts a first save, another failed lookup
     * cannot prove absence. Only seeding from a new boot scan clears it. */
    uint32_t generation;
    if (prior == 1 && config_store_record_generation(record, &generation))
        cache->peer_conflict = true;
    return prior >= 0 && !cache->peer_conflict;
}

ConfigStoreResult config_store_flashdb_read_production(fdb_kvdb_t db, ConfigStoreCache *cache,
                                                       ConfigStore *out)
{
    if (!cache || !out)
        return CONFIG_STORE_INVALID;
    if (cache->verify_pending) {
        FlashdbSlots slots = { .db = db, .keys = production_keys, .verify_mask = cache->verify_mask };
        if (!db || !db->parent.init_ok || !verified_slots(&slots, cache))
            return CONFIG_STORE_IO_ERROR;
        config_store_cache_commit(cache, CONFIG_STORE_OK, &cache->pending_value);
    } else if (cache->storage_suspect) {
        ConfigStore loaded;
        bool present = false, both_invalid = false;
        if (!db || !db->parent.init_ok ||
            config_store_flashdb_load_state(db, CONFIG_STORE_FLASHDB_PRODUCTION,
                                            &loaded, &present, &both_invalid) != CONFIG_STORE_OK ||
            both_invalid || present != cache->persisted ||
            (present && memcmp(&loaded, &cache->value, sizeof(loaded)) != 0))
            return CONFIG_STORE_IO_ERROR;
        cache->storage_suspect = false;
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
    FlashdbSlots context = { .db = db, .keys = production_keys };
    const ConfigStoreSlots slots = { &context, read_slot, write_slot };
    ConfigStoreResult result = config_store_save_guarded(&slots, next, cache);
    /* An unchanged configuration skips the write and has no new target. */
    if (result == CONFIG_STORE_OK && context.verify_mask && !verified_slots(&context, cache))
        result = CONFIG_STORE_IO_ERROR;
    if (result == CONFIG_STORE_OK || context.verify_mask) {
        config_store_cache_commit(cache, result, next);
        if (cache->verify_pending)
            cache->verify_mask = context.verify_mask;
    } else if (result == CONFIG_STORE_IO_ERROR) {
        /* A failed precondition saw inconsistent storage before any write. */
        cache->storage_suspect = true;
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
