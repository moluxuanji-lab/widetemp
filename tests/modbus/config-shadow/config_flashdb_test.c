// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "config_store_flashdb.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void open_db(struct fdb_kvdb *db, const char *path)
{
    bool file = true;
    uint32_t sector = 4096, size = 16384;
    memset(db, 0, sizeof(*db));
    fdb_kvdb_control(db, FDB_KVDB_CTRL_SET_SEC_SIZE, &sector);
    fdb_kvdb_control(db, FDB_KVDB_CTRL_SET_MAX_SIZE, &size);
    fdb_kvdb_control(db, FDB_KVDB_CTRL_SET_FILE_MODE, &file);
    assert(fdb_kvdb_init(db, "params", path, NULL, NULL) == FDB_NO_ERR);
}

static fdb_kvdb_t protocol_db;
static ConfigStoreResult read_production(ConfigStore *out)
{
    return config_store_flashdb_load_domain(protocol_db, CONFIG_STORE_FLASHDB_PRODUCTION, out, NULL);
}

static ConfigStoreResult write_production(const ConfigStore *next)
{
    return config_store_flashdb_save_domain(protocol_db, CONFIG_STORE_FLASHDB_PRODUCTION, next);
}

static void remove_db(const char *dir)
{
    for (unsigned i = 0; i < 4; ++i) {
        char path[128];
        snprintf(path, sizeof(path), "%s/params.fdb.%u", dir, i);
        (void)unlink(path);
    }
    assert(rmdir(dir) == 0);
}

static void test_production_cache_recheck(void)
{
    char dir[] = "/tmp/widetemp-cache-XXXXXX";
    assert(mkdtemp(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStore a = config_store_default, b = a, out;
    b.brightness = 15;
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &a);
    config_store_cache_commit(&cache, CONFIG_STORE_IO_ERROR, &b);
    out = b;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_INVALID);
    assert(cache.verify_pending && out.brightness == 15); /* Missing: no boot fallback. */

    /* A write reached the inactive slot, then its verification read failed. */
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &a) == CONFIG_STORE_OK);
    config_store_cache_seed(&cache, CONFIG_STORE_OK, true, &a, NULL);
    config_store_cache_commit(&cache, CONFIG_STORE_IO_ERROR, &b);
    cache.verify_mask = 2;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending); /* Only old A visible: never confirm it as the new result. */
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &b) == CONFIG_STORE_OK);
    config_store_cache_commit(&cache, CONFIG_STORE_IO_ERROR, &b);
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
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
    assert(!cache.verify_pending && out.brightness == a.brightness);
    assert(fdb_kv_set_blob(&db, "cfg_v1_0", fdb_blob_make(&blob, corrupt, sizeof(corrupt))) == FDB_NO_ERR);
    config_store_cache_commit(&cache, CONFIG_STORE_IO_ERROR, &b);
    out = b;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_INVALID);
    assert(cache.verify_pending && out.brightness == 15); /* Neither slot is valid. */
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

#ifdef WIDETEMP_FLASHDB_FAULT_TEST
/* Linker wrappers only in the Linux file-mode test, never in firmware. */
static int hide_b, fail_write, fail_read, set_calls;
enum CommitFault { BEFORE_MARKER, AFTER_MARKER, BAD_KV_CRC, BAD_RECORD_CRC };
static int fail_marker, fired_marker;
static const char *bad_kv_crc;
static uint32_t bad_record_addr;

fdb_err_t __real__fdb_write_status(fdb_db_t, uint32_t, uint8_t *, size_t, size_t, bool);
fdb_err_t __wrap__fdb_write_status(fdb_db_t db, uint32_t addr, uint8_t *table,
                                   size_t count, size_t index, bool sync)
{
    if (fail_marker == 3 && count == FDB_KV_STATUS_NUM && index == FDB_KV_PRE_DELETE) {
        fail_marker = 0;
        assert(__real__fdb_write_status(db, addr, table, count, index, sync) == FDB_NO_ERR);
        return FDB_WRITE_ERR;
    }
    if (fail_marker && count == FDB_KV_STATUS_NUM && index == FDB_KV_WRITE) {
        fired_marker = fail_marker;
        fail_marker = 0;
        if (fired_marker == 2)
            assert(__real__fdb_write_status(db, addr, table, count, index, sync) == FDB_NO_ERR);
        return FDB_WRITE_ERR;
    }
    return __real__fdb_write_status(db, addr, table, count, index, sync);
}

fdb_kv_t __real_fdb_kv_get_obj(fdb_kvdb_t, const char *, fdb_kv_t);
fdb_err_t __real_fdb_kv_set_blob(fdb_kvdb_t, const char *, fdb_blob_t);
size_t __real_fdb_blob_read(fdb_db_t, fdb_blob_t);

fdb_kv_t __wrap_fdb_kv_get_obj(fdb_kvdb_t db, const char *key, fdb_kv_t obj)
{
    if (hide_b && strcmp(key, "cfg_v1_1") == 0)
        return NULL;
    fdb_kv_t found = __real_fdb_kv_get_obj(db, key, obj);
    if (found && bad_kv_crc && strcmp(key, bad_kv_crc) == 0)
        found->crc_is_ok = false;
    return found;
}

fdb_err_t __wrap_fdb_kv_set_blob(fdb_kvdb_t db, const char *key, fdb_blob_t blob)
{
    ++set_calls;
    if (fail_write)
        return FDB_WRITE_ERR;
    const fdb_err_t status = __real_fdb_kv_set_blob(db, key, blob);
    if (fail_read == 1 && status == FDB_NO_ERR)
        fail_read = 2;
    return status;
}

size_t __wrap_fdb_blob_read(fdb_db_t db, fdb_blob_t blob)
{
    if (fail_read == 2) {
        fail_read = 0;
        return 0;
    }
    const size_t n = __real_fdb_blob_read(db, blob);
    if (bad_record_addr && blob->saved.addr == bad_record_addr && n == CONFIG_STORE_RECORD_SIZE)
        ((uint8_t *)blob->buf)[n - 1] ^= 1;
    return n;
}

/* Both slots, both sides of the real final state transition. Payload and
 * FlashDB CRC can already be complete before a value is durable. */
static int test_commit_boundary(int slot, enum CommitFault fault)
{
    char dir[] = "/tmp/widetemp-marker-XXXXXX";
    assert(mkdtemp(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStoreCache cache;
    ConfigStore prior = config_store_default, next = prior, out = prior;
    next.brightness = 15;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &prior);
    assert(config_store_flashdb_write_production(&db, &cache, &prior) == CONFIG_STORE_OK);
    if (slot == 0) {
        prior.brightness = 9;
        assert(config_store_flashdb_write_production(&db, &cache, &prior) == CONFIG_STORE_OK);
    }
    set_calls = fired_marker = 0;
    fail_marker = fault == BEFORE_MARKER ? 1 : 2;
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(fired_marker == (fault == BEFORE_MARKER ? 1 : 2));
    assert(set_calls == 1 && cache.verify_pending);

    struct fdb_kv kv = {0};
    const char *key = slot == 0 ? "cfg_v1_0" : "cfg_v1_1";
    assert(__real_fdb_kv_get_obj(&db, key, &kv));
    assert(kv.status == (fault == BEFORE_MARKER ? FDB_KV_PRE_WRITE : FDB_KV_WRITE));
    assert(kv.value_len == CONFIG_STORE_RECORD_SIZE && kv.crc_is_ok);
    bad_kv_crc = fault == BAD_KV_CRC ? key : NULL;
    bad_record_addr = fault == BAD_RECORD_CRC ? kv.addr.value : 0;
    out.brightness = 42;
    const ConfigStoreResult first = config_store_flashdb_read_production(&db, &cache, &out);
    const int observed = first == CONFIG_STORE_OK ? out.brightness : -1;
    bool ok = fault == AFTER_MARKER ? first == CONFIG_STORE_OK && observed == 15 && !cache.verify_pending
                                    : first == CONFIG_STORE_IO_ERROR && out.brightness == 42 && cache.verify_pending;
    if (cache.verify_pending) {
        ok &= config_store_flashdb_write_production(&db, &cache, &prior) == CONFIG_STORE_IO_ERROR;
        ok &= config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR;
    }
    bad_kv_crc = NULL;
    bad_record_addr = 0;
    const ConfigStoreResult again = config_store_flashdb_read_production(&db, &cache, &out);
    if (fault == BEFORE_MARKER)
        ok &= again == CONFIG_STORE_IO_ERROR && cache.verify_pending;
    else
        ok &= again == CONFIG_STORE_OK && out.brightness == 15 && !cache.verify_pending;
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, NULL)
           == CONFIG_STORE_OK);
    ok &= out.brightness == (fault == BEFORE_MARKER ? prior.brightness : 15) && set_calls == 1;
    printf("%s slot=%c fault=%d status=%s crc=%d first=%d reopened=%d set_calls=%d\n",
           ok ? "PASS" : "FAIL", 'A' + slot, fault, kv.status == FDB_KV_WRITE ? "WRITE" : "PRE_WRITE",
           kv.crc_is_ok, observed, (int)out.brightness, set_calls);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
    return !ok;
}

static void test_production_io_faults(void)
{
    char dir[] = "/tmp/widetemp-pending-XXXXXX";
    assert(mkdtemp(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStore a = config_store_default, b = a, next = a, out;
    b.brightness = 9;
    next.brightness = 15;
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &a);
    assert(config_store_flashdb_write_production(&db, &cache, &a) == CONFIG_STORE_OK);
    assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_OK);
    set_calls = 0;

    /* A=7 is stale. Missing B=9 must not allow a false successful no-op. */
    hide_b = 1;
    assert(config_store_flashdb_write_production(&db, &cache, &a) == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(!set_calls && !cache.verify_pending);
    hide_b = 0;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
    assert(out.brightness == 9);

    /* Failed before commit: even a valid A is older than the confirmed B. */
    fail_write = 1;
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    fail_write = 0;
    hide_b = 1;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_write_production(&db, &cache, &a) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && set_calls == 1);
    hide_b = 0;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
    assert(out.brightness == 9 && set_calls == 1);

    /* Pre-delete landed but the driver timed out. No replacement
     * was attempted. Retry below must work without reopening the DB. */
    fail_marker = 3;
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(!fail_marker && !cache.verify_pending);
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
    assert(out.brightness == 9);
    assert(set_calls == 2);

    /* Failed AFTER commit: verify the new generation once, never rewrite it. */
    fail_read = 1;
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && !fail_read && set_calls == 3);
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
    assert(out.brightness == 15 && !cache.verify_pending && set_calls == 3);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, NULL)
           == CONFIG_STORE_OK);
    assert(out.brightness == 15 && set_calls == 3);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}
#endif

int main(int argc, char **argv)
{
#ifdef WIDETEMP_FLASHDB_FAULT_TEST
    if (argc == 2 && strcmp(argv[1], "--commit") == 0) {
        int failures = 0;
        for (int slot = 0; slot < 2; ++slot)
            for (int fault = BEFORE_MARKER; fault <= BAD_RECORD_CRC; ++fault)
                failures += test_commit_boundary(slot, (enum CommitFault)fault);
        return failures != 0;
    }
    if (argc == 2 && strcmp(argv[1], "--faults") == 0) {
        test_production_io_faults();
        return 0;
    }
#else
    (void)argc;
    (void)argv;
#endif
    test_production_cache_recheck();
    char dir[] = "/tmp/widetemp-fdb-XXXXXX";
    assert(mkdtemp(dir));
    struct fdb_kvdb db = {0};
    ConfigStore a = config_store_default, b = a, out = {0};
    struct fdb_blob legacy;
    bool present = true, both_invalid = true;
    b.node = 'B'; b.smoke = 500; b.warn = 100; b.alarm = 140; b.mask_lo = 0x80;
    b.bms_mask = 1; b.cabinet = 2; b.brightness = 80;

    assert(config_store_flashdb_save(&db, &b) == CONFIG_STORE_IO_ERROR);
    open_db(&db, dir);
    assert(fdb_kv_set(&db, "kv_blob_setting", "legacy") == FDB_NO_ERR);
    assert(config_store_flashdb_load(&db, &out) == CONFIG_STORE_OK && out.node == 'A');
    assert(config_store_flashdb_save(&db, &a) == CONFIG_STORE_OK);
    assert(config_store_flashdb_save(&db, &b) == CONFIG_STORE_OK);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, &present) == CONFIG_STORE_OK);
    assert(!present && out.node == 'A'); /* Bench values cannot seed a new production DB. */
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
    assert(out.node == 'B' && out.smoke == 500 && out.warn == 100 && out.alarm == 140 &&
           out.mask_lo == 0x80 && out.bms_mask == 1 && out.cabinet == 2 && out.brightness == 80);
    char check[8] = {0};
    assert(fdb_kv_get_blob(&db, "kv_blob_setting", fdb_blob_make(&legacy, check, sizeof(check))) == 6);
    assert(strcmp(check, "legacy") == 0);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, &present) == CONFIG_STORE_OK);
    assert(present && out.node == 'B' && out.brightness == 15);
    assert(config_store_reply(read_frame, sizeof(read_frame), read_production, write_production, reply) == sizeof(reply));
    assert(memcmp(reply + 9, write_frame + 13, 18) == 0); /* Cold reopen reads the same nine words. */
    char corrupt[CONFIG_STORE_RECORD_SIZE] = {0};
    assert(fdb_kv_set_blob(&db, "bench_cfg_v1_1", fdb_blob_make(&legacy, corrupt, sizeof(corrupt))) == FDB_NO_ERR);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load(&db, &out) == CONFIG_STORE_OK && out.node == 'A' && out.smoke == 300);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, &present) == CONFIG_STORE_OK);
    assert(present && out.node == 'B' && out.brightness == 15); /* Corrupt bench slot does not leak across domains. */
    assert(fdb_kv_set_blob(&db, "cfg_v1_1", fdb_blob_make(&legacy, corrupt, sizeof(corrupt))) == FDB_NO_ERR);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, &present) == CONFIG_STORE_OK);
    assert(present && out.node == 'A' && out.smoke == 300); /* Last valid slot survives. */
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(present && !both_invalid);
    assert(fdb_kv_set_blob(&db, "cfg_v1_0", fdb_blob_make(&legacy, corrupt, sizeof(corrupt))) == FDB_NO_ERR);
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(!present && both_invalid);
    assert(out.node == config_store_default.node && out.smoke == config_store_default.smoke &&
           out.warn == config_store_default.warn && out.alarm == config_store_default.alarm &&
           out.mask_hi == config_store_default.mask_hi && out.mask_lo == config_store_default.mask_lo &&
           out.bms_mask == config_store_default.bms_mask && out.cabinet == config_store_default.cabinet &&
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
