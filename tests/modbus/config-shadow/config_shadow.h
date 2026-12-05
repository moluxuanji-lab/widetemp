// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_CONFIG_SHADOW_H
#define WIDETEMP_CONFIG_SHADOW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Host-only protocol/storage model. Not compiled into the controller. */
enum {
    CONFIG_SHADOW_FIELDS = 9,
    CONFIG_SHADOW_FC16_WRITE_SIZE = 31,
    CONFIG_SHADOW_FC16_FIRST = 0x0110,
    CONFIG_SHADOW_RECORD_SIZE = 28
};

typedef struct {
    uint16_t node, smoke, warn, alarm, mask_hi, mask_lo, bms_mask, cabinet, brightness;
} ConfigShadow;

typedef struct {
    void *context;
    /* Read returns 1 for a readable slot, 0 if erased, -1 on I/O failure. */
    int (*read)(void *, unsigned, uint8_t [CONFIG_SHADOW_RECORD_SIZE]);
    bool (*write)(void *, unsigned, const uint8_t [CONFIG_SHADOW_RECORD_SIZE]);
} ConfigShadowSlots;

typedef enum { CONFIG_SHADOW_OK, CONFIG_SHADOW_INVALID, CONFIG_SHADOW_IO_ERROR } ConfigShadowResult;

extern const ConfigShadow config_shadow_default;
bool config_shadow_valid(const ConfigShadow *config);
bool config_shadow_decode_fc16(const uint8_t *frame, size_t length, ConfigShadow *config);
ConfigShadowResult config_shadow_load(const ConfigShadowSlots *slots, ConfigShadow *active);
ConfigShadowResult config_shadow_save(const ConfigShadowSlots *slots, const ConfigShadow *next);
#endif
