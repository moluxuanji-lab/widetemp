// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_BOOTLOADER_BOOT_STATE_H
#define WIDETEMP_BOOTLOADER_BOOT_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Boot-state record layout shared with the application. Keep this definition
 * synchronized with lince_FireExitingGuisherController's copy.
 * It lives in the first two erase sectors of the "system" partition so the
 * application and bootloader never depend on each other's build.
 */
#define BOOT_STATE_MAGIC        UINT32_C(0x57544253) /* stored bytes: 53 42 54 57 ("SBTW") */
#define BOOT_STATE_VERSION      UINT16_C(1)
#define BOOT_STATE_RECORD_SIZE  24U
#define BOOT_STATE_SLOT_SIZE    4096U
#define BOOT_STATE_SLOT_COUNT   2U
#define BOOT_STATE_MAX_TRIALS   3U
#define BOOT_STATE_PART_NAME    "system"

enum boot_state_mode {
    BOOT_STATE_CONFIRMED = 0,
    BOOT_STATE_TRIAL = 1,
    BOOT_STATE_FACTORY_RESTORE = 2
};

typedef struct {
    uint8_t mode;
    uint8_t trial_count;
    uint32_t generation;
    uint32_t image_crc;
    uint32_t image_timestamp;
} BootState;

static inline void boot_state_default(BootState *state)
{
    state->mode = BOOT_STATE_CONFIRMED;
    state->trial_count = 0U;
    state->generation = 0U;
    state->image_crc = 0U;
    state->image_timestamp = 0U;
}

static inline uint16_t boot_state_get16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t boot_state_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void boot_state_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline void boot_state_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline uint32_t boot_state_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = UINT32_C(0xFFFFFFFF);
    for (size_t i = 0; i < len; ++i)
    {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8U; ++bit)
            crc = (crc >> 1) ^ ((crc & 1U) ? UINT32_C(0xEDB88320) : 0U);
    }
    return ~crc;
}

static inline size_t boot_state_encode(uint8_t record[BOOT_STATE_RECORD_SIZE],
                                       const BootState *state)
{
    boot_state_put32(record + 0, BOOT_STATE_MAGIC);
    boot_state_put16(record + 4, BOOT_STATE_VERSION);
    record[6] = state->mode;
    record[7] = state->trial_count;
    boot_state_put32(record + 8, state->generation);
    boot_state_put32(record + 12, state->image_crc);
    boot_state_put32(record + 16, state->image_timestamp);
    boot_state_put32(record + 20, boot_state_crc32(record, 20U));
    return BOOT_STATE_RECORD_SIZE;
}

static inline bool boot_state_decode(const uint8_t *record, size_t len, BootState *out)
{
    if (record == NULL || out == NULL || len != BOOT_STATE_RECORD_SIZE)
        return false;
    if (boot_state_get32(record + 0) != BOOT_STATE_MAGIC ||
        boot_state_get16(record + 4) != BOOT_STATE_VERSION)
        return false;
    if (boot_state_get32(record + 20) != boot_state_crc32(record, 20U))
        return false;
    const uint8_t mode = record[6];
    const uint8_t trials = record[7];
    if (mode > BOOT_STATE_FACTORY_RESTORE)
        return false;
    if (mode == BOOT_STATE_TRIAL &&
        (trials == 0U || trials > BOOT_STATE_MAX_TRIALS))
        return false;
    if (mode == BOOT_STATE_FACTORY_RESTORE && trials != 0U)
        return false;
    out->mode = mode;
    out->trial_count = trials;
    out->generation = boot_state_get32(record + 8);
    out->image_crc = boot_state_get32(record + 12);
    out->image_timestamp = boot_state_get32(record + 16);
    return true;
}

static inline bool boot_state_generation_newer(uint32_t candidate, uint32_t current)
{
    return (int32_t)(candidate - current) > 0;
}

static inline bool boot_state_same_image(const BootState *state, uint32_t image_crc,
                                         uint32_t image_timestamp)
{
    return state->image_crc == image_crc && state->image_timestamp == image_timestamp;
}

static inline void boot_state_mark_confirmed(BootState *state)
{
    state->mode = BOOT_STATE_CONFIRMED;
    state->trial_count = 0U;
}

static inline void boot_state_mark_trial(BootState *state, uint32_t image_crc,
                                         uint32_t image_timestamp, uint8_t trial_count)
{
    state->mode = BOOT_STATE_TRIAL;
    state->trial_count = trial_count;
    state->image_crc = image_crc;
    state->image_timestamp = image_timestamp;
}

static inline void boot_state_mark_restore(BootState *state)
{
    state->mode = BOOT_STATE_FACTORY_RESTORE;
    state->trial_count = 0U;
}

typedef enum {
    BOOT_PREPARE_NORMAL = 0,
    BOOT_PREPARE_RESTORE_QUEUED = 1,
    BOOT_PREPARE_FAIL_CLOSED = 2,
    BOOT_PREPARE_DOWNLOAD_PENDING = 3
} boot_prepare_result_t;

/*
 * Prepare the boot state before QBoot releases download -> app.
 * RESTORE_QUEUED means a factory image was copied to download and the caller
 * must skip USB scanning so the restore is not overwritten. DOWNLOAD_PENDING
 * means download already contains a valid new image selected at the trial
 * boundary and the caller must also skip USB scanning. FAIL_CLOSED means state
 * persistence or a required restore I/O failed and the caller must not let
 * QBoot release download.
 */
boot_prepare_result_t boot_state_prepare_boot(void);

/*
 * Inspect download after USB scanning (or a restore) and mark new images.
 * Returns false on a state persistence or flash I/O failure that must block
 * QBoot from releasing download.
 */
bool boot_state_note_download(void);
bool boot_state_blocks_app(void);

/* Lower-level helpers exposed for host tests. */
bool boot_state_load(BootState *out);
bool boot_state_store(BootState *state);
bool boot_state_restore_factory(void);

#endif /* WIDETEMP_BOOTLOADER_BOOT_STATE_H */
