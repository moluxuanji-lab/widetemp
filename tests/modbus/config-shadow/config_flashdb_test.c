// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "config_store_flashdb.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
static char *make_test_dir(char *path)
{
    return _mktemp_s(path, strlen(path) + 1) == 0 && _mkdir(path) == 0 ? path : NULL;
}
#else
#define make_test_dir mkdtemp
#endif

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

#ifdef WIDETEMP_FLASHDB_FAULT_TEST
/* Linker wrappers only in the host file-mode test, never in firmware. */
static int fail_write, fail_read, set_calls;
enum CommitFault {
    BEFORE_MARKER, AFTER_MARKER, BAD_KV_CRC, BAD_RECORD_CRC,
    STALE, FUTURE, SAME_GEN_OTHER, RETRY_STALE,
    PRIOR_OTHER, PRIOR_GENERATION, PRIOR_CRC, PRIOR_MISSING, TARGET_MISSING, TARGET_SHORT
};
static const char *const fault_names[] = {
    "before", "after", "kvCRC", "recordCRC", "stale", "future", "sameGenOther", "retryStale",
    "priorOther", "priorGeneration", "priorCRC", "priorMissing", "targetMissing", "targetShort"
};
static enum CommitFault injected;
static const char *hidden_key;
static const char *toggle_peer;
static uint32_t altered_addr;
static unsigned altered_reads;
static int fail_marker, fired_marker;
static unsigned err_hdr_writes;
static unsigned flash_read_calls;
static uint32_t ff_hdr_addr;
static int ff_hdr_hits; /* 0: off, >0: decrement per hit, <0: persistent */
static size_t ff_hdr_min_size;
static size_t ff_hdr_max_size; /* 0: no upper bound */
static const char *bad_kv_crc;
static uint32_t bad_record_addr;

fdb_err_t __real__fdb_flash_read(fdb_db_t, uint32_t, void *, size_t);
fdb_err_t __wrap__fdb_flash_read(fdb_db_t db, uint32_t addr, void *buf, size_t size)
{
    ++flash_read_calls;
    if (ff_hdr_hits && addr == ff_hdr_addr && size >= ff_hdr_min_size &&
        (!ff_hdr_max_size || size <= ff_hdr_max_size)) {
        memset(buf, 0xff, size);
        if (ff_hdr_hits > 0)
            --ff_hdr_hits;
        return FDB_NO_ERR;
    }
    return __real__fdb_flash_read(db, addr, buf, size);
}

fdb_err_t __real__fdb_write_status(fdb_db_t, uint32_t, uint8_t *, size_t, size_t, bool);
fdb_err_t test_write_status(fdb_db_t db, uint32_t addr, uint8_t *table,
                                   size_t count, size_t index, bool sync)
{
    if (count == FDB_KV_STATUS_NUM && index == FDB_KV_ERR_HDR)
        ++err_hdr_writes;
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
    if (hidden_key && !strcmp(key, hidden_key))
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
    if (toggle_peer && status == FDB_NO_ERR) {
        hidden_key = hidden_key ? NULL : toggle_peer;
        toggle_peer = NULL;
    }
    if (fail_read == 1 && status == FDB_NO_ERR)
        fail_read = 2;
    return status;
}

static void update_record_crc(uint8_t *record)
{
    const size_t end = CONFIG_STORE_RECORD_SIZE - 4;
    const uint32_t crc = fdb_calc_crc32(0, record, end);
    for (unsigned i = 0; i < 4; ++i)
        record[end + i] = (uint8_t)(crc >> (24 - i * 8));
}

size_t __wrap_fdb_blob_read(fdb_db_t db, fdb_blob_t blob)
{
    if (fail_read == 2) {
        fail_read = 0;
        return 0;
    }
    if (fail_read == 3)
        return blob->size; /* Port claims success but leaves the destination untouched. */
    const size_t n = __real_fdb_blob_read(db, blob);
    if (bad_record_addr && blob->saved.addr == bad_record_addr && n == CONFIG_STORE_RECORD_SIZE)
        ((uint8_t *)blob->buf)[n - 1] ^= 1;
    if (altered_addr && blob->saved.addr == altered_addr && n == CONFIG_STORE_RECORD_SIZE) {
        uint8_t *record = blob->buf;
        ++altered_reads;
        if (injected == TARGET_SHORT || (injected == RETRY_STALE && altered_reads == 1))
            return n - 1;
        /* Inject a different, internally valid record after the KV check.
         * These fixtures use generations 0 through 2, all big-endian. */
        if (injected == STALE || injected == RETRY_STALE)
            --record[5];
        else if (injected == FUTURE || injected == PRIOR_GENERATION)
            ++record[5];
        else
            record[9] ^= 1; /* Change smoke, leaving brightness identical. */
        update_record_crc(record);
        uint32_t generation;
        assert(config_store_record_generation(record, &generation));
    }
    return n;
}

/* Both slots, both sides of the real final state transition. Payload and
 * FlashDB CRC can already be complete before a value is durable. */
static int test_commit_boundary(int slot, enum CommitFault fault)
{
    char dir[] = "widetemp-marker-XXXXXX";
    assert(make_test_dir(dir));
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
    const char *prior_key = slot == 0 ? "cfg_v1_1" : "cfg_v1_0";
    struct fdb_kv old = {0};
    assert(__real_fdb_kv_get_obj(&db, prior_key, &old));
    bad_record_addr = fault == BAD_RECORD_CRC ? kv.addr.value : fault == PRIOR_CRC ? old.addr.value : 0;
    hidden_key = fault == TARGET_MISSING ? key : fault == PRIOR_MISSING ? prior_key : NULL;
    injected = fault;
    altered_reads = 0;
    if (fault == PRIOR_OTHER || fault == PRIOR_GENERATION)
        altered_addr = old.addr.value;
    if (fault == STALE || fault == FUTURE || fault == SAME_GEN_OTHER ||
        fault == RETRY_STALE || fault == TARGET_SHORT)
        altered_addr = kv.addr.value;
    out.brightness = 42;
    const ConfigStoreResult first = config_store_flashdb_read_production(&db, &cache, &out);
    const int observed = first == CONFIG_STORE_OK ? out.brightness : -1;
    bool ok = fault == AFTER_MARKER ? first == CONFIG_STORE_OK && observed == 15 && !cache.verify_pending
                                    : first == CONFIG_STORE_IO_ERROR && out.brightness == 42 && cache.verify_pending;
    if (fault != AFTER_MARKER) {
        /* Repeated FC03 must not unlock another FC16 under a persistent fault. */
        for (int retry = 0; retry < 2; ++retry) {
            ok &= config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR;
            ok &= cache.verify_pending && out.brightness == 42;
            ok &= config_store_flashdb_write_production(&db, &cache, &prior) == CONFIG_STORE_IO_ERROR;
            ok &= set_calls == 1;
        }
    }
    if (altered_addr)
        ok &= altered_reads >= 3;
    altered_addr = 0;
    hidden_key = NULL;
    bad_kv_crc = NULL;
    bad_record_addr = 0;
    const ConfigStoreResult again = config_store_flashdb_read_production(&db, &cache, &out);
    if (fault == BEFORE_MARKER)
        ok &= again == CONFIG_STORE_IO_ERROR && cache.verify_pending;
    else
        ok &= again == CONFIG_STORE_OK && out.brightness == 15 && out.smoke == next.smoke && !cache.verify_pending;
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, NULL)
           == CONFIG_STORE_OK);
    ok &= out.brightness == (fault == BEFORE_MARKER ? prior.brightness : 15) && set_calls == 1;
    printf("%s slot=%c fault=%s status=%s crc=%d first=%d reopened=%d set_calls=%d\n",
           ok ? "PASS" : "FAIL", 'A' + slot, fault_names[fault], kv.status == FDB_KV_WRITE ? "WRITE" : "PRE_WRITE",
           kv.crc_is_ok, observed, (int)out.brightness, set_calls);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
    return !ok;
}

static ConfigStoreCache wire_cache;

static ConfigStoreResult guarded_read(ConfigStore *out)
{
    return config_store_flashdb_read_production(protocol_db, &wire_cache, out);
}

static ConfigStoreResult guarded_write(const ConfigStore *next)
{
    return config_store_flashdb_write_production(protocol_db, &wire_cache, next);
}

static const uint8_t fc16[] = {
    0, 1, 0, 0, 0, 25, 1, 16, 1, 0x10, 0, 9, 18,
    0, 'B', 1, 244, 0, 100, 0, 140, 0, 0, 0, 0x80, 0, 1, 0, 2, 0, 15
};
static const uint8_t fc03[] = {0, 2, 0, 0, 0, 6, 1, 3, 1, 0x10, 0, 9};

/* A missing lookup can hide the only record or make its predecessor
 * appear current. Neither boot snapshot is safe for maintenance. */
static void test_hidden_at_boot(unsigned slot, bool keep_other)
{
    char dir[] = "widetemp-boot-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    protocol_db = &db;
    ConfigStore prior = config_store_default, out = prior;
    /* Each save alternates slots, starting at 0. */
    const unsigned previous = slot == 1 ? 1 : (keep_other ? 2 : 0);
    for (unsigned i = 0; i < previous; ++i) {
        prior.brightness = 7 + i;
        assert(write_production(&prior) == CONFIG_STORE_OK);
    }
    prior.brightness = 9;
    assert(write_production(&prior) == CONFIG_STORE_OK);
    if (slot && !keep_other)
        assert(fdb_kv_del(&db, "cfg_v1_0") == FDB_NO_ERR);

    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    hidden_key = slot ? "cfg_v1_1" : "cfg_v1_0";
    out.brightness = 42;
    set_calls = 0;
    bool present = false, both_invalid = true;
    ConfigStoreResult result = config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION,
                                                               &out, &present, &both_invalid);
    assert(result == CONFIG_STORE_IO_ERROR && !present && !both_invalid && out.brightness == 42);
    config_store_cache_seed(&wire_cache, result, present, &out, &config_store_default);
    uint8_t reply[CONFIG_STORE_REPLY_CAPACITY];
    for (int pass = 0; pass < 2; ++pass) {
        assert(config_store_reply(fc16, sizeof(fc16), guarded_read, guarded_write, reply) == 9);
        assert(reply[7] == 0x90 && reply[8] == 4 && !set_calls && !wire_cache.verify_pending);
        assert(config_store_reply(fc03, sizeof(fc03), guarded_read, guarded_write, reply) == 9);
        assert(reply[7] == 0x83 && reply[8] == 4);
        hidden_key = NULL;
    }
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(read_production(&out) == CONFIG_STORE_OK && out.brightness == 9);
    printf("hidden at boot: slot=%u other=%d FC16=9004 FC03=8304 reopened=9 writes=%d\n",
           slot, keep_other, set_calls);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    protocol_db = NULL;
    remove_db(dir);
}

/* Simulate a peer missed by both boot checks that becomes visible only
 * after the target write. Exercise the independent post-write guard. */
static void test_reappearing_peer(bool delayed)
{
    char dir[] = "widetemp-peer-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    protocol_db = &db;
    ConfigStore prior = config_store_default, out;
    assert(write_production(&prior) == CONFIG_STORE_OK);
    prior.brightness = 9;
    assert(write_production(&prior) == CONFIG_STORE_OK);
    assert(fdb_kv_del(&db, "cfg_v1_0") == FDB_NO_ERR);
    hidden_key = "cfg_v1_1";
    config_store_cache_seed(&wire_cache, CONFIG_STORE_OK, false, NULL, &config_store_default);
    set_calls = 0;
    toggle_peer = hidden_key;
    fail_read = delayed ? 1 : 0;
    uint8_t reply[CONFIG_STORE_REPLY_CAPACITY];
    const size_t ack = config_store_reply(fc16, sizeof(fc16), guarded_read, guarded_write, reply);
    assert(ack == 9 && reply[7] == 0x90 && reply[8] == 4);
    assert(!hidden_key && !toggle_peer && set_calls == 1 && wire_cache.verify_pending);
    assert(wire_cache.peer_conflict == !delayed);
    assert(config_store_reply(fc03, sizeof(fc03), guarded_read, guarded_write, reply) == 9);
    assert(reply[7] == 0x83 && reply[8] == 4 && wire_cache.peer_conflict);
    /* Hiding the conflicting key again must not unlock generation zero. */
    hidden_key = "cfg_v1_1";
    assert(config_store_reply(fc03, sizeof(fc03), guarded_read, guarded_write, reply) == 9);
    assert(reply[7] == 0x83 && reply[8] == 4);
    assert(config_store_reply(fc16, sizeof(fc16), guarded_read, guarded_write, reply) == 9);
    assert(reply[7] == 0x90 && reply[8] == 4 && set_calls == 1);
    hidden_key = NULL;
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(read_production(&out) == CONFIG_STORE_OK && out.brightness == prior.brightness);
    config_store_cache_seed(&wire_cache, CONFIG_STORE_OK, true, &out, NULL);
    assert(!wire_cache.peer_conflict && !wire_cache.verify_pending);
    assert(guarded_read(&out) == CONFIG_STORE_OK && out.brightness == 9);
    printf("reappearing peer: delayed=%d FC16=9004 FC03=8304 reopened=%d writes=%d\n",
           delayed, (int)out.brightness, set_calls);
    assert(config_store_reply(fc16, sizeof(fc16), guarded_read, guarded_write, reply) == 12);
    assert(config_store_reply(fc03, sizeof(fc03), guarded_read, guarded_write, reply) == sizeof(reply));
    assert(!memcmp(reply + 9, fc16 + 13, 18) && set_calls == 2);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    protocol_db = NULL;
    remove_db(dir);
}

/* A transient peer read failure must block confirmation, then recover
 * without a second physical write. Exercise both target slots. */
static void test_missing_peer_after_write(unsigned slot)
{
    char dir[] = "widetemp-prior-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStore prior = config_store_default, next = prior, out;
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &prior);
    assert(config_store_flashdb_write_production(&db, &cache, &prior) == CONFIG_STORE_OK);
    if (slot == 0) {
        prior.brightness = 9;
        assert(config_store_flashdb_write_production(&db, &cache, &prior) == CONFIG_STORE_OK);
    }
    set_calls = 0;
    next.brightness = 15;
    toggle_peer = slot == 0 ? "cfg_v1_1" : "cfg_v1_0";
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && cache.verify_mask == (1u << slot));
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_write_production(&db, &cache, &prior) == CONFIG_STORE_IO_ERROR);
    hidden_key = NULL;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
    assert(out.brightness == next.brightness && !cache.verify_pending && set_calls == 1);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

static void test_first_save_recheck(void)
{
    char dir[] = "widetemp-first-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    protocol_db = &db;
    config_store_cache_seed(&wire_cache, CONFIG_STORE_OK, false, NULL, &config_store_default);
    uint8_t reply[CONFIG_STORE_REPLY_CAPACITY];
    set_calls = 0;
    fail_read = 1;
    assert(config_store_reply(fc16, sizeof(fc16), guarded_read, guarded_write, reply) == 9);
    assert(reply[7] == 0x90 && reply[8] == 4 && wire_cache.verify_pending);
    assert(wire_cache.verify_mask == 1 && wire_cache.next_generation == 0);
    hidden_key = "cfg_v1_0";
    assert(config_store_reply(fc03, sizeof(fc03), guarded_read, guarded_write, reply) == 9);
    assert(reply[7] == 0x83 && reply[8] == 4 && wire_cache.verify_pending);
    assert(config_store_reply(fc16, sizeof(fc16), guarded_read, guarded_write, reply) == 9);
    assert(reply[7] == 0x90 && reply[8] == 4 && set_calls == 1);
    hidden_key = NULL;
    assert(config_store_reply(fc03, sizeof(fc03), guarded_read, guarded_write, reply) == sizeof(reply));
    assert(!memcmp(reply + 9, fc16 + 13, 18) && !wire_cache.verify_pending && set_calls == 1);
    protocol_db = NULL;
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

static void test_generation_wrap_recheck(void)
{
    char dir[] = "widetemp-wrap-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStoreCache cache;
    ConfigStore next = config_store_default, out;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &next);
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_OK);
    uint8_t record[CONFIG_STORE_RECORD_SIZE];
    struct fdb_blob blob;
    assert(fdb_kv_get_blob(&db, "cfg_v1_0", fdb_blob_make(&blob, record, sizeof(record))) == sizeof(record));
    memset(record + 2, 0xff, 4);
    update_record_crc(record);
    assert(fdb_kv_set_blob(&db, "cfg_v1_0", fdb_blob_make(&blob, record, sizeof(record))) == FDB_NO_ERR);

    set_calls = 0;
    next.brightness = 15;
    fail_read = 1;
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && cache.verify_mask == 2 && cache.next_generation == 0);
    hidden_key = "cfg_v1_0"; /* A wrapped generation zero still needs its predecessor. */
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    hidden_key = NULL;
    fail_read = 3;
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, NULL)
           == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && set_calls == 1);
    fail_read = 0;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
    assert(out.brightness == 15 && !cache.verify_pending && set_calls == 1);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, NULL)
           == CONFIG_STORE_OK && out.brightness == 15);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

static void test_production_io_faults(void)
{
    char dir[] = "widetemp-pending-XXXXXX";
    assert(make_test_dir(dir));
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
    hidden_key = "cfg_v1_1";
    assert(config_store_flashdb_write_production(&db, &cache, &a) == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(!set_calls && !cache.verify_pending);
    hidden_key = NULL;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
    assert(out.brightness == 9);

    /* Failed before commit: even a valid A is older than the confirmed B. */
    fail_write = 1;
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    fail_write = 0;
    hidden_key = "cfg_v1_1";
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_write_production(&db, &cache, &a) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && set_calls == 1);
    hidden_key = NULL;
    /* The old target is still visible. A generic I/O error cannot prove
     * rollback, so only a cold load can select the prior value here. */
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && set_calls == 1);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, NULL)
           == CONFIG_STORE_OK && out.brightness == 9);
    config_store_cache_seed(&cache, CONFIG_STORE_OK, true, &out, NULL);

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

static void test_startup_scan_ff_header(void)
{
    char dir[] = "widetemp-ffhdr-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    assert(fdb_kv_set(&db, "kv_blob_setting", "legacy") == FDB_NO_ERR);
    ConfigStore saved = config_store_default, next = saved, out = {0};
    saved.brightness = 15;
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &saved);
    assert(config_store_flashdb_write_production(&db, &cache, &saved) == CONFIG_STORE_OK);
    struct fdb_kv kv = {0};
    assert(__real_fdb_kv_get_obj(&db, "cfg_v1_0", &kv));
    const uint32_t hdr_addr = kv.addr.start;
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);

    /* Subtest A: one-shot all-FF header read in read_kv() during startup scan.
     * Filter out find_next_kv_addr()'s 32-byte magic scan so read_kv() sees all FF. */
    ff_hdr_addr = hdr_addr;
    ff_hdr_hits = 1;
    ff_hdr_min_size = 16;
    ff_hdr_max_size = 28;
    err_hdr_writes = 0;
    open_db(&db, dir);
    assert(ff_hdr_hits == 0 && err_hdr_writes == 0);
    ff_hdr_min_size = 0;
    ff_hdr_max_size = 0;
    bool present = false, both_invalid = true;
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(present && !both_invalid && out.brightness == 15);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(present && !both_invalid && out.brightness == 15);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);

    /* Subtest B: persistent all-FF reads at the header during startup scan. */
    ff_hdr_addr = hdr_addr;
    ff_hdr_hits = -1;
    ff_hdr_min_size = 1;
    ff_hdr_max_size = 0;
    err_hdr_writes = 0;
    open_db(&db, dir);
    assert(err_hdr_writes == 0);
    ff_hdr_hits = 0;
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(present && !both_invalid && out.brightness == 15);

    /* Subtest C: post-init all-FF header read in read_kv() during fdb_kvdb_check. */
    ff_hdr_addr = hdr_addr;
    ff_hdr_hits = 1;
    ff_hdr_min_size = 16;
    ff_hdr_max_size = 28;
    err_hdr_writes = 0;
    assert(fdb_kvdb_check(&db) == FDB_READ_ERR);
    assert(ff_hdr_hits == 0 && err_hdr_writes == 0);
    ff_hdr_min_size = 0;
    ff_hdr_max_size = 0;
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(present && !both_invalid && out.brightness == 15);

    /* Subtest D: genuine PRE_WRITE recovery, normal saves and multi-round GC. */
    config_store_cache_seed(&cache, CONFIG_STORE_OK, true, &out, NULL);
    next.brightness = 25;
    fail_marker = 1;
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(fired_marker == 1);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    err_hdr_writes = 0;
    open_db(&db, dir);
    assert(err_hdr_writes == 1);
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(present && !both_invalid && out.brightness == 15);

    config_store_cache_seed(&cache, CONFIG_STORE_OK, true, &out, NULL);
    const uint32_t start_oldest = db.parent.oldest_addr;
    unsigned oldest_changes = 0;
    uint32_t prev_oldest = start_oldest;
    unsigned final_brightness = 15;
    for (unsigned i = 0; i < 220; ++i) {
        next.brightness = (uint16_t)(10 + (i % 80));
        final_brightness = next.brightness;
        assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_OK);
        if (db.parent.oldest_addr != prev_oldest) {
            ++oldest_changes;
            prev_oldest = db.parent.oldest_addr;
        }
    }
    assert(oldest_changes >= 1);
    char legacy_check[8] = {0};
    struct fdb_blob blob;
    assert(fdb_kv_get_blob(&db, "kv_blob_setting",
                           fdb_blob_make(&blob, legacy_check, sizeof(legacy_check))) == 6);
    assert(strcmp(legacy_check, "legacy") == 0);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(present && !both_invalid && out.brightness == final_brightness);
    printf("startup scan ff-header passed: oldest_changes=%u final_brightness=%u\n",
           oldest_changes, final_brightness);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

static void test_missing_slots_reduced_reads(void)
{
    char dir[] = "widetemp-scan-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    assert(fdb_kv_set(&db, "kv_blob_setting", "legacy") == FDB_NO_ERR);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);

    struct fdb_kv kv = {0};
    flash_read_calls = 0;
    assert(!fdb_kv_get_obj(&db, "cfg_v1_0", &kv));
    const unsigned single_miss = flash_read_calls;
    assert(single_miss > 0);

    ConfigStore out;
    bool present = true, both_invalid = true;
    flash_read_calls = 0;
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    const unsigned prod_missing_reads = flash_read_calls;
    assert(!present && !both_invalid);
    assert(prod_missing_reads > single_miss && prod_missing_reads < 3 * single_miss);

    flash_read_calls = 0;
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_BENCH, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    const unsigned bench_missing_reads = flash_read_calls;
    assert(!present && !both_invalid);
    assert(bench_missing_reads < 2 * single_miss);

    ConfigStore a = config_store_default, b = a;
    b.brightness = 18;
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &a) == CONFIG_STORE_OK);
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &b) == CONFIG_STORE_OK);
    flash_read_calls = 0;
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    const unsigned cached_reads = flash_read_calls;
    assert(present && !both_invalid && out.brightness == 18);
    assert(cached_reads < single_miss);
    printf("missing slots reads: single_miss=%u prod_missing=%u bench_missing=%u cached=%u\n",
           single_miss, prod_missing_reads, bench_missing_reads, cached_reads);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}
#endif

int main(int argc, char **argv)
{
#ifdef _WIN32
    assert(_set_fmode(_O_BINARY) == 0);
#endif
#ifdef WIDETEMP_FLASHDB_FAULT_TEST
    if (argc == 2 && strcmp(argv[1], "--commit") == 0) {
        int failures = 0;
        for (int slot = 0; slot < 2; ++slot)
            for (int fault = BEFORE_MARKER; fault <= TARGET_SHORT; ++fault)
                failures += test_commit_boundary(slot, (enum CommitFault)fault);
        return failures != 0;
    }
    if (argc == 2 && strcmp(argv[1], "--faults") == 0) {
        test_startup_scan_ff_header();
        test_missing_slots_reduced_reads();
        for (unsigned slot = 0; slot < 2; ++slot) {
            test_hidden_at_boot(slot, false);
            test_hidden_at_boot(slot, true);
        }
        test_reappearing_peer(false);
        test_reappearing_peer(true);
        test_missing_peer_after_write(0);
        test_missing_peer_after_write(1);
        test_first_save_recheck();
        test_generation_wrap_recheck();
        test_production_io_faults();
        return 0;
    }
#else
    (void)argc;
    (void)argv;
#endif
    test_production_cache_recheck();
    char dir[] = "widetemp-fdb-XXXXXX";
    assert(make_test_dir(dir));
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
