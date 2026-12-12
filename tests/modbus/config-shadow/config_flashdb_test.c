// SPDX-License-Identifier: GPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "config_store_flashdb.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "fdb_low_lvl.h"

#if defined(__linux__)
#include <signal.h>
#include <sys/resource.h>
#endif

static void test_posix_file_erase(const char *dir)
{
    struct fdb_db disk = {0};
    char path[128], readback[34], invalid_dir[256];
    int fd;

    disk.name = "erase";
    disk.sec_size = 4096;
    disk.file_mode = true;
    disk.storage.dir = dir;
    for (size_t i = 0; i < FDB_FILE_CACHE_TABLE_SIZE; ++i) {
        disk.cur_file[i] = -1;
        disk.cur_file_sec[i] = UINT32_MAX;
    }

    assert(snprintf(path, sizeof(path), "%s/erase.fdb.0", dir) > 0);
    assert(_fdb_flash_erase(&disk, 0, 33) == FDB_NO_ERR);
    fd = open(path, O_RDONLY);
    assert(fd >= 0);
    assert(read(fd, readback, sizeof(readback)) == 33);
    assert(close(fd) == 0);
    for (size_t i = 0; i < 33; ++i)
        assert((unsigned char)readback[i] == 0xFF);

    memset(invalid_dir, 'x', sizeof(invalid_dir) - 1);
    invalid_dir[sizeof(invalid_dir) - 1] = '\0';
    disk.storage.dir = invalid_dir;
    assert(_fdb_flash_erase(&disk, 0, 33) == FDB_ERASE_ERR);
    disk.storage.dir = dir;

#if defined(__linux__)
    {
        struct sigaction ignore = {0}, old_signal;
        struct rlimit original, limited;
        struct stat actual;

        ignore.sa_handler = SIG_IGN;
        assert(sigemptyset(&ignore.sa_mask) == 0);
        assert(sigaction(SIGXFSZ, &ignore, &old_signal) == 0);
        assert(getrlimit(RLIMIT_FSIZE, &original) == 0);
        assert(original.rlim_max >= 17);
        limited = original;
        limited.rlim_cur = 17;
        assert(setrlimit(RLIMIT_FSIZE, &limited) == 0);
        /* Linux limits the first write and rejects the next. */
        assert(_fdb_flash_erase(&disk, 0, 33) == FDB_ERASE_ERR);
        assert(setrlimit(RLIMIT_FSIZE, &original) == 0);
        assert(sigaction(SIGXFSZ, &old_signal, NULL) == 0);
        assert(stat(path, &actual) == 0 && actual.st_size == 17);
    }
#endif

    for (size_t i = 0; i < FDB_FILE_CACHE_TABLE_SIZE; ++i) {
        if (disk.cur_file[i] >= 0) {
            assert(close(disk.cur_file[i]) == 0);
        }
    }
    assert(unlink(path) == 0);
}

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

int main(void)
{
    char dir[] = "/tmp/widetemp-fdb-XXXXXX";
    assert(mkdtemp(dir));
    test_posix_file_erase(dir);
    struct fdb_kvdb db = {0};
    ConfigStore a = config_store_default, b = a, out = {0};
    struct fdb_blob legacy;
    bool present = true;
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
    assert(fdb_kvdb_deinit(&db) == FDB_NO_ERR);
    for (unsigned i = 0; i < 4; ++i) {
        char path[128];
        snprintf(path, sizeof(path), "%s/params.fdb.%u", dir, i);
        (void)unlink(path);
    }
    assert(rmdir(dir) == 0);
    puts("whole configuration persisted through vendored FlashDB and reopened");
}
