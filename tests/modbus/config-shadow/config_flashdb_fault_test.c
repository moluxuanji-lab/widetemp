// SPDX-License-Identifier: GPL-3.0-or-later
#include "config_flashdb_test_common.h"
#include <fdb_low_lvl.h>
#ifdef _WIN32
#include <windows.h>
static double monotonic_ms(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (!freq.QuadPart)
        QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return 1000.0 * (double)now.QuadPart / (double)freq.QuadPart;
}
#else
#include <time.h>
static double monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return 1000.0 * (double)ts.tv_sec + (double)ts.tv_nsec / 1e6;
}
#endif

static fdb_kvdb_t protocol_db;
static ConfigStoreResult read_production(ConfigStore *out)
{
    return config_store_flashdb_load_domain(protocol_db, CONFIG_STORE_FLASHDB_PRODUCTION, out, NULL);
}

static ConfigStoreResult write_production(const ConfigStore *next)
{
    return config_store_flashdb_save_domain(protocol_db, CONFIG_STORE_FLASHDB_PRODUCTION, next);
}

/* Linker wrappers only in the host file-mode test, never in firmware. */
static int fail_write, fail_read, set_calls;
static fdb_err_t forced_set_err;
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
static uint32_t all_ff_payload_addr;
static int fail_marker, fired_marker;
static unsigned err_hdr_writes;
static unsigned flash_read_calls;
static uint32_t ff_hdr_addr;
static int ff_hdr_hits; /* 0: off, >0: decrement per hit, <0: persistent */
static size_t ff_hdr_min_size;
static size_t ff_hdr_max_size; /* 0: no upper bound */
static int status_read_err_hits;
static uint32_t status_fault_addr;
static int status_mismatch_hits;
static unsigned status_mismatch_seq;
static const char *bad_kv_crc;
static uint32_t bad_record_addr;

static void clear_kv_cache(fdb_kvdb_t db)
{
#ifdef FDB_KV_USING_CACHE
    for (size_t i = 0; i < FDB_KV_CACHE_TABLE_SIZE; ++i)
        db->kv_cache_table[i].addr = FDB_DATA_UNUSED;
#else
    (void)db;
#endif
}

fdb_err_t __real__fdb_flash_read(fdb_db_t, uint32_t, void *, size_t);
fdb_err_t __wrap__fdb_flash_read(fdb_db_t db, uint32_t addr, void *buf, size_t size)
{
    ++flash_read_calls;
    if (status_fault_addr && addr == status_fault_addr &&
        size == FDB_STATUS_TABLE_SIZE(FDB_KV_STATUS_NUM)) {
        if (status_read_err_hits > 0) {
            --status_read_err_hits;
            return FDB_READ_ERR;
        }
        if (status_mismatch_hits > 0) {
            const fdb_err_t err = __real__fdb_flash_read(db, addr, buf, size);
            ++status_mismatch_seq;
            if ((status_mismatch_seq % 2u) == 0u) {
                ((uint8_t *)buf)[0] ^= 0xffu;
                --status_mismatch_hits;
            }
            return err;
        }
    }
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
    if (forced_set_err != FDB_NO_ERR) {
        const fdb_err_t err = forced_set_err;
        forced_set_err = FDB_NO_ERR;
        return err;
    }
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
    if (all_ff_payload_addr && blob->saved.addr == all_ff_payload_addr) {
        memset(blob->buf, 0xff, blob->size);
        return blob->size;
    }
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
    const char *key = slot == 0 ? "cfg_v2_0" : "cfg_v2_1";
    assert(__real_fdb_kv_get_obj(&db, key, &kv));
    assert(kv.status == (fault == BEFORE_MARKER ? FDB_KV_PRE_WRITE : FDB_KV_WRITE));
    assert(kv.value_len == CONFIG_STORE_RECORD_SIZE && kv.crc_is_ok);
    bad_kv_crc = fault == BAD_KV_CRC ? key : NULL;
    const char *prior_key = slot == 0 ? "cfg_v2_1" : "cfg_v2_0";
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
    0, 1, 0, 0, 0, 37, 1, 16, 1, 0x10, 0, 15, 30,
    1, 244, 0, 100, 0, 140, 0, 2, 0, 0x80, 0, 1, 0, 15,
    'W', 'i', 'd', 'e', 'T', 'e', 'm', 'p', 0, 0, 0, 0, 0, 0, 0, 0
};
static const uint8_t fc03[] = {0, 2, 0, 0, 0, 6, 1, 3, 1, 0x10, 0, 15};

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
        assert(fdb_kv_del(&db, "cfg_v2_0") == FDB_NO_ERR);

    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    hidden_key = slot ? "cfg_v2_1" : "cfg_v2_0";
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
    assert(fdb_kv_del(&db, "cfg_v2_0") == FDB_NO_ERR);
    hidden_key = "cfg_v2_1";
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
    hidden_key = "cfg_v2_1";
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
    assert(!memcmp(reply + 9, fc16 + 13, CONFIG_STORE_PAYLOAD_BYTES) && set_calls == 2);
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
    toggle_peer = slot == 0 ? "cfg_v2_1" : "cfg_v2_0";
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
    hidden_key = "cfg_v2_0";
    assert(config_store_reply(fc03, sizeof(fc03), guarded_read, guarded_write, reply) == 9);
    assert(reply[7] == 0x83 && reply[8] == 4 && wire_cache.verify_pending);
    assert(config_store_reply(fc16, sizeof(fc16), guarded_read, guarded_write, reply) == 9);
    assert(reply[7] == 0x90 && reply[8] == 4 && set_calls == 1);
    hidden_key = NULL;
    assert(config_store_reply(fc03, sizeof(fc03), guarded_read, guarded_write, reply) == sizeof(reply));
    assert(!memcmp(reply + 9, fc16 + 13, CONFIG_STORE_PAYLOAD_BYTES) && !wire_cache.verify_pending && set_calls == 1);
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
    assert(fdb_kv_get_blob(&db, "cfg_v2_0", fdb_blob_make(&blob, record, sizeof(record))) == sizeof(record));
    memset(record + 2, 0xff, 4);
    update_record_crc(record);
    assert(fdb_kv_set_blob(&db, "cfg_v2_0", fdb_blob_make(&blob, record, sizeof(record))) == FDB_NO_ERR);
    set_calls = 0;
    next.brightness = 15;
    fail_read = 1;
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(cache.verify_pending && cache.verify_mask == 2 && cache.next_generation == 0);
    hidden_key = "cfg_v2_0"; /* A wrapped generation zero still needs its predecessor. */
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

    /* A=7 is stale. Missing B=9 must not allow a false successful no-op.
     * Residual Risk #6(a) & Gap #11: read must also fail while suspect. */
    hidden_key = "cfg_v2_1";
    assert(config_store_flashdb_write_production(&db, &cache, &a) == CONFIG_STORE_IO_ERROR);
    assert(!set_calls && !cache.verify_pending && cache.storage_suspect);
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    assert(!set_calls && !cache.verify_pending && cache.storage_suspect);
    hidden_key = NULL;
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
    assert(!cache.storage_suspect && out.brightness == 9);

    /* Failed before commit: even a valid A is older than the confirmed B. */
    fail_write = 1;
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    fail_write = 0;
    hidden_key = "cfg_v2_1";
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
    assert(!fail_marker && !cache.verify_pending && cache.storage_suspect);
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
    assert(!cache.storage_suspect && out.brightness == 9);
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
    assert(__real_fdb_kv_get_obj(&db, "cfg_v2_0", &kv));
    const uint32_t hdr_addr = kv.addr.start;
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);

    /* Subtest A: one-shot all-FF header read in read_kv() during startup scan. */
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
    assert(!fdb_kv_get_obj(&db, "cfg_v2_0", &kv));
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

/* Gap #3 & #17: exactly one key cached, other missing -> early return to get_obj. */
static void test_single_cached_early_return(void)
{
    char dir[] = "widetemp-1cache-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStore a = config_store_default, b = a, out;
    b.brightness = 21;
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &a) == CONFIG_STORE_OK);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);

    struct fdb_kv kv = {0};
    flash_read_calls = 0;
    assert(!__real_fdb_kv_get_obj(&db, "cfg_v2_1", &kv));
    const unsigned single_miss = flash_read_calls;
    assert(single_miss > 0);

    /* Warm cache for cfg_v1_0 only; cfg_v1_1 does not exist. */
    assert(__real_fdb_kv_get_obj(&db, "cfg_v2_0", &kv));
    bool present = false, both_invalid = true;
    flash_read_calls = 0;
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    const unsigned one_cached_reads = flash_read_calls;
    assert(present && !both_invalid && out.brightness == a.brightness);
    /* Single-cached early return uses fdb_kv_get_obj for the miss plus
     * production_keys_absent() for the missing slot (< 3 * single_miss). */
    assert(one_cached_reads > 0 && one_cached_reads < 3 * single_miss);

    /* Unpersisted cache with one valid slot visible exercises the
     * persisted-mismatch precondition guard in config_store.c:191-196
     * (first-save peer conflict is covered separately by test_reappearing_peer). */
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &a);
    set_calls = 0;
    assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_IO_ERROR);
    assert(set_calls == 0 && cache.storage_suspect);
    printf("single-cached early return passed: single_miss=%u one_cached=%u\n",
           single_miss, one_cached_reads);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

/* Gap #4: FDB_SAVED_FULL and FDB_INIT_FAILED must not set verify_mask/verify_pending. */
static void test_write_slot_precondition_errors(void)
{
    char dir[] = "widetemp-werr-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStore a = config_store_default, b = a, out;
    b.brightness = 33;
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &a);
    assert(config_store_flashdb_write_production(&db, &cache, &a) == CONFIG_STORE_OK);

    const fdb_err_t errs[2] = { FDB_SAVED_FULL, FDB_INIT_FAILED };
    for (unsigned i = 0; i < 2; ++i) {
        forced_set_err = errs[i];
        assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_IO_ERROR);
        assert(!cache.verify_pending && cache.verify_mask == 0 && cache.storage_suspect);
        assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK);
        assert(!cache.storage_suspect && out.brightness == a.brightness);
    }
    assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_OK);
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK && out.brightness == 33);
    printf("write_slot FDB_SAVED_FULL / FDB_INIT_FAILED passed\n");
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

/* Gap #7: scan_uncached_slots() finding wrong-length or non-WRITE status slots. */
static void test_scan_uncached_bad_slots(void)
{
    char dir[] = "widetemp-badscan-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    uint8_t short_rec[12] = {0};
    struct fdb_blob blob;
    assert(fdb_kv_set_blob(&db, "cfg_v2_0", fdb_blob_make(&blob, short_rec, sizeof(short_rec))) == FDB_NO_ERR);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);

    /* Wrong-length slot found by uncached scan -> invalid (not missing). */
    ConfigStore out;
    bool present = true, both_invalid = true;
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(!present && !both_invalid);

    assert(fdb_kv_set_blob(&db, "cfg_v2_1", fdb_blob_make(&blob, short_rec, sizeof(short_rec))) == FDB_NO_ERR);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(!present && both_invalid);

    /* Wrong-length records are returned by uncached scan (fdb_kv_iterate).
     * Because fdb_kv_iterate() filters out non-FDB_KV_WRITE records
     * (fdb_kvdb.c:1883), uncached scan cannot surface PRE_WRITE; PRE_WRITE
     * rejection is exercised on the hot-cache read_slot() path below. */
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
    char dir2[] = "widetemp-badpre-XXXXXX";
    assert(make_test_dir(dir2));
    open_db(&db, dir2);
    ConfigStore a = config_store_default, b = a;
    b.brightness = 19;
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &a);
    assert(config_store_flashdb_write_production(&db, &cache, &a) == CONFIG_STORE_OK);
    fail_marker = 1;
    assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_IO_ERROR);
    /* With cache hot on the PRE_WRITE key, read_slot() must reject it. */
    struct fdb_kv pre_kv = {0};
    assert(__real_fdb_kv_get_obj(&db, "cfg_v2_1", &pre_kv) && pre_kv.status == FDB_KV_PRE_WRITE);
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_IO_ERROR);
    /* Once cache is cleared, fdb_kv_iterate() skips PRE_WRITE and uncached
     * scan preserves committed slot 0. */
    clear_kv_cache(&db);
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(present && !both_invalid && out.brightness == a.brightness);
    printf("scan_uncached_slots wrong-length & PRE_WRITE passed\n");
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir2);
}

/* Gap #10: PRE_DELETE landed with error -> reopen, subsequent save, and GC. */
static void test_pre_delete_failed_reopen_and_gc(void)
{
    char dir[] = "widetemp-predel-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStore a = config_store_default, b = a, out;
    b.brightness = 12;
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &a);
    assert(config_store_flashdb_write_production(&db, &cache, &a) == CONFIG_STORE_OK);
    assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_OK);

    b.brightness = 24;
    fail_marker = 3;
    assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_IO_ERROR);
    assert(!cache.verify_pending && cache.storage_suspect);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, NULL)
           == CONFIG_STORE_OK && out.brightness == 12);

    config_store_cache_seed(&cache, CONFIG_STORE_OK, true, &out, NULL);
    b.brightness = 25;
    fail_marker = 3;
    assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_IO_ERROR);
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_OK && out.brightness == 12);

    const uint32_t start_oldest = db.parent.oldest_addr;
    unsigned oldest_changes = 0;
    uint32_t prev_oldest = start_oldest;
    unsigned final_b = 12;
    for (unsigned i = 0; i < 220; ++i) {
        b.brightness = (uint16_t)(10 + (i % 75));
        final_b = b.brightness;
        assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_OK);
        if (db.parent.oldest_addr != prev_oldest) {
            ++oldest_changes;
            prev_oldest = db.parent.oldest_addr;
        }
    }
    assert(oldest_changes >= 1);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    assert(config_store_flashdb_load_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, NULL)
           == CONFIG_STORE_OK && out.brightness == final_b);
    printf("PRE_DELETE failed reopen & GC passed: oldest_changes=%u final=%u\n",
           oldest_changes, final_b);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

/* Gap #12: exercise GC move_kv()/do_gc() under PRE_DELETE error and all-FF
 * header read. Because vendored FlashDB move_kv() ignores del_kv()'s error
 * return (fdb_kvdb.c:1010-1012), the PRE_DELETE subtest asserts that the
 * wrapper never writes ERR_HDR, that GC actually ran (oldest_addr moved),
 * and reports the observed reload state; the all-FF header subtest asserts
 * err_hdr_writes == 0 and that the active production config survives reopen. */
static void test_gc_spi_faults(void)
{
    char dir[] = "widetemp-gcflt-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStore cfg = config_store_default, out;
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &cfg);
    assert(config_store_flashdb_write_production(&db, &cache, &cfg) == CONFIG_STORE_OK);

    /* Advance until the very next save is about to trigger GC. */
    const uint32_t start_oldest = db.parent.oldest_addr;
    unsigned pre_saves = 0;
    while (pre_saves < 195 && db.parent.oldest_addr == start_oldest) {
        cfg.brightness = (uint16_t)(10 + (pre_saves % 70));
        assert(config_store_flashdb_write_production(&db, &cache, &cfg) == CONFIG_STORE_OK);
        ++pre_saves;
    }
    /* Subtest A: inject PRE_DELETE failure around GC, ensure GC runs. */
    err_hdr_writes = 0;
    fail_marker = 3;
    cfg.brightness = 88;
    const ConfigStoreResult r1 = config_store_flashdb_write_production(&db, &cache, &cfg);
    assert(err_hdr_writes == 0);
    unsigned gc_moves = 0;
    while (gc_moves < 15 && db.parent.oldest_addr == start_oldest) {
        cfg.brightness = (uint16_t)(50 + gc_moves);
        (void)config_store_flashdb_write_production(&db, &cache, &cfg);
        ++gc_moves;
    }
    assert(db.parent.oldest_addr != start_oldest);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir);
    bool present = false, both_invalid = false;
    const ConfigStoreResult reload = config_store_flashdb_load_state(
        &db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, &present, &both_invalid);
    printf("GC PRE_DELETE fault observation: pre_saves=%u gc_moves=%u r1=%d reload=%d present=%d both_invalid=%d bright=%u err_hdr=%u\n",
           pre_saves, gc_moves, (int)r1, (int)reload, present, both_invalid, (unsigned)out.brightness, err_hdr_writes);
    assert(err_hdr_writes == 0);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);

    /* Subtest B: one-shot all-FF header read during a GC-triggering save. */
    char dir2[] = "widetemp-gcff-XXXXXX";
    assert(make_test_dir(dir2));
    open_db(&db, dir2);
    cfg = config_store_default;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &cfg);
    assert(config_store_flashdb_write_production(&db, &cache, &cfg) == CONFIG_STORE_OK);
    const uint32_t start_oldest2 = db.parent.oldest_addr;
    unsigned pre2 = 0;
    while (pre2 < 195 && db.parent.oldest_addr == start_oldest2) {
        cfg.brightness = (uint16_t)(15 + (pre2 % 60));
        assert(config_store_flashdb_write_production(&db, &cache, &cfg) == CONFIG_STORE_OK);
        ++pre2;
    }
    struct fdb_kv active_kv = {0};
    assert(__real_fdb_kv_get_obj(&db, "cfg_v2_0", &active_kv) ||
           __real_fdb_kv_get_obj(&db, "cfg_v2_1", &active_kv));
    ff_hdr_addr = active_kv.addr.start;
    ff_hdr_hits = 1;
    ff_hdr_min_size = 16;
    ff_hdr_max_size = 28;
    err_hdr_writes = 0;
    unsigned gc_ff_saves = 0;
    while (gc_ff_saves < 15 && db.parent.oldest_addr == start_oldest2) {
        cfg.brightness = (uint16_t)(40 + gc_ff_saves);
        (void)config_store_flashdb_write_production(&db, &cache, &cfg);
        ++gc_ff_saves;
    }
    ff_hdr_hits = 0;
    ff_hdr_min_size = 0;
    ff_hdr_max_size = 0;
    assert(db.parent.oldest_addr != start_oldest2);
    assert(err_hdr_writes == 0);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db(&db, dir2);
    present = false;
    both_invalid = true;
    const ConfigStoreResult reload2 = config_store_flashdb_load_state(
        &db, CONFIG_STORE_FLASHDB_PRODUCTION, &out, &present, &both_invalid);
    assert(reload2 == CONFIG_STORE_OK && present && !both_invalid);
    printf("GC all-FF header passed: pre=%u gc_ff_saves=%u bright=%u err_hdr=%u\n",
           pre2, gc_ff_saves, (unsigned)out.brightness, err_hdr_writes);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir2);
}

/* Gap #15, #16, #17: near-full 1 MiB (256-sector, ~910 KiB payload) read counts & monotonic timings. */
static void test_full_1mib_missing_and_pending_reads(void)
{
    char dir[] = "widetemp-1m-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db_sized(&db, dir, 4096, 1024 * 1024);
    assert(fdb_kv_set(&db, "kv_blob_setting", "legacy") == FDB_NO_ERR);
    char pad[3700];
    memset(pad, 'x', sizeof(pad));
    struct fdb_blob blob;
    const unsigned scratch_count = 246; /* ~910 KiB across ~246 of 256 sectors */
    for (unsigned i = 0; i < scratch_count; ++i) {
        char key[32];
        snprintf(key, sizeof(key), "scratch_%03u", i);
        assert(fdb_kv_set_blob(&db, key, fdb_blob_make(&blob, pad, sizeof(pad))) == FDB_NO_ERR);
    }
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db_sized(&db, dir, 4096, 1024 * 1024);

    struct fdb_kv kv = {0};
    flash_read_calls = 0;
    double t0 = monotonic_ms();
    assert(!fdb_kv_get_obj(&db, "cfg_v2_0", &kv));
    const unsigned single_miss = flash_read_calls;
    const double single_miss_ms = monotonic_ms() - t0;
    assert(single_miss > 0);

    ConfigStore out;
    bool present = true, both_invalid = true;
    flash_read_calls = 0;
    t0 = monotonic_ms();
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    const unsigned both_missing = flash_read_calls;
    const double both_missing_ms = monotonic_ms() - t0;
    assert(!present && !both_invalid);
    assert(both_missing > single_miss && both_missing < 3 * single_miss);

    /* Single slot present, other missing after cold reopen (empty cache). */
    ConfigStore a = config_store_default, b = a;
    b.brightness = 14;
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &a) == CONFIG_STORE_OK);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    open_db_sized(&db, dir, 4096, 1024 * 1024);
    flash_read_calls = 0;
    t0 = monotonic_ms();
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    const unsigned one_missing = flash_read_calls;
    const double one_missing_ms = monotonic_ms() - t0;
    assert(present && !both_invalid && out.brightness == a.brightness);
    assert(one_missing > single_miss && one_missing < 3 * single_miss);

    /* Both slots cached. */
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &b) == CONFIG_STORE_OK);
    flash_read_calls = 0;
    t0 = monotonic_ms();
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    const unsigned both_cached = flash_read_calls;
    const double both_cached_ms = monotonic_ms() - t0;
    assert(present && out.brightness == 14 && both_cached < single_miss);

    /* verify_pending with cfg_v1_0 actually deleted while cfg_v1_1 stays cached:
     * forces early return from scan_uncached_slots() and a real 256-sector scan. */
    assert(fdb_kv_del(&db, "cfg_v2_0") == FDB_NO_ERR);
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, true, &b, NULL);
    config_store_cache_commit(&cache, CONFIG_STORE_IO_ERROR, &a);
    cache.verify_mask = 1;
    cache.next_generation = 2;
    flash_read_calls = 0;
    t0 = monotonic_ms();
    assert(config_store_flashdb_read_production(&db, &cache, &out) == CONFIG_STORE_IO_ERROR);
    const unsigned pending_miss = flash_read_calls;
    const double pending_miss_ms = monotonic_ms() - t0;
    printf("1MiB near-full (%u KiB) reads: single_miss=%u (%.2fms) both_missing=%u (%.2fms) one_missing=%u (%.2fms) both_cached=%u (%.2fms) pending_miss=%u (%.2fms)\n",
           (unsigned)((scratch_count * sizeof(pad)) / 1024),
           single_miss, single_miss_ms, both_missing, both_missing_ms,
           one_missing, one_missing_ms, both_cached, both_cached_ms,
           pending_miss, pending_miss_ms);
    fflush(stdout);
    assert(pending_miss >= single_miss / 2 && pending_miss <= 2 * single_miss);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db_sectors(dir, 256);
}

/* Gap #20: guarded save cache/slot mismatch in both directions. */
static void test_guarded_cache_slot_mismatch_fdb(void)
{
    char dir[] = "widetemp-mism-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStore a = config_store_default, b = a;
    b.brightness = 17;
    ConfigStoreCache cache;

    /* Direction 1: cache claims persisted, both slots absent. */
    config_store_cache_seed(&cache, CONFIG_STORE_OK, true, &a, NULL);
    set_calls = 0;
    assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_IO_ERROR);
    assert(set_calls == 0 && cache.storage_suspect);

    /* Direction 2: cache claims unpersisted, one valid slot visible. */
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &a) == CONFIG_STORE_OK);
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &a);
    set_calls = 0;
    assert(config_store_flashdb_write_production(&db, &cache, &b) == CONFIG_STORE_IO_ERROR);
    assert(set_calls == 0 && cache.storage_suspect);
    printf("guarded cache/slot mismatch (FlashDB) passed\n");
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

/* Gap #21: kv_status_is_pre_write() read error and first/second byte mismatch. */
static void test_status_double_read_faults(void)
{
    char dir[] = "widetemp-stread-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStore a = config_store_default, next = a, out;
    a.brightness = 15;
    next.brightness = 22;
    ConfigStoreCache cache;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &a);
    assert(config_store_flashdb_write_production(&db, &cache, &a) == CONFIG_STORE_OK);
    struct fdb_kv kv = {0};
    assert(__real_fdb_kv_get_obj(&db, "cfg_v2_0", &kv));
    const uint32_t hdr_addr = kv.addr.start;

    /* Leave a genuine PRE_WRITE record on cfg_v1_1 so recovery calls kv_status_is_pre_write(). */
    fail_marker = 1;
    assert(config_store_flashdb_write_production(&db, &cache, &next) == CONFIG_STORE_IO_ERROR);
    struct fdb_kv pre = {0};
    assert(__real_fdb_kv_get_obj(&db, "cfg_v2_1", &pre));
    assert(pre.status == FDB_KV_PRE_WRITE);
    const uint32_t pre_addr = pre.addr.start;
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);

    /* Subtest A: FDB_READ_ERR during status double-read blocks ERR_HDR write. */
    status_fault_addr = pre_addr;
    status_read_err_hits = 1;
    status_mismatch_hits = 0;
    err_hdr_writes = 0;
    open_db(&db, dir);
    assert(err_hdr_writes == 0 && status_read_err_hits == 0);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);

    /* Subtest B: mismatched 1st vs 2nd status byte blocks ERR_HDR write. */
    status_fault_addr = pre_addr;
    status_read_err_hits = 0;
    status_mismatch_hits = 1;
    status_mismatch_seq = 0;
    err_hdr_writes = 0;
    open_db(&db, dir);
    assert(err_hdr_writes == 0 && status_mismatch_hits == 0);
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);

    /* Subtest C: once faults clear, genuine PRE_WRITE recovers and original record loads. */
    status_fault_addr = 0;
    err_hdr_writes = 0;
    open_db(&db, dir);
    assert(err_hdr_writes == 1);
    bool present = false, both_invalid = true;
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           &present, &both_invalid) == CONFIG_STORE_OK);
    assert(present && !both_invalid && out.brightness == 15);
    (void)hdr_addr;
    printf("status double-read error/mismatch passed\n");
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

/* Follow-up to #1: double all-FF payload read must return IO_ERROR, not fall back. */
static void test_double_all_ff_payload_read(void)
{
    char dir[] = "widetemp-allff-XXXXXX";
    assert(make_test_dir(dir));
    struct fdb_kvdb db;
    open_db(&db, dir);
    ConfigStore a = config_store_default, b = a, out;
    b.brightness = 9;
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &a) == CONFIG_STORE_OK);
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &b) == CONFIG_STORE_OK);
    struct fdb_kv kv = {0};
    assert(__real_fdb_kv_get_obj(&db, "cfg_v2_1", &kv));

    all_ff_payload_addr = kv.addr.value;
    out.brightness = 42;
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           NULL, NULL) == CONFIG_STORE_IO_ERROR);
    assert(out.brightness == 42);
    all_ff_payload_addr = 0;
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &out,
                                           NULL, NULL) == CONFIG_STORE_OK);
    assert(out.brightness == 9);
    printf("double all-FF payload rejected as IO_ERROR passed\n");
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    remove_db(dir);
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    assert(_set_fmode(_O_BINARY) == 0);
#endif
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
        test_single_cached_early_return();
        test_write_slot_precondition_errors();
        test_scan_uncached_bad_slots();
        test_pre_delete_failed_reopen_and_gc();
        test_gc_spi_faults();
        test_full_1mib_missing_and_pending_reads();
        test_guarded_cache_slot_mismatch_fdb();
        test_status_double_read_faults();
        test_double_all_ff_payload_read();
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
    fprintf(stderr, "Usage: %s --faults|--commit\n", argv[0]);
    return 2;
}
