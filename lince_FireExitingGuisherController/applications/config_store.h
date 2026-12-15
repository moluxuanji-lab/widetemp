// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_CONFIG_STORE_H
#define WIDETEMP_CONFIG_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Versioned whole-configuration codec and storage transaction. */
enum {
    CONFIG_STORE_FIELDS = 9,
    CONFIG_STORE_FC16_WRITE_SIZE = 31,
    CONFIG_STORE_FC16_FIRST = 0x0110,
    CONFIG_STORE_RECORD_SIZE = 28
};

typedef struct {
    uint16_t node, smoke, warn, alarm, mask_hi, mask_lo, bms_mask, cabinet, brightness;
} ConfigStore;

typedef struct {
    void *context;
    /* Read returns 1 for a readable slot, 0 if erased, -1 on I/O failure. */
    int (*read)(void *, unsigned, uint8_t [CONFIG_STORE_RECORD_SIZE]);
    bool (*write)(void *, unsigned, const uint8_t [CONFIG_STORE_RECORD_SIZE]);
} ConfigStoreSlots;

typedef enum { CONFIG_STORE_OK, CONFIG_STORE_INVALID, CONFIG_STORE_IO_ERROR, CONFIG_STORE_BUSY } ConfigStoreResult;

extern const ConfigStore config_store_default;
bool config_store_valid(const ConfigStore *config);
bool config_store_decode_fc16(const uint8_t *frame, size_t length, ConfigStore *config);
ConfigStoreResult config_store_load(const ConfigStoreSlots *slots, ConfigStore *active);
ConfigStoreResult config_store_save(const ConfigStoreSlots *slots, const ConfigStore *next);
/* Full-bench-only service: FC16 stages a complete configuration; FC03 reads it back. */
typedef ConfigStoreResult (*ConfigStoreRead)(ConfigStore *);
typedef ConfigStoreResult (*ConfigStoreWrite)(const ConfigStore *);
#define CONFIG_STORE_REPLY_CAPACITY 27
size_t config_store_reply(const uint8_t *frame, size_t length, ConfigStoreRead read,
                          ConfigStoreWrite write, uint8_t response[CONFIG_STORE_REPLY_CAPACITY]);
/* both_invalid is true only when both records were found and failed validation. */
ConfigStoreResult config_store_load_state(const ConfigStoreSlots *, ConfigStore *, bool *present, bool *both_invalid);
ConfigStoreResult config_store_load_present(const ConfigStoreSlots *, ConfigStore *, bool *);
typedef struct {
    ConfigStore value;
    ConfigStoreResult result;
} ConfigStoreCache;
void config_store_cache_seed(ConfigStoreCache *, ConfigStoreResult, bool,
                             const ConfigStore *stored, const ConfigStore *fallback);
ConfigStoreResult config_store_cache_read(const ConfigStoreCache *, ConfigStore *);
void config_store_cache_commit(ConfigStoreCache *, ConfigStoreResult, const ConfigStore *);
#endif
