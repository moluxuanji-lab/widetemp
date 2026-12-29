// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_CONFIG_STORE_H
#define WIDETEMP_CONFIG_STORE_H

#include "installed_detectors.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Versioned whole-configuration codec and storage transaction (SCHEMA=2). */
enum {
    CONFIG_STORE_PROJECT_NAME_SIZE = 16,
    CONFIG_STORE_PROJECT_NAME_MAX = 15,
    CONFIG_STORE_PROJECT_WORDS = 8,
    CONFIG_STORE_FIELDS = 15,
    CONFIG_STORE_PAYLOAD_BYTES = 30,
    CONFIG_STORE_FC16_WRITE_SIZE = 43,
    CONFIG_STORE_FC16_FIRST = 0x0110,
    CONFIG_STORE_RECORD_SIZE = 40
};

typedef struct {
    uint16_t smoke;
    uint16_t warn;
    uint16_t alarm;
    uint16_t detector_count;
    uint16_t detector_mask;
    uint16_t bms_mask;
    uint16_t brightness;
    char project_name[CONFIG_STORE_PROJECT_NAME_SIZE];
} ConfigStore;

typedef struct {
    void *context;
    /* Read returns 1 for a readable slot (or 1 with a zeroed buffer when an
     * existing record has the wrong size so validation fails without treating
     * it as erased), 0 if erased, -1 on I/O failure. */
    int (*read)(void *, unsigned, uint8_t [CONFIG_STORE_RECORD_SIZE]);
    bool (*write)(void *, unsigned, const uint8_t [CONFIG_STORE_RECORD_SIZE]);
} ConfigStoreSlots;

typedef enum { CONFIG_STORE_OK, CONFIG_STORE_INVALID, CONFIG_STORE_IO_ERROR, CONFIG_STORE_BUSY } ConfigStoreResult;

extern const ConfigStore config_store_default;
bool config_store_project_name_valid(const char name[CONFIG_STORE_PROJECT_NAME_SIZE]);
bool config_store_set_project_name(ConfigStore *config, const char *text);
bool config_store_valid(const ConfigStore *config);
bool config_store_decode_fc16(const uint8_t *frame, size_t length, ConfigStore *config);
ConfigStoreResult config_store_load(const ConfigStoreSlots *slots, ConfigStore *active);
ConfigStoreResult config_store_save(const ConfigStoreSlots *slots, const ConfigStore *next);
/* Whole-configuration Modbus service: FC16 stages a complete configuration; FC03 reads it back. */
typedef ConfigStoreResult (*ConfigStoreRead)(ConfigStore *);
typedef ConfigStoreResult (*ConfigStoreWrite)(const ConfigStore *);
#define CONFIG_STORE_REPLY_CAPACITY 39
size_t config_store_reply(const uint8_t *frame, size_t length, ConfigStoreRead read,
                          ConfigStoreWrite write, uint8_t response[CONFIG_STORE_REPLY_CAPACITY]);
/* both_invalid is true only when both records were found and failed validation. */
ConfigStoreResult config_store_load_state(const ConfigStoreSlots *, ConfigStore *, bool *present, bool *both_invalid);
ConfigStoreResult config_store_load_present(const ConfigStoreSlots *, ConfigStore *, bool *);
typedef bool (*ConfigStoreRawRead)(void *context, void *buffer, size_t length);
bool config_store_double_read(ConfigStoreRawRead reader, void *context,
                              void *out, void *scratch, size_t length);
bool config_store_is_all_ff(const void *buffer, size_t length);

typedef struct {
    ConfigStore value;
    ConfigStore pending_value; /* Complete FC16 payload while verification is pending. */
    ConfigStoreResult result;
    bool verify_pending; /* An unconfirmed write, not a failed boot-time load. */
    bool storage_suspect; /* A rejected write precondition saw inconsistent storage. */
    uint8_t verify_mask; /* Target of a write that may have reached storage. */
    bool persisted; /* Was the last confirmed value read from a slot? */
    bool peer_conflict; /* A first save encountered a valid peer. Require a fresh boot scan. */
    uint32_t next_generation; /* Only used while rechecking a pending write. */
} ConfigStoreCache;
ConfigStoreResult config_store_save_guarded(const ConfigStoreSlots *, const ConfigStore *next,
                                            ConfigStoreCache *cache);
bool config_store_record_generation(const uint8_t record[CONFIG_STORE_RECORD_SIZE], uint32_t *generation);
bool config_store_record_matches(const uint8_t record[CONFIG_STORE_RECORD_SIZE],
                                 uint32_t generation, const ConfigStore *expected);
void config_store_cache_seed(ConfigStoreCache *, ConfigStoreResult, bool,
                             const ConfigStore *stored, const ConfigStore *fallback);
ConfigStoreResult config_store_cache_read(const ConfigStoreCache *, ConfigStore *);
void config_store_cache_commit(ConfigStoreCache *, ConfigStoreResult, const ConfigStore *);
#endif
