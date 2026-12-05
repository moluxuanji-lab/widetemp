// SPDX-License-Identifier: GPL-3.0-or-later
#include "config_shadow.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t slots[2][CONFIG_SHADOW_RECORD_SIZE];
    unsigned writes;
    bool read_fail;
    size_t write_count;
} Storage;

static int read_record(void *ctx, unsigned slot, uint8_t out[CONFIG_SHADOW_RECORD_SIZE])
{
    Storage *s = ctx;
    if (s->read_fail) return -1;
    memcpy(out, s->slots[slot], CONFIG_SHADOW_RECORD_SIZE);
    return 1;
}

static bool write_record(void *ctx, unsigned slot, const uint8_t in[CONFIG_SHADOW_RECORD_SIZE])
{
    Storage *s = ctx;
    ++s->writes;
    /* A write erases the inactive fake slot before any programming. */
    memset(s->slots[slot], 0xff, CONFIG_SHADOW_RECORD_SIZE);
    memcpy(s->slots[slot], in, s->write_count);
    return s->write_count == CONFIG_SHADOW_RECORD_SIZE;
}

static void test_codec(void)
{
    uint8_t f[CONFIG_SHADOW_FC16_WRITE_SIZE] = {
        0x12, 0x34, 0, 0, 0, 25, 1, 16, 1, 0x10, 0, 9, 18,
        0, 'B', 0x02, 0x08, 0, 80, 0, 120, 0, 0, 0, 0x80, 0, 1, 0, 3, 0, 100
    };
    ConfigShadow config = config_shadow_default;
    assert(config_shadow_decode_fc16(f, sizeof(f), &config));
    assert(config.node == 'B' && config.smoke == 520 && config.warn == 80 && config.alarm == 120);
    assert(config.mask_hi == 0 && config.mask_lo == 0x80 && config.bms_mask == 1);
    assert(config.cabinet == 3 && config.brightness == 100);
    /* Invalid write does not change or truncate the candidate in memory. */
    assert(!config_shadow_decode_fc16(f, sizeof(f) - 1, &config));
    f[11] = 8;
    assert(!config_shadow_decode_fc16(f, sizeof(f), &config));
    f[11] = 9;
    f[12] = 17;
    assert(!config_shadow_decode_fc16(f, sizeof(f), &config));
    f[12] = 18;
    f[20] = 80; /* alarm <= warning */
    assert(!config_shadow_decode_fc16(f, sizeof(f), &config));
    assert(config.alarm == 120);
    f[20] = 120;
    f[21] = 1; /* mask cannot address nonexistent detectors */
    assert(!config_shadow_decode_fc16(f, sizeof(f), &config));
    f[21] = 0;
    f[26] = 2; /* BMS only bit0 */
    assert(!config_shadow_decode_fc16(f, sizeof(f), &config));
    f[26] = 1;
    f[30] = 101;
    assert(!config_shadow_decode_fc16(f, sizeof(f), &config));
    assert(config.brightness == 100);
}

static void test_storage(void)
{
    Storage s = { .write_count = CONFIG_SHADOW_RECORD_SIZE };
    memset(s.slots, 0xff, sizeof(s.slots));
    const ConfigShadowSlots storage = { &s, read_record, write_record };
    ConfigShadow out = {0}, a = config_shadow_default, b = a;
    b.node = 'B';
    b.smoke = 520;
    b.mask_lo = 0x80;
    b.bms_mask = 1;

    assert(config_shadow_load(&storage, &out) == CONFIG_SHADOW_OK && out.node == 'A');
    assert(config_shadow_save(&storage, &b) == CONFIG_SHADOW_OK);
    const unsigned writes_before = s.writes;
    assert(config_shadow_save(&storage, &b) == CONFIG_SHADOW_OK && s.writes == writes_before);
    a.alarm = a.warn;
    assert(config_shadow_save(&storage, &a) == CONFIG_SHADOW_INVALID && s.writes == writes_before);
    a = config_shadow_default;
    for (size_t n = 0; n < CONFIG_SHADOW_RECORD_SIZE; ++n) {
        s.write_count = n;
        assert(config_shadow_save(&storage, &a) == CONFIG_SHADOW_IO_ERROR);
        assert(config_shadow_load(&storage, &out) == CONFIG_SHADOW_OK);
        assert(out.node == 'B' && out.smoke == 520 && out.mask_lo == 0x80 && out.bms_mask == 1);
    }
    s.write_count = CONFIG_SHADOW_RECORD_SIZE;
    assert(config_shadow_save(&storage, &a) == CONFIG_SHADOW_OK);
    assert(config_shadow_load(&storage, &out) == CONFIG_SHADOW_OK && out.node == 'A' && out.smoke == 300);
    s.slots[1][CONFIG_SHADOW_RECORD_SIZE - 1] ^= 1; /* CRC fallback */
    assert(config_shadow_load(&storage, &out) == CONFIG_SHADOW_OK && out.node == 'B');
    s.read_fail = true;
    assert(config_shadow_save(&storage, &a) == CONFIG_SHADOW_IO_ERROR);
    assert(config_shadow_load(&storage, &out) == CONFIG_SHADOW_IO_ERROR && out.node == 'B');
}

int main(void)
{
    test_codec();
    test_storage();
    puts("whole configuration host model passed");
}
