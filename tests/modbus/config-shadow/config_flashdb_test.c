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

int main(void)
{
    char dir[] = "/tmp/widetemp-fdb-XXXXXX";
    assert(mkdtemp(dir));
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
    ConfigStore production = b;
    production.brightness = 15;
    assert(config_store_flashdb_save_domain(&db, CONFIG_STORE_FLASHDB_PRODUCTION, &production) == CONFIG_STORE_OK);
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
