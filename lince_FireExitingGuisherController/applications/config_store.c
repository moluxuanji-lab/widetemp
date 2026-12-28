// SPDX-License-Identifier: GPL-3.0-or-later
#include "config_store.h"
#include <string.h>

const ConfigStore config_store_default = {'A', 300, 80, 120, 0, 0, 0, 1, 7};

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] << 8 | p[1]);
}

static void put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)get16(p) << 16 | get16(p + 2);
}

static void put32(uint8_t *p, uint32_t value)
{
    put16(p, (uint16_t)(value >> 16));
    put16(p + 2, (uint16_t)value);
}

static ConfigStore decode_words(const uint8_t *data)
{
    return (ConfigStore){
        get16(data), get16(data + 2), get16(data + 4), get16(data + 6),
        get16(data + 8), get16(data + 10), get16(data + 12),
        get16(data + 14), get16(data + 16)
    };
}

static void encode_words(uint8_t data[18], const ConfigStore *c)
{
    put16(data, c->reserved0);
    put16(data + 2, c->smoke);
    put16(data + 4, c->warn);
    put16(data + 6, c->alarm);
    put16(data + 8, c->mask_hi);
    put16(data + 10, c->mask_lo);
    put16(data + 12, c->bms_mask);
    put16(data + 14, c->reserved7);
    put16(data + 16, c->brightness);
}

bool config_store_valid(const ConfigStore *c)
{
    return c != NULL && (c->reserved0 == 'A' || c->reserved0 == 'B') &&
        c->smoke >= 1 && c->smoke <= 520 &&
        c->warn >= 1 && c->warn <= 200 && c->alarm > c->warn && c->alarm <= 200 &&
        c->mask_hi == 0 && c->mask_lo <= UINT8_MAX && c->bms_mask <= 1 &&
        ((c->reserved7 >= 1 && c->reserved7 <= 3) || detector_count_tagged(c->reserved7)) &&
        c->brightness <= 100;
}

bool config_store_decode_fc16(const uint8_t *frame, size_t length, ConfigStore *config)
{
    if (frame == NULL || config == NULL || length != CONFIG_STORE_FC16_WRITE_SIZE ||
        get16(frame + 2) != 0 || get16(frame + 4) != length - 6 ||
        frame[6] != 1 || frame[7] != 0x10 ||
        get16(frame + 8) != CONFIG_STORE_FC16_FIRST ||
        get16(frame + 10) != CONFIG_STORE_FIELDS || frame[12] != 18)
        return false;

    const ConfigStore candidate = decode_words(frame + 13);
    if (!config_store_valid(&candidate))
        return false;
    *config = candidate;
    return true;
}

/* Fixed-endian encoding: schema, generation, nine values, CRC32. Compiler ABI/padding
 * is not on disk. Tests exercise a logical two-slot backend, not physical Flash. */
static uint32_t checksum(const uint8_t *data, size_t n)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    return ~crc;
}

#define SCHEMA 1
#define PAYLOAD_END 24
static bool valid_record(const uint8_t record[CONFIG_STORE_RECORD_SIZE])
{
    if (get16(record) != SCHEMA || get32(record + PAYLOAD_END) != checksum(record, PAYLOAD_END))
        return false;
    const ConfigStore cfg = decode_words(record + 6);
    return config_store_valid(&cfg);
}

/* 0/1: active; 2: both erased/invalid; -1: inconsistent metadata or I/O. */
static int active_slot(const ConfigStoreSlots *slots, uint8_t records[2][CONFIG_STORE_RECORD_SIZE],
                       bool *both_invalid)
{
    bool valid[2] = {false, false};
    unsigned invalid_records = 0;
    if (both_invalid != NULL)
        *both_invalid = false;
    if (slots == NULL || slots->read == NULL)
        return -1;
    for (unsigned i = 0; i < 2; ++i) {
        const int result = slots->read(slots->context, i, records[i]);
        if (result < 0)
            return -1;
        valid[i] = result == 1 && valid_record(records[i]);
        if (result == 1 && !valid[i])
            ++invalid_records;
    }
    if (both_invalid != NULL)
        *both_invalid = invalid_records == 2;
    if (!valid[0] || !valid[1])
        return valid[0] ? 0 : valid[1] ? 1 : 2;

    const uint32_t difference = get32(records[1] + 2) - get32(records[0] + 2);
    if (difference == 0)
        return memcmp(records[0], records[1], CONFIG_STORE_RECORD_SIZE) == 0 ? 0 : -1;
    if (difference == (UINT32_C(1) << 31))
        return -1;
    return difference < (UINT32_C(1) << 31) ? 1 : 0;
}

ConfigStoreResult config_store_load_state(const ConfigStoreSlots *slots, ConfigStore *config,
                                          bool *present, bool *both_invalid)
{
    if (both_invalid != NULL)
        *both_invalid = false;
    if (config == NULL)
        return CONFIG_STORE_INVALID;
    uint8_t records[2][CONFIG_STORE_RECORD_SIZE];
    const int active = active_slot(slots, records, both_invalid);
    if (active < 0)
        return CONFIG_STORE_IO_ERROR;
    if (present != NULL)
        *present = active != 2;
    *config = active == 2 ? config_store_default : decode_words(records[active] + 6);
    return CONFIG_STORE_OK;
}

ConfigStoreResult config_store_load_present(const ConfigStoreSlots *slots, ConfigStore *config, bool *present)
{
    return config_store_load_state(slots, config, present, NULL);
}

ConfigStoreResult config_store_save(const ConfigStoreSlots *slots, const ConfigStore *next)
{
    return config_store_save_guarded(slots, next, NULL);
}

bool config_store_record_generation(const uint8_t record[CONFIG_STORE_RECORD_SIZE], uint32_t *generation)
{
    if (!record || !generation || !valid_record(record))
        return false;
    *generation = get32(record + 2);
    return true;
}

bool config_store_record_matches(const uint8_t record[CONFIG_STORE_RECORD_SIZE],
                                 uint32_t generation, const ConfigStore *expected)
{
    uint32_t actual;
    if (!expected || !config_store_record_generation(record, &actual) || actual != generation)
        return false;
    uint8_t words[2 * CONFIG_STORE_FIELDS];
    encode_words(words, expected);
    return memcmp(record + 6, words, sizeof(words)) == 0;
}

ConfigStoreResult config_store_save_guarded(const ConfigStoreSlots *slots, const ConfigStore *next,
                                            ConfigStoreCache *cache)
{
    if (!config_store_valid(next))
        return CONFIG_STORE_INVALID;
    uint8_t records[2][CONFIG_STORE_RECORD_SIZE];
    const int active = active_slot(slots, records, NULL);
    if (active < 0 || slots->write == NULL)
        return CONFIG_STORE_IO_ERROR;

    uint8_t encoded[CONFIG_STORE_RECORD_SIZE];
    if (cache) {
        /* Check the SAME snapshot used to select a target and take the no-op
         * fast path. A temporarily missing active key must not make an older
         * slot look current or allow the active key to be overwritten. */
        if (cache->result != CONFIG_STORE_OK || cache->persisted != (active != 2))
            return CONFIG_STORE_IO_ERROR;
        if (cache->persisted) {
            encode_words(encoded + 6, &cache->value);
            if (memcmp(encoded + 6, records[active] + 6, 18) != 0)
                return CONFIG_STORE_IO_ERROR;
        }
    }
    encode_words(encoded + 6, next);
    if (active != 2 && memcmp(encoded + 6, records[active] + 6, 18) == 0)
        return CONFIG_STORE_OK;
    put16(encoded, SCHEMA);
    put32(encoded + 2, active == 2 ? 0 : get32(records[active] + 2) + 1);
    put32(encoded + PAYLOAD_END, checksum(encoded, PAYLOAD_END));
    if (cache)
        cache->next_generation = get32(encoded + 2);
    const unsigned target = active == 2 ? 0 : 1 - (unsigned)active;
    if (!slots->write(slots->context, target, encoded) ||
        slots->read(slots->context, target, records[target]) != 1 ||
        memcmp(records[target], encoded, sizeof(encoded)) != 0)
        return CONFIG_STORE_IO_ERROR;
    return CONFIG_STORE_OK;
}

ConfigStoreResult config_store_load(const ConfigStoreSlots *slots, ConfigStore *config)
{
    return config_store_load_present(slots, config, NULL);
}

size_t config_store_reply(const uint8_t *r, size_t n, ConfigStoreRead read,
                          ConfigStoreWrite write, uint8_t out[CONFIG_STORE_REPLY_CAPACITY])
{
    if (r == NULL || out == NULL || n < 10 || get16(r + 2) != 0 ||
        get16(r + 4) != n - 6 || r[6] != 1 || get16(r + 8) != CONFIG_STORE_FC16_FIRST ||
        (r[7] != 3 && r[7] != 16))
        return 0;
    ConfigStore cfg;
    ConfigStoreResult result;
    memcpy(out, r, 8);
    if (r[7] == 3) {
        if (n != 12 || get16(r + 10) != CONFIG_STORE_FIELDS)
            result = CONFIG_STORE_INVALID;
        else if ((result = read(&cfg)) == CONFIG_STORE_OK) {
            out[5] = 21;
            out[8] = 18;
            encode_words(out + 9, &cfg);
            return CONFIG_STORE_REPLY_CAPACITY;
        }
    } else {
        if (!config_store_decode_fc16(r, n, &cfg))
            result = CONFIG_STORE_INVALID;
        else if ((result = write(&cfg)) == CONFIG_STORE_OK) {
            out[5] = 6;
            memcpy(out + 8, r + 8, 4);
            return 12;
        }
    }
    out[5] = 3;
    out[7] |= 0x80;
    out[8] = result == CONFIG_STORE_INVALID ? 3 : result == CONFIG_STORE_BUSY ? 6 : 4;
    return 9;
}

bool config_store_double_read(ConfigStoreRawRead reader, void *context,
                              void *out, void *scratch, size_t length)
{
    if (!reader || !out || !scratch || out == scratch || length == 0)
        return false;
    memset(out, 0xa5, length);
    memset(scratch, 0x5a, length);
    if (!reader(context, out, length) || !reader(context, scratch, length))
        return false;
    return memcmp(out, scratch, length) == 0;
}

bool config_store_is_all_ff(const void *buffer, size_t length)
{
    if (!buffer || length == 0)
        return false;
    const uint8_t *bytes = buffer;
    for (size_t i = 0; i < length; ++i) {
        if (bytes[i] != 0xffu)
            return false;
    }
    return true;
}

void config_store_cache_seed(ConfigStoreCache *cache, ConfigStoreResult result, bool present,
                             const ConfigStore *stored, const ConfigStore *fallback)
{
    const ConfigStore *candidate = present ? stored : fallback;
    cache->verify_pending = false;
    memset(&cache->pending_value, 0, sizeof(cache->pending_value));
    cache->storage_suspect = false;
    cache->verify_mask = 0;
    cache->persisted = present;
    cache->peer_conflict = false;
    cache->next_generation = 0;
    cache->result = result;
    if (result == CONFIG_STORE_OK && config_store_valid(candidate))
        cache->value = *candidate;
    else if (result == CONFIG_STORE_OK)
        cache->result = CONFIG_STORE_INVALID;
}

ConfigStoreResult config_store_cache_read(const ConfigStoreCache *cache, ConfigStore *out)
{
    if (cache->result == CONFIG_STORE_OK)
        *out = cache->value;
    return cache->result;
}

void config_store_cache_commit(ConfigStoreCache *cache, ConfigStoreResult result, const ConfigStore *value)
{
    if (result == CONFIG_STORE_IO_ERROR) {
        /* The write may already be durable even if its verification read failed. */
        cache->result = CONFIG_STORE_IO_ERROR;
        cache->verify_pending = config_store_valid(value);
        if (cache->verify_pending)
            cache->pending_value = *value;
        cache->verify_mask = 0;
        cache->storage_suspect = false;
    } else if (result == CONFIG_STORE_OK && config_store_valid(value)) {
        cache->value = *value;
        cache->persisted = true;
        cache->result = CONFIG_STORE_OK;
        cache->verify_pending = false;
        cache->storage_suspect = false;
        cache->verify_mask = 0;
    }
}
