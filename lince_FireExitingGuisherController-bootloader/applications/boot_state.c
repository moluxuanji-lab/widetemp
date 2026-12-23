// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdint.h>
#include <string.h>
#include "boot_ota_policy.h"
#include "boot_state.h"

#ifdef BOOT_STATE_HOST_TEST
#include "boot_state_host.h"
#else
#ifndef DBG_ENABLE
#define DBG_ENABLE
#endif
#ifndef DBG_COLOR
#define DBG_COLOR
#endif
#define DBG_TAG "bootstate"
#define DBG_LVL DBG_LOG
#include <rtthread.h>
#include <fal.h>
#include <rtdbg.h>
#endif

#define BOOT_STATE_DOWNLOAD_PART   "download"
#define BOOT_STATE_FACTORY_PART    "factory"
#define BOOT_STATE_APP_PART        "app"
#define BOOT_STATE_COPY_CHUNK      2048U

#ifdef QBOOT_USING_PRODUCT_CODE
#define BOOT_STATE_PROD_CODE       QBOOT_PRODUCT_CODE
#else
#define BOOT_STATE_PROD_CODE       NULL
#endif

static uint8_t boot_state_copy_buf[BOOT_STATE_COPY_CHUNK];

static bool read_slot(const struct fal_partition *part, unsigned slot, BootState *state)
{
    uint8_t record[BOOT_STATE_RECORD_SIZE];
    const size_t offset = (size_t)slot * BOOT_STATE_SLOT_SIZE;
    if (fal_partition_read(part, offset, record, sizeof(record)) != (int)sizeof(record))
        return false;
    return boot_state_decode(record, sizeof(record), state);
}

static bool load_from(const struct fal_partition *part, BootState *state, int *slot)
{
    BootState first, second;
    const bool ok_first = read_slot(part, 0U, &first);
    const bool ok_second = read_slot(part, 1U, &second);
    if (ok_first && ok_second) {
        if (boot_state_generation_newer(second.generation, first.generation)) {
            *state = second;
            if (slot) *slot = 1;
        } else {
            *state = first;
            if (slot) *slot = 0;
        }
        return true;
    }
    if (ok_first) {
        *state = first;
        if (slot) *slot = 0;
        return true;
    }
    if (ok_second) {
        *state = second;
        if (slot) *slot = 1;
        return true;
    }
    boot_state_default(state);
    if (slot) *slot = -1;
    return false;
}

static bool store_to(const struct fal_partition *part, BootState *state)
{
    int latest_slot = -1;
    BootState current;
    const bool has_current = load_from(part, &current, &latest_slot);
    const unsigned target = has_current ? (unsigned)(1 - latest_slot) : 0U;
    const uint32_t next_generation =
        has_current ? (current.generation == UINT32_MAX ? 1U : current.generation + 1U) : 1U;
    const size_t offset = (size_t)target * BOOT_STATE_SLOT_SIZE;
    uint8_t record[BOOT_STATE_RECORD_SIZE];
    uint8_t check[BOOT_STATE_RECORD_SIZE];

    state->generation = next_generation;
    boot_state_encode(record, state);
    if (fal_partition_erase(part, offset, BOOT_STATE_SLOT_SIZE) < 0 ||
        fal_partition_write(part, offset, record, sizeof(record)) != (int)sizeof(record) ||
        fal_partition_read(part, offset, check, sizeof(check)) != (int)sizeof(check) ||
        memcmp(record, check, sizeof(record)) != 0) {
        LOG_E("boot state write failed (slot %u)", target);
        return false;
    }
    return true;
}

bool boot_state_load(BootState *out)
{
    const struct fal_partition *part;
    if (out == NULL)
        return false;
    part = fal_partition_find(BOOT_STATE_PART_NAME);
    if (part == NULL || part->len < (size_t)BOOT_STATE_SLOT_SIZE * BOOT_STATE_SLOT_COUNT)
        return false;
    return load_from(part, out, NULL);
}

bool boot_state_store(BootState *state)
{
    const struct fal_partition *part;
    if (state == NULL)
        return false;
    part = fal_partition_find(BOOT_STATE_PART_NAME);
    if (part == NULL || part->len < (size_t)BOOT_STATE_SLOT_SIZE * BOOT_STATE_SLOT_COUNT)
        return false;
    return store_to(part, state);
}

static bool restore_factory_image(uint32_t *image_crc, uint32_t *image_timestamp)
{
    const struct fal_partition *factory = fal_partition_find(BOOT_STATE_FACTORY_PART);
    const struct fal_partition *dl = fal_partition_find(BOOT_STATE_DOWNLOAD_PART);
    const struct fal_partition *app = fal_partition_find(BOOT_STATE_APP_PART);
    uint8_t hdr_bytes[BOOT_RBL_HEADER_SIZE];
    boot_rbl_header_t hdr;
    boot_rbl_status_t status;
    size_t erase_len = 0U;
    size_t total_size;
    size_t pos;
    uint32_t crc;

    if (factory == NULL || dl == NULL || app == NULL) {
        LOG_E("factory restore: partition lookup failed");
        return false;
    }
    if (fal_partition_read(factory, 0U, hdr_bytes, sizeof(hdr_bytes)) != (int)sizeof(hdr_bytes)) {
        LOG_E("factory restore: cannot read factory header");
        return false;
    }
    status = boot_ota_validate_rbl_header(hdr_bytes, 0U, app->len, dl->len,
                                          BOOT_STATE_PROD_CODE, &hdr, &erase_len);
    if (status != BOOT_RBL_OK) {
        LOG_E("factory restore: invalid factory image (%s)", boot_ota_status_str(status));
        return false;
    }
    total_size = BOOT_RBL_HEADER_SIZE + (size_t)hdr.pkg_size;

    crc = boot_ota_crc32_init();
    pos = 0U;
    while (pos < (size_t)hdr.pkg_size) {
        size_t chunk = (size_t)hdr.pkg_size - pos;
        if (chunk > BOOT_STATE_COPY_CHUNK)
            chunk = BOOT_STATE_COPY_CHUNK;
        if (fal_partition_read(factory, (uint32_t)(BOOT_RBL_HEADER_SIZE + pos),
                               boot_state_copy_buf, chunk) != (int)chunk) {
            LOG_E("factory restore: factory payload read failed at %u", (unsigned)pos);
            return false;
        }
        crc = boot_ota_crc32_update(crc, boot_state_copy_buf, chunk);
        pos += chunk;
    }
    if (boot_ota_crc32_final(crc) != hdr.pkg_crc) {
        LOG_E("factory restore: factory payload CRC mismatch");
        return false;
    }

    if (fal_partition_erase(dl, 0U, erase_len) < 0) {
        LOG_E("factory restore: cannot erase download partition");
        return false;
    }
    pos = 0U;
    while (pos < total_size) {
        size_t chunk = total_size - pos;
        if (chunk > BOOT_STATE_COPY_CHUNK)
            chunk = BOOT_STATE_COPY_CHUNK;
        if (fal_partition_read(factory, (uint32_t)pos, boot_state_copy_buf, chunk) != (int)chunk) {
            LOG_E("factory restore: factory read failed at %u", (unsigned)pos);
            return false;
        }
        if (fal_partition_write(dl, (uint32_t)pos, boot_state_copy_buf, chunk) != (int)chunk) {
            LOG_E("factory restore: download write failed at %u", (unsigned)pos);
            return false;
        }
        pos += chunk;
    }

    /* Verify the cached payload copy; QBoot verifies it again before release. */
    crc = boot_ota_crc32_init();
    pos = 0U;
    while (pos < (size_t)hdr.pkg_size) {
        size_t chunk = (size_t)hdr.pkg_size - pos;
        if (chunk > BOOT_STATE_COPY_CHUNK)
            chunk = BOOT_STATE_COPY_CHUNK;
        if (fal_partition_read(dl, (uint32_t)(BOOT_RBL_HEADER_SIZE + pos),
                               boot_state_copy_buf, chunk) != (int)chunk) {
            LOG_E("factory restore: download verify read failed at %u", (unsigned)pos);
            return false;
        }
        crc = boot_ota_crc32_update(crc, boot_state_copy_buf, chunk);
        pos += chunk;
    }
    if (boot_ota_crc32_final(crc) != hdr.pkg_crc) {
        LOG_E("factory restore: download verify CRC mismatch");
        return false;
    }

    if (image_crc)
        *image_crc = hdr.pkg_crc;
    if (image_timestamp)
        *image_timestamp = hdr.time_stamp;
    LOG_I("factory image queued: raw=%u pkg=%u crc=0x%08X",
          (unsigned)hdr.raw_size, (unsigned)hdr.pkg_size, (unsigned)hdr.pkg_crc);
    return true;
}

bool boot_state_restore_factory(void)
{
    return restore_factory_image(NULL, NULL);
}

bool boot_state_prepare_boot(void)
{
    const struct fal_partition *sys = fal_partition_find(BOOT_STATE_PART_NAME);
    BootState state;
    uint32_t crc = 0U, timestamp = 0U;

    if (sys == NULL || sys->len < (size_t)BOOT_STATE_SLOT_SIZE * BOOT_STATE_SLOT_COUNT ||
        !load_from(sys, &state, NULL))
        return false;

    if (state.mode == BOOT_STATE_FACTORY_RESTORE) {
        LOG_W("factory restore requested (generation %u)", (unsigned)state.generation);
        if (restore_factory_image(&crc, &timestamp)) {
            boot_state_mark_trial(&state, crc, timestamp, 1U);
            if (!store_to(sys, &state))
                LOG_E("factory restore: cannot persist trial state");
            return true;
        }
        LOG_E("factory restore failed; clearing request and booting current app");
        boot_state_mark_confirmed(&state);
        (void)store_to(sys, &state);
        return false;
    }

    if (state.mode == BOOT_STATE_TRIAL) {
        if (state.trial_count >= BOOT_STATE_MAX_TRIALS) {
            LOG_W("unconfirmed firmware reached %u/%u trials; rolling back to factory",
                  (unsigned)state.trial_count, (unsigned)BOOT_STATE_MAX_TRIALS);
            if (restore_factory_image(&crc, &timestamp)) {
                boot_state_mark_trial(&state, crc, timestamp, 1U);
                if (!store_to(sys, &state))
                    LOG_E("rollback: cannot persist trial state");
                return true;
            }
            LOG_E("rollback failed: no valid factory image; booting current app");
            return false;
        }
        state.trial_count++;
        if (!store_to(sys, &state))
            LOG_E("cannot persist trial counter");
        LOG_W("boot trial %u/%u; waiting for application confirmation",
              (unsigned)state.trial_count, (unsigned)BOOT_STATE_MAX_TRIALS);
    }
    return false;
}

void boot_state_note_download(void)
{
    const struct fal_partition *dl = fal_partition_find(BOOT_STATE_DOWNLOAD_PART);
    const struct fal_partition *app = fal_partition_find(BOOT_STATE_APP_PART);
    const struct fal_partition *sys = fal_partition_find(BOOT_STATE_PART_NAME);
    uint8_t hdr_bytes[BOOT_RBL_HEADER_SIZE];
    boot_rbl_header_t hdr;
    boot_rbl_status_t status;
    size_t sign_offset;
    uint32_t release_sign = 0U;
    BootState state;

    if (dl == NULL || app == NULL || sys == NULL ||
        sys->len < (size_t)BOOT_STATE_SLOT_SIZE * BOOT_STATE_SLOT_COUNT)
        return;
    if (fal_partition_read(dl, 0U, hdr_bytes, sizeof(hdr_bytes)) != (int)sizeof(hdr_bytes))
        return;
    status = boot_ota_validate_rbl_header(hdr_bytes, 0U, app->len, dl->len,
                                          BOOT_STATE_PROD_CODE, &hdr, NULL);
    if (status != BOOT_RBL_OK)
        return;
    sign_offset = ((BOOT_RBL_HEADER_SIZE + (size_t)hdr.pkg_size + BOOT_RBL_RELEASE_SIGN_ALIGN - 1U) /
                   BOOT_RBL_RELEASE_SIGN_ALIGN) * BOOT_RBL_RELEASE_SIGN_ALIGN;
    if (fal_partition_read(dl, (uint32_t)sign_offset, (uint8_t *)&release_sign,
                           sizeof(release_sign)) != (int)sizeof(release_sign))
        return;
    if (release_sign == BOOT_RBL_RELEASE_SIGN_WORD)
        return; /* Already released and running; leave trial state untouched. */

    const bool has_state = load_from(sys, &state, NULL);
    if (has_state && state.mode == BOOT_STATE_TRIAL &&
        boot_state_same_image(&state, hdr.pkg_crc, hdr.time_stamp)) {
        LOG_I("same pending firmware already in trial %u/%u",
              (unsigned)state.trial_count, (unsigned)BOOT_STATE_MAX_TRIALS);
        return;
    }
    boot_state_mark_trial(&state, hdr.pkg_crc, hdr.time_stamp, 1U);
    if (!store_to(sys, &state))
        LOG_E("cannot persist pending firmware trial");
    else
        LOG_I("pending firmware detected; trial 1/%u (crc=0x%08X)",
              (unsigned)BOOT_STATE_MAX_TRIALS, (unsigned)hdr.pkg_crc);
}
