// SPDX-License-Identifier: GPL-3.0-or-later
#include "config_store.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t slots[2][CONFIG_STORE_RECORD_SIZE];
    unsigned writes;
    bool read_fail;
    size_t write_count;
} Storage;

static int read_record(void *ctx, unsigned slot, uint8_t out[CONFIG_STORE_RECORD_SIZE])
{
    Storage *s = ctx;
    if (s->read_fail) return -1;
    memcpy(out, s->slots[slot], CONFIG_STORE_RECORD_SIZE);
    return 1;
}

static bool write_record(void *ctx, unsigned slot, const uint8_t in[CONFIG_STORE_RECORD_SIZE])
{
    Storage *s = ctx;
    ++s->writes;
    /* A write erases the inactive fake slot before any programming. */
    memset(s->slots[slot], 0xff, CONFIG_STORE_RECORD_SIZE);
    memcpy(s->slots[slot], in, s->write_count);
    return s->write_count == CONFIG_STORE_RECORD_SIZE;
}

static void test_codec(void)
{
    uint8_t f[CONFIG_STORE_FC16_WRITE_SIZE] = {
        0x12, 0x34, 0, 0, 0, 25, 1, 16, 1, 0x10, 0, 9, 18,
        0, 'B', 0x02, 0x08, 0, 80, 0, 120, 0, 0, 0, 0x80, 0, 1, 0, 3, 0, 100
    };
    ConfigStore config = config_store_default;
    assert(config_store_decode_fc16(f, sizeof(f), &config));
    assert(config.reserved0 == 'B' && config.smoke == 520 && config.warn == 80 && config.alarm == 120);
    assert(config.mask_hi == 0 && config.mask_lo == 0x80 && config.bms_mask == 1);
    assert(config.reserved7 == 3 && config.brightness == 100);
    for (unsigned count = 1; count <= 8; ++count) {
        f[28] = DETECTOR_COUNT_TAG + count;
        assert(config_store_decode_fc16(f, sizeof(f), &config));
        assert(installed_detectors(config.reserved7) == count);
        for (unsigned i = 0; i < 8; ++i)
            assert(detector_excluded(config.reserved7, 0, i) == (i >= count));
        assert(detector_excluded(config.reserved7, 1, 0));
    }
    f[28] = DETECTOR_COUNT_TAG;
    assert(!config_store_decode_fc16(f, sizeof(f), &config));
    f[28] = DETECTOR_COUNT_TAG + 9;
    assert(!config_store_decode_fc16(f, sizeof(f), &config));
    f[28] = 3;
    assert(config_store_decode_fc16(f, sizeof(f), &config));
    assert(installed_detectors(config.reserved7) == 8);
    /* Invalid write does not change or truncate the candidate in memory. */
    assert(!config_store_decode_fc16(f, sizeof(f) - 1, &config));
    f[11] = 8;
    assert(!config_store_decode_fc16(f, sizeof(f), &config));
    f[11] = 9;
    f[12] = 17;
    assert(!config_store_decode_fc16(f, sizeof(f), &config));
    f[12] = 18;
    f[20] = 80; /* alarm <= warning */
    assert(!config_store_decode_fc16(f, sizeof(f), &config));
    assert(config.alarm == 120);
    f[20] = 120;
    f[21] = 1; /* mask cannot address nonexistent detectors */
    assert(!config_store_decode_fc16(f, sizeof(f), &config));
    f[21] = 0;
    f[26] = 2; /* BMS only bit0 */
    assert(!config_store_decode_fc16(f, sizeof(f), &config));
    f[26] = 1;
    f[30] = 101;
    assert(!config_store_decode_fc16(f, sizeof(f), &config));
    assert(config.brightness == 100);
}

static void test_storage(void)
{
    Storage s = { .write_count = CONFIG_STORE_RECORD_SIZE };
    memset(s.slots, 0xff, sizeof(s.slots));
    const ConfigStoreSlots storage = { &s, read_record, write_record };
    ConfigStore out = {0}, a = config_store_default, b = a;
    b.reserved0 = 'B';
    b.smoke = 520;
    b.mask_lo = 0x80;
    b.bms_mask = 1;

    assert(config_store_load(&storage, &out) == CONFIG_STORE_OK && out.reserved0 == 'A');
    assert(config_store_save(&storage, &b) == CONFIG_STORE_OK);
    const unsigned writes_before = s.writes;
    assert(config_store_save(&storage, &b) == CONFIG_STORE_OK && s.writes == writes_before);
    a.alarm = a.warn;
    assert(config_store_save(&storage, &a) == CONFIG_STORE_INVALID && s.writes == writes_before);
    a = config_store_default;
    for (size_t n = 0; n < CONFIG_STORE_RECORD_SIZE; ++n) {
        s.write_count = n;
        assert(config_store_save(&storage, &a) == CONFIG_STORE_IO_ERROR);
        assert(config_store_load(&storage, &out) == CONFIG_STORE_OK);
        assert(out.reserved0 == 'B' && out.smoke == 520 && out.mask_lo == 0x80 && out.bms_mask == 1);
    }
    s.write_count = CONFIG_STORE_RECORD_SIZE;
    assert(config_store_save(&storage, &a) == CONFIG_STORE_OK);
    assert(config_store_load(&storage, &out) == CONFIG_STORE_OK && out.reserved0 == 'A' && out.smoke == 300);
    s.slots[1][CONFIG_STORE_RECORD_SIZE - 1] ^= 1; /* CRC fallback */
    assert(config_store_load(&storage, &out) == CONFIG_STORE_OK && out.reserved0 == 'B');
    s.read_fail = true;
    assert(config_store_save(&storage, &a) == CONFIG_STORE_IO_ERROR);
    assert(config_store_load(&storage, &out) == CONFIG_STORE_IO_ERROR && out.reserved0 == 'B');
}

static ConfigStore observed;
static unsigned saved_requests;
static ConfigStoreResult writer_result;

static ConfigStoreResult reply_read(ConfigStore *c)
{
    *c = observed;
    return CONFIG_STORE_OK;
}

static ConfigStoreResult reply_write(const ConfigStore *c)
{
    ++saved_requests;
    if (writer_result == CONFIG_STORE_OK)
        observed = *c;
    return writer_result;
}

static void test_whole_bench_reply(void)
{
    uint8_t full[] = {1, 0x37, 0, 0, 0, 25, 1, 16, 1, 0x10, 0, 9, 18,
        0, 'B', 2, 8, 0, 80, 0, 120, 0, 0, 0, 0x80, 0, 1, 0, 3, 0, 100};
    uint8_t read[] = {2, 0x46, 0, 0, 0, 6, 1, 3, 1, 0x10, 0, 9};
    uint8_t out[CONFIG_STORE_REPLY_CAPACITY];
#define REPLY(f) config_store_reply(f, sizeof(f), reply_read, reply_write, out)
    writer_result = CONFIG_STORE_BUSY;
    assert(REPLY(full) == 9 && out[7] == 0x90 && out[8] == 6 && saved_requests == 1);
    writer_result = CONFIG_STORE_IO_ERROR;
    assert(REPLY(full) == 9 && out[8] == 4 && saved_requests == 2);
    full[30] = 101;
    assert(REPLY(full) == 9 && out[8] == 3 && saved_requests == 2);
    full[30] = 100;
    writer_result = CONFIG_STORE_OK;
    assert(REPLY(full) == 12 && out[7] == 16 && out[11] == 9 && saved_requests == 3);
    assert(REPLY(read) == 27 && out[0] == 2 && out[1] == 0x46 && out[8] == 18);
    assert(memcmp(out + 9, full + 13, 18) == 0);
    read[11] = 1;
    assert(REPLY(read) == 9 && out[7] == 0x83 && out[8] == 3);
    read[9] = 0;
    assert(REPLY(read) == 0);
#undef REPLY
}

static ConfigStoreCache snapshot;
static unsigned unexpected_writes;
static ConfigStoreResult cache_only_read(ConfigStore *out)
{
    return config_store_cache_read(&snapshot, out);
}
static ConfigStoreResult reject_unexpected_write(const ConfigStore *in)
{
    (void)in;
    ++unexpected_writes;
    return CONFIG_STORE_IO_ERROR;
}

static void test_cached_config_reads(void)
{
    const uint8_t ro[] = {0x12, 0x34, 0, 0, 0, 6, 1, 3, 1, 0x10, 0, 9};
    uint8_t out[CONFIG_STORE_REPLY_CAPACITY];
    const ConfigStore active = config_store_default;
    ConfigStore invalid = active;
    invalid.reserved7 = 0;
    config_store_cache_seed(&snapshot, CONFIG_STORE_OK, false, NULL, &invalid);
#define READ_CACHED() config_store_reply(ro, sizeof(ro), cache_only_read, reject_unexpected_write, out)
    assert(READ_CACHED() == 9 && out[7] == 0x83 && out[8] == 3);
    config_store_cache_seed(&snapshot, CONFIG_STORE_IO_ERROR, false, NULL, &active);
    assert(READ_CACHED() == 9 && out[8] == 4);
    config_store_cache_seed(&snapshot, CONFIG_STORE_OK, false, NULL, &active);
    for (unsigned i = 0; i < 40; ++i)
        assert(READ_CACHED() == 27 && out[26] == active.brightness);
    ConfigStore pending = active;
    pending.brightness = 8;
    config_store_cache_commit(&snapshot, CONFIG_STORE_INVALID, &pending);
    config_store_cache_commit(&snapshot, CONFIG_STORE_BUSY, &pending);
    assert(READ_CACHED() == 27 && out[26] == active.brightness);
    config_store_cache_commit(&snapshot, CONFIG_STORE_IO_ERROR, &pending);
    assert(READ_CACHED() == 9 && out[7] == 0x83 && out[8] == 4);
    assert(snapshot.verify_pending);
    config_store_cache_commit(&snapshot, CONFIG_STORE_OK, &pending);
    assert(!snapshot.verify_pending);
    assert(READ_CACHED() == 27 && out[26] == pending.brightness && active.brightness == 7);
    config_store_cache_seed(&snapshot, CONFIG_STORE_OK, true, &pending, &active);
    assert(READ_CACHED() == 27 && out[26] == pending.brightness);
    assert(unexpected_writes == 0);
#undef READ_CACHED
}

static void test_guarded_cache_slot_mismatch(void)
{
    Storage s = { .write_count = CONFIG_STORE_RECORD_SIZE };
    memset(s.slots, 0xff, sizeof(s.slots));
    const ConfigStoreSlots storage = { &s, read_record, write_record };
    ConfigStore a = config_store_default, b = a;
    b.brightness = 15;
    ConfigStoreCache cache;

    /* Direction 1: cache claims persisted, but both storage slots are erased/invalid. */
    config_store_cache_seed(&cache, CONFIG_STORE_OK, true, &a, NULL);
    assert(config_store_save_guarded(&storage, &b, &cache) == CONFIG_STORE_IO_ERROR);
    assert(s.writes == 0);

    /* Direction 2: cache claims unpersisted, but one valid slot exists in storage. */
    assert(config_store_save(&storage, &a) == CONFIG_STORE_OK);
    const unsigned writes_before = s.writes;
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &a);
    assert(config_store_save_guarded(&storage, &b, &cache) == CONFIG_STORE_IO_ERROR);
    assert(s.writes == writes_before);
}

static unsigned raw_read_calls;
static bool fake_raw_read(void *ctx, void *buf, size_t len)
{
    (void)ctx;
    ++raw_read_calls;
    memset(buf, 0x33, len);
    return true;
}

static void test_double_read_and_seed_hygiene(void)
{
    uint8_t a[8], b[8];
    raw_read_calls = 0;
    assert(!config_store_double_read(fake_raw_read, NULL, a, a, sizeof(a)));
    assert(raw_read_calls == 0); /* Aliasing out == scratch must be rejected before reading. */
    assert(config_store_double_read(fake_raw_read, NULL, a, b, sizeof(a)));
    assert(raw_read_calls == 2);

    ConfigStoreCache cache;
    memset(&cache, 0xaa, sizeof(cache));
    config_store_cache_seed(&cache, CONFIG_STORE_OK, false, NULL, &config_store_default);
    const ConfigStore zero = {0};
    assert(memcmp(&cache.pending_value, &zero, sizeof(zero)) == 0);
}

int main(void)
{
    test_codec();
    test_cached_config_reads();
    test_whole_bench_reply();
    test_storage();
    test_guarded_cache_slot_mismatch();
    test_double_read_and_seed_hygiene();
    puts("whole configuration host model passed");
}
