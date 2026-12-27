// SPDX-License-Identifier: GPL-3.0-or-later
#include "config_flashdb_test_common.h"

static fdb_kvdb_t protocol_db;
static ConfigStoreResult read_production(ConfigStore *out)
{
    return config_store_flashdb_load_domain(protocol_db, CONFIG_STORE_FLASHDB_PRODUCTION, out, NULL);
}

static ConfigStoreResult write_production(const ConfigStore *next)
{
    return config_store_flashdb_save_domain(protocol_db, CONFIG_STORE_FLASHDB_PRODUCTION, next);
}

static void test_production_cache_recheck(void)
{
    char dir[] = "widetemp-cache-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStore a = config_store_default, b = a, out;
    b.brightness = 15;
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &a);
    config_store_cache_commit(&cache, CONFIG_STORE_IO_ERROR, &b);
    out = b;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && out.brightness == 15); /* No target: no boot fallback. */

    /* A write reached the inactive slot, then its verification read failed. */
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &a) == CONFIG_STORE_OK);
    config_store_cache_seed(&cache, CONFIG_STORE_OK, true, &a, NULL);
    config_store_cache_commit(&cache, CONFIG_STORE_IO_ERROR, &b);
    cache.verify_mask = 2;
    cache.next_generation = 1;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending); /* Only old A visible: never confirm it as the new result. */
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &b) == CONFIG_STORE_OK);
    out = a;
    assert(config_store_flashdb_read_production(NULL, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && out.brightness == a.brightness);
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
    assert(!cache.verify_pending && out.brightness == 15);
    assert(config_store_flashdb_read_production(NULL, &cache, &out) == CONFIG_STORE_OK);
    assert(out.brightness == 15); /* Confirmed reads do not need storage. */

    struct fdb_blob blob;
    uint8_t corrupt[CONFIG_STORE_RECORD_SIZE] = {0};
    assert(fdb_kv_set_blob(&db, "cfg_v1_1", fdb_blob_make(&blob, corrupt, sizeof(corrupt))) == FDB_NO_ERR);
    config_store_cache_commit(&cache, CONFIG_STORE_IO_ERROR, &b);
    cache.verify_mask = 2;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && out.brightness == b.brightness);
    /* A separate boot-time load may still recover the older slot. */
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, NULL)
           == CONFIG_STORE_OK && out.brightness == a.brightness);
    assert(fdb_kv_set_blob(&db, "cfg_v1_0", fdb_blob_make(&blob, corrupt, sizeof(corrupt))) == FDB_NO_ERR);
    out = b;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && out.brightness == 15); /* Neither slot is valid. */
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

int main(void)
{
#ifdef _WIN32
    assert(_set_fmode(_O_BINARY) == 0);
#endif
    test_production_cache_recheck();
    char dir[] = "widetemp-fdb-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db = {0};
    ConfigStore a = config_store_default, b = a, out = {0};
    struct fdb_blob legacy;
    bool present = true, both_invalid = true;
    b.reserved0 = 'B'; b.smoke = 500; b.warn = 100; b.alarm = 140; b.mask_lo = 0x80;
    b.bms_mask = 1; b.reserved7 = 2; b.brightness = 80;

    assert(config_store_flashdb_save(&db, &b) == CONFIG_STORE_IO_ERROR);
    open_db(&db, dir);
    assert(fdb_kv_set(&db, "kv_blob_setting", "legacy") == FDB_NO_ERR);
    assert(config_store_flashdb_load(&db, &out) == CONFIG_STORE_OK && out.reserved0 == 'A');
    assert(config_store_flashdb_save(&db, &a) == CONFIG_STORE_OK);
    assert(config_store_flashdb_save(&db, &b) == CONFIG_STORE_OK);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, &present) == CONFIG_STORE_OK);
    assert(!present && out.reserved0 == 'A'); /* Bench values cannot seed a new production DB. */
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(!present && !both_invalid);
    assert(config_store_flashdb_save_domain(&db, (ConfigStoreFlashdbDomain)99, &b) == CONFIG_STORE_INVALID);
    assert(config_store_flashdb_load_domain(&db, (ConfigStoreFlashdbDomain)99, &out, &present) == CONFIG_STORE_INVALID);
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &a) == CONFIG_STORE_OK);
    /* Stage one complete bank on the wire using the production namespace. */
    protocol_db = &db;
    const uint8_t write_frame[] = {
        0x12, 0x34, 0, 0, 0, 25, 1, 16, 1, 0x10, 0, 9, 18,
        0, 'B', 1, 244, 0, 100, 0, 140, 0, 0, 0, 0x80, 0, 1, 0, 2, 0, 15
    };
    const uint8_t read_frame[] = {0x12, 0x35, 0, 0, 0, 6, 1, 3, 1, 0x10, 0, 9};
    uint8_t reply[CONFIG_STORE_REPLY_CAPACITY];
    assert(config_store_reply(write_frame, sizeof(write_frame), read_production, write_production, reply) == 12);
    assert(reply[0] == 0x12 && reply[1] == 0x34 && reply[7] == 16);
    assert(config_store_reply(read_frame, sizeof(read_frame), read_production, write_production, reply) == sizeof(reply));
    assert(memcmp(reply + 9, write_frame + 13, 18) == 0);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load(&db, &out) == CONFIG_STORE_OK);
    assert(out.reserved0 == 'B' && out.smoke == 500 && out.warn == 100 && out.alarm == 140 &&
           out.mask_lo == 0x80 && out.bms_mask == 1 && out.reserved7 == 2 && out.brightness == 80);
    char check[8] = {0};
    assert(fdb_kv_get_blob(&db, "kv_blob_setting", fdb_blob_make(&legacy, check, sizeof(check))) == 6);
    assert(strcmp(check, "legacy") == 0);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, &present) == CONFIG_STORE_OK);
    assert(present && out.reserved0 == 'B' && out.brightness == 15);
    assert(config_store_reply(read_frame, sizeof(read_frame), read_production, write_production, reply) == sizeof(reply));
    assert(memcmp(reply + 9, write_frame + 13, 18) == 0); /* Cold reopen reads the same nine words. */
    char corrupt[CONFIG_STORE_RECORD_SIZE] = {0};
    assert(fdb_kv_set_blob(&db, "bench_cfg_v1_1", fdb_blob_make(&legacy, corrupt, sizeof(corrupt))) == FDB_NO_ERR);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load(&db, &out) == CONFIG_STORE_OK && out.reserved0 == 'A' && out.smoke == 300);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, &present) == CONFIG_STORE_OK);
    assert(present && out.reserved0 == 'B' && out.brightness == 15); /* Corrupt bench slot does not leak across domains. */
    assert(fdb_kv_set_blob(&db, "cfg_v1_1", fdb_blob_make(&legacy, corrupt, sizeof(corrupt))) == FDB_NO_ERR);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, &present) == CONFIG_STORE_OK);
    assert(present && out.reserved0 == 'A' && out.smoke == 300); /* Last valid slot survives. */
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(present && !both_invalid);
    assert(fdb_kv_set_blob(&db, "cfg_v1_0", fdb_blob_make(&legacy, corrupt, sizeof(corrupt))) == FDB_NO_ERR);
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(!present && both_invalid);
    assert(out.reserved0 == config_store_default.reserved0 && out.smoke == config_store_default.smoke &&
           out.warn == config_store_default.warn && out.alarm == config_store_default.alarm &&
           out.mask_hi == config_store_default.mask_hi && out.mask_lo == config_store_default.mask_lo &&
           out.bms_mask == config_store_default.bms_mask && out.reserved7 == config_store_default.reserved7 &&
           out.brightness == config_store_default.brightness);
    /* Boot recovery reads defaults but must not rewrite either damaged record. */
    char slot[CONFIG_STORE_RECORD_SIZE];
    assert(fdb_kv_get_blob(&db, "cfg_v1_0", fdb_blob_make(&legacy, slot, sizeof(slot))) == sizeof(slot));
    assert(memcmp(slot, corrupt, sizeof(slot)) == 0);
    assert(fdb_kv_get_blob(&db, "cfg_v1_1", fdb_blob_make(&legacy, slot, sizeof(slot))) == sizeof(slot));
    assert(memcmp(slot, corrupt, sizeof(slot)) == 0);

    /* An explicit full maintenance write repairs the bank, not the legacy key. */
    assert(config_store_reply(write_frame, sizeof(write_frame), read_production, write_production, reply) == 12);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(present && !both_invalid);
    assert(config_store_reply(read_frame, sizeof(read_frame), read_production, write_production, reply) == sizeof(reply));
    assert(memcmp(reply + 9, write_frame + 13, 18) == 0);
    memset(check, 0, sizeof(check));
    assert(fdb_kv_get_blob(&db, "kv_blob_setting", fdb_blob_make(&legacy, check, sizeof(check))) == 6);
    assert(strcmp(check, "legacy") == 0);
    assert(config_store_flashdb_load_state(NULL, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_IO_ERROR);
    assert(!both_invalid);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
    puts("whole configuration persisted through vendored FlashDB and reopened");
}
