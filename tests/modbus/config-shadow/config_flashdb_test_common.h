// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_CONFIG_FLASHDB_TEST_COMMON_H
#define WIDETEMP_CONFIG_FLASHDB_TEST_COMMON_H

#define _POSIX_C_SOURCE 200809L
#include "config_store_flashdb.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
static inline char *make_test_dir(char *path)
{
    return _mktemp_s(path, strlen(path) + 1) == 0 && _mkdir(path) == 0 ? path : NULL;
}
#else
#include <unistd.h>
#define make_test_dir mkdtemp
#endif

static inline void open_db_sized(struct fdb_kvdb *db, const char *path,
                                 uint32_t sector, uint32_t size)
{
    bool file = true;
    memset(db, 0, sizeof(*db));
    fdb_kvdb_control(db, FDB_KVDB_CTRL_SET_SEC_SIZE, &sector);
    fdb_kvdb_control(db, FDB_KVDB_CTRL_SET_MAX_SIZE, &size);
    fdb_kvdb_control(db, FDB_KVDB_CTRL_SET_FILE_MODE, &file);
    assert(fdb_kvdb_init(db, "params", path, NULL, NULL) == FDB_NO_ERR);
}

static inline void open_db(struct fdb_kvdb *db, const char *path)
{
    open_db_sized(db, path, 4096, 16384);
}

static inline void remove_db_sectors(const char *dir, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        char path[128];
        snprintf(path, sizeof(path), "%s/params.fdb.%u", dir, i);
        (void)unlink(path);
    }
    assert(rmdir(dir) == 0);
}

static inline void remove_db(const char *dir)
{
    remove_db_sectors(dir, 4);
}

#endif
