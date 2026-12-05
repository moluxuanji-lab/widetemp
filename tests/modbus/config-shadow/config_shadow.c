// SPDX-License-Identifier: GPL-3.0-or-later
#include "config_shadow.h"
#include <string.h>

const ConfigShadow config_shadow_default = {'A', 300, 80, 120, 0, 0, 0, 1, 7};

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

static ConfigShadow decode_words(const uint8_t *data)
{
    return (ConfigShadow){
        get16(data), get16(data + 2), get16(data + 4), get16(data + 6),
        get16(data + 8), get16(data + 10), get16(data + 12),
        get16(data + 14), get16(data + 16)
    };
}

static void encode_words(uint8_t data[18], const ConfigShadow *c)
{
    put16(data, c->node);
    put16(data + 2, c->smoke);
    put16(data + 4, c->warn);
    put16(data + 6, c->alarm);
    put16(data + 8, c->mask_hi);
    put16(data + 10, c->mask_lo);
    put16(data + 12, c->bms_mask);
    put16(data + 14, c->cabinet);
    put16(data + 16, c->brightness);
}

bool config_shadow_valid(const ConfigShadow *c)
{
    return c != NULL && (c->node == 'A' || c->node == 'B') &&
        c->smoke >= 1 && c->smoke <= 520 &&
        c->warn >= 1 && c->warn <= 200 && c->alarm > c->warn && c->alarm <= 200 &&
        c->mask_hi == 0 && c->mask_lo <= UINT8_MAX && c->bms_mask <= 1 &&
        c->cabinet >= 1 && c->cabinet <= 3 && c->brightness <= 100;
}

bool config_shadow_decode_fc16(const uint8_t *frame, size_t length, ConfigShadow *config)
{
    if (frame == NULL || config == NULL || length != CONFIG_SHADOW_FC16_WRITE_SIZE ||
        get16(frame + 2) != 0 || get16(frame + 4) != length - 6 ||
        frame[6] != 1 || frame[7] != 0x10 ||
        get16(frame + 8) != CONFIG_SHADOW_FC16_FIRST ||
        get16(frame + 10) != CONFIG_SHADOW_FIELDS || frame[12] != 18)
        return false;

    const ConfigShadow candidate = decode_words(frame + 13);
    if (!config_shadow_valid(&candidate))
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
static bool valid_record(const uint8_t record[CONFIG_SHADOW_RECORD_SIZE])
{
    if (get16(record) != SCHEMA || get32(record + PAYLOAD_END) != checksum(record, PAYLOAD_END))
        return false;
    const ConfigShadow cfg = decode_words(record + 6);
    return config_shadow_valid(&cfg);
}

/* 0/1: active; 2: both erased/invalid; -1: inconsistent metadata or I/O. */
static int active_slot(const ConfigShadowSlots *slots, uint8_t records[2][CONFIG_SHADOW_RECORD_SIZE])
{
    bool valid[2] = {false, false};
    if (slots == NULL || slots->read == NULL)
        return -1;
    for (unsigned i = 0; i < 2; ++i) {
        const int result = slots->read(slots->context, i, records[i]);
        if (result < 0)
            return -1;
        valid[i] = result == 1 && valid_record(records[i]);
    }
    if (!valid[0] || !valid[1])
        return valid[0] ? 0 : valid[1] ? 1 : 2;

    const uint32_t difference = get32(records[1] + 2) - get32(records[0] + 2);
    if (difference == 0)
        return memcmp(records[0], records[1], CONFIG_SHADOW_RECORD_SIZE) == 0 ? 0 : -1;
    if (difference == (UINT32_C(1) << 31))
        return -1;
    return difference < (UINT32_C(1) << 31) ? 1 : 0;
}

ConfigShadowResult config_shadow_load(const ConfigShadowSlots *slots, ConfigShadow *config)
{
    if (config == NULL)
        return CONFIG_SHADOW_INVALID;
    uint8_t records[2][CONFIG_SHADOW_RECORD_SIZE];
    const int active = active_slot(slots, records);
    if (active < 0)
        return CONFIG_SHADOW_IO_ERROR;
    *config = active == 2 ? config_shadow_default : decode_words(records[active] + 6);
    return CONFIG_SHADOW_OK;
}

ConfigShadowResult config_shadow_save(const ConfigShadowSlots *slots, const ConfigShadow *next)
{
    if (!config_shadow_valid(next))
        return CONFIG_SHADOW_INVALID;
    uint8_t records[2][CONFIG_SHADOW_RECORD_SIZE];
    const int active = active_slot(slots, records);
    if (active < 0 || slots->write == NULL)
        return CONFIG_SHADOW_IO_ERROR;

    uint8_t encoded[CONFIG_SHADOW_RECORD_SIZE];
    encode_words(encoded + 6, next);
    if (active != 2 && memcmp(encoded + 6, records[active] + 6, 18) == 0)
        return CONFIG_SHADOW_OK;
    put16(encoded, SCHEMA);
    put32(encoded + 2, active == 2 ? 0 : get32(records[active] + 2) + 1);
    put32(encoded + PAYLOAD_END, checksum(encoded, PAYLOAD_END));
    const unsigned target = active == 2 ? 0 : 1 - (unsigned)active;
    if (!slots->write(slots->context, target, encoded) ||
        slots->read(slots->context, target, records[target]) != 1 ||
        memcmp(records[target], encoded, sizeof(encoded)) != 0)
        return CONFIG_SHADOW_IO_ERROR;
    return CONFIG_SHADOW_OK;
}
