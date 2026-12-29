// SPDX-License-Identifier: GPL-3.0-or-later
/* Separate processes exercise the FlashDB startup scan without a clean shutdown. */
#include "config_store_flashdb.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

static struct fdb_kvdb db;
static ConfigStoreCache cache;
static unsigned step, cut, prefix, commit, erases;
static bool large, recording, payload_written;
static const char running_key[] = "kv_blob_running";
static bool interrupt_running;
static const uint8_t write_request[] = {
    0, 1, 0, 0, 0, 37, 1, 16, 1, 0x10, 0, 15, 30,
    1, 244, 0, 100, 0, 140, 0, 2, 0, 0x80, 0, 1, 0, 15,
    'W', 'i', 'd', 'e', 'T', 'e', 'm', 'p', 0, 0, 0, 0, 0, 0, 0, 0
};

static void boundary(void)
{
    if (recording && ++step == cut)
        _exit(86); /* No deinit, recovery or application cleanup. */
}

fdb_err_t __real__fdb_file_write(fdb_db_t, uint32_t, const void *, size_t, bool);
fdb_err_t __wrap__fdb_file_write(fdb_db_t parent, uint32_t addr, const void *buf, size_t size, bool sync)
{
    const bool payload = recording && size == CONFIG_STORE_RECORD_SIZE &&
        !memcmp((const uint8_t *)buf + 6, write_request + 13, 2 * CONFIG_STORE_FIELDS);
    if (payload && prefix) {
        assert(prefix < size);
        assert(__real__fdb_file_write(parent, addr, buf, prefix, sync) == FDB_NO_ERR);
        _exit(87);
    }
    const fdb_err_t result = __real__fdb_file_write(parent, addr, buf, size, sync);
    assert(result == FDB_NO_ERR);
    if (interrupt_running && size == sizeof(running_key) - 1 &&
        !memcmp(buf, running_key, size))
        _exit(88);
    payload_written |= payload;
    boundary();
    return result;
}

fdb_err_t __real__fdb_file_erase(fdb_db_t, uint32_t, size_t);
fdb_err_t __wrap__fdb_file_erase(fdb_db_t parent, uint32_t addr, size_t size)
{
    const fdb_err_t result = __real__fdb_file_erase(parent, addr, size);
    assert(result == FDB_NO_ERR);
    if (recording)
        ++erases;
    boundary();
    return result;
}

fdb_err_t __real__fdb_write_status(fdb_db_t, uint32_t, uint8_t *, size_t, size_t, bool);
fdb_err_t test_write_status(fdb_db_t parent, uint32_t addr, uint8_t *table,
                            size_t count, size_t index, bool sync)
{
    const fdb_err_t result = __real__fdb_write_status(parent, addr, table, count, index, sync);
    /* GC can commit other keys. Locate the first commit after the FC16 payload. */
    if (recording && payload_written && !commit && count == FDB_KV_STATUS_NUM && index == FDB_KV_WRITE) {
        assert(result == FDB_NO_ERR);
        commit = step;
    }
    return result;
}

static ConfigStoreResult read_config(ConfigStore *out)
{
    return config_store_flashdb_read_production(&db, &cache, out);
}

static ConfigStoreResult write_config(const ConfigStore *next)
{
    return config_store_flashdb_write_production(&db, &cache, next);
}

static void open_db(void)
{
    bool file = true;
    uint32_t sector = 4096, size = (large ? 256 : 4) * sector;
    memset(&db, 0, sizeof(db));
    fdb_kvdb_control(&db, FDB_KVDB_CTRL_SET_SEC_SIZE, &sector);
    fdb_kvdb_control(&db, FDB_KVDB_CTRL_SET_MAX_SIZE, &size);
    fdb_kvdb_control(&db, FDB_KVDB_CTRL_SET_FILE_MODE, &file);
    assert(fdb_kvdb_init(&db, "restart", ".", NULL, NULL) == FDB_NO_ERR);
}

/* Opaque fixtures exercise migration, independent of the board's struct layout. */
static void other_keys(bool seed)
{
    static const char *const keys[] = {
        "first", "kv_blob_record", "kv_blob_running", "node_info", "calibration"
    };
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        uint8_t data[96], out[96];
        struct fdb_blob blob;
        for (unsigned j = 0; j < sizeof(data); ++j)
            data[j] = (uint8_t)(j * 13 + i * 29);
        if (seed)
            assert(fdb_kv_set_blob(&db, keys[i], fdb_blob_make(&blob, data, sizeof(data))) == FDB_NO_ERR);
        assert(fdb_kv_get_blob(&db, keys[i], fdb_blob_make(&blob, out, sizeof(out))) == sizeof(out));
        assert(!memcmp(data, out, sizeof(data)));
    }
}

static void verify(bool persisted, const uint8_t *expected)
{
    ConfigStore saved, fallback = config_store_default;
    bool present, both_invalid;
    fallback.brightness = 13;
    assert(config_store_flashdb_load_state(&db, CONFIG_STORE_FLASHDB_PRODUCTION,
            &saved, &present, &both_invalid) == CONFIG_STORE_OK);
    assert(!both_invalid && present == persisted);
    config_store_cache_seed(&cache, CONFIG_STORE_OK, present, &saved, &fallback);
    const uint8_t read[] = {0, 2, 0, 0, 0, 6, 1, 3, 1, 0x10, 0, 15};
    uint8_t reply[CONFIG_STORE_REPLY_CAPACITY];
    assert(config_store_reply(read, sizeof(read), read_config, write_config, reply) == sizeof(reply));
    assert(!memcmp(reply + 9, expected, 2 * CONFIG_STORE_FIELDS));
    struct fdb_blob blob;
    char legacy[6];
    assert(fdb_kv_get_blob(&db, "kv_blob_setting", fdb_blob_make(&blob, legacy, sizeof(legacy))) == 6);
    assert(!memcmp(legacy, "legacy", 6));
    if (large)
        other_keys(false);
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    assert(_set_fmode(_O_BINARY) == 0);
#endif
    large = argc == 5 && !strcmp(argv[4], "--full");
    assert(argc == 4 || large);
    const unsigned count = (unsigned)atoi(argv[2]);
    const unsigned arg = (unsigned)atoi(argv[3]);
    const uint8_t old[] = {
        1, 44, 0, 80, 0, 120, 0, 8, 0, 0, 0, 0, 0, 13,
        'W', 'i', 'd', 'e', 'T', 'e', 'm', 'p', 0, 0, 0, 0, 0, 0, 0, 0
    };
    uint8_t reply[CONFIG_STORE_REPLY_CAPACITY];
    open_db();
    if (!strcmp(argv[1], "running-cut") || !strcmp(argv[1], "running-check")) {
        struct fdb_blob blob;
        uint32_t previous[6] = {18589, 0, 18567, 0, 427, 0};
        uint32_t pending[6] = {18590, 0, 18568, 0, 427, 0};
        uint32_t recovered[6] = {0};
        if (!strcmp(argv[1], "running-cut")) {
            assert(fdb_kv_set_blob(&db, running_key, fdb_blob_make(&blob, previous, sizeof(previous))) == FDB_NO_ERR);
            interrupt_running = true;
            fdb_kv_set_blob(&db, running_key, fdb_blob_make(&blob, pending, sizeof(pending)));
            abort();
        }
        assert(fdb_kv_get_blob(&db, running_key, fdb_blob_make(&blob, recovered, sizeof(recovered))) == sizeof(previous));
        assert(!memcmp(previous, recovered, sizeof(previous)));
    } else if (!strcmp(argv[1], "seed")) {
        assert(fdb_kv_set(&db, "kv_blob_setting", "legacy") == FDB_NO_ERR);
        if (large) {
            other_keys(true);
            /* Leave insufficient room for a configuration in each padding sector. */
            uint8_t pad[3930] = {0};
            struct fdb_blob blob;
            for (unsigned i = 0; i < 252; ++i) {
                pad[0] = (uint8_t)i;
                assert(fdb_kv_set_blob(&db, "scratch", fdb_blob_make(&blob, pad, sizeof(pad))) == FDB_NO_ERR);
            }
        }
        ConfigStore prior = config_store_default;
        config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &prior);
        for (unsigned i = count; i; --i) {
            prior.brightness = 12 + i % 2;
            assert(write_config(&prior) == CONFIG_STORE_OK);
        }
        verify(count != 0, old);
    } else if (!strcmp(argv[1], "write") || !strcmp(argv[1], "tear")) {
        verify(count != 0, old);
        if (!strcmp(argv[1], "tear"))
            prefix = arg;
        else
            cut = arg;
        recording = true;
        assert(config_store_reply(write_request, sizeof(write_request), read_config, write_config, reply) == 12);
        recording = false;
        assert(commit && !cut && !prefix);
        printf("%u %u %u %u\n", step, commit, erases, (unsigned)CONFIG_STORE_RECORD_SIZE);
    } else {
        assert(!strcmp(argv[1], "check"));
        verify(arg || count, arg ? write_request + 13 : old);
        uint8_t next[sizeof(write_request)];
        memcpy(next, write_request, sizeof(next));
        next[26] = 42;
        assert(config_store_reply(next, sizeof(next), read_config, write_config, reply) == 12);
        assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
        open_db();
        verify(true, next + 13);
    }
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
}
