// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdint.h>
#include <string.h>
#include "boot_image_check.h"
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
#define BOOT_STATE_WRITE_ATTEMPTS  2U

#ifdef QBOOT_USING_PRODUCT_CODE
#define BOOT_STATE_PROD_CODE       QBOOT_PRODUCT_CODE
#else
#define BOOT_STATE_PROD_CODE       NULL
#endif

typedef enum {
    RESTORE_OK = 0,
    RESTORE_INVALID,
    RESTORE_IO
} restore_result_t;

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
    return boot_state_select_slot(&first, ok_first, &second, ok_second, state, slot);
}

static bool write_slot(const struct fal_partition *part, unsigned slot,
                       const uint8_t record[BOOT_STATE_RECORD_SIZE])
{
    const size_t offset = (size_t)slot * BOOT_STATE_SLOT_SIZE;
    uint8_t check[BOOT_STATE_RECORD_SIZE];
    if (fal_partition_erase(part, offset, BOOT_STATE_SLOT_SIZE) < 0 ||
        fal_partition_write(part, offset, record, BOOT_STATE_RECORD_SIZE) !=
            (int)BOOT_STATE_RECORD_SIZE ||
        fal_partition_read(part, offset, check, sizeof(check)) != (int)sizeof(check) ||
        memcmp(record, check, BOOT_STATE_RECORD_SIZE) != 0) {
        LOG_E("boot state slot %u write failed", slot);
        return false;
    }
    return true;
}

static bool store_to(const struct fal_partition *part, BootState *state)
{
    int latest_slot = -1;
    BootState current;
    const bool has_current = load_from(part, &current, &latest_slot);
    const unsigned primary_slot = has_current ? (unsigned)(1 - latest_slot) : 0U;
    const unsigned fallback_slot = has_current ? (unsigned)latest_slot : 1U;
    uint8_t record[BOOT_STATE_RECORD_SIZE];
    unsigned attempt;

    state->generation = boot_state_next_generation(has_current, current.generation);
    boot_state_encode(record, state);
    for (attempt = 0U; attempt < BOOT_STATE_WRITE_ATTEMPTS; ++attempt) {
        if (write_slot(part, primary_slot, record))
            return true;
    }
    LOG_W("boot state primary slot %u failed; falling back to slot %u",
          primary_slot, fallback_slot);
    for (attempt = 0U; attempt < BOOT_STATE_WRITE_ATTEMPTS; ++attempt) {
        if (write_slot(part, fallback_slot, record))
            return true;
    }
    return false;
}

#ifdef BOOT_STATE_HOST_TEST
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
#endif

static bool read_release_sign(const struct fal_partition *part,
                              const boot_rbl_header_t *hdr, bool *present)
{
    uint8_t bytes[BOOT_RBL_RELEASE_SIGN_SIZE];
    const size_t sign_offset =
        ((BOOT_RBL_HEADER_SIZE + (size_t)hdr->pkg_size + BOOT_RBL_RELEASE_SIGN_ALIGN - 1U) /
         BOOT_RBL_RELEASE_SIGN_ALIGN) * BOOT_RBL_RELEASE_SIGN_ALIGN;
    if (fal_partition_read(part, (uint32_t)sign_offset, bytes, sizeof(bytes)) !=
        (int)sizeof(bytes))
        return false;
    *present = boot_state_get32(bytes) == BOOT_RBL_RELEASE_SIGN_WORD;
    return true;
}

static bool copy_factory_image(const struct fal_partition *factory,
                               const struct fal_partition *dl,
                               const struct fal_partition *app,
                               const boot_image_info_t *info)
{
    size_t erase_len = 0U;
    size_t pos;
    uint32_t crc;

    if (info->total_size > factory->len ||
        !boot_ota_rbl_erase_length(info->total_size, dl->len, &erase_len)) {
        LOG_E("factory restore: image size %u exceeds partition capacity",
              (unsigned)info->total_size);
        return false;
    }
    if (fal_partition_erase(dl, 0U, erase_len) < 0) {
        LOG_E("factory restore: cannot erase download partition");
        return false;
    }
    pos = 0U;
    while (pos < info->total_size) {
        size_t chunk = info->total_size - pos;
        if (chunk > BOOT_STATE_COPY_CHUNK)
            chunk = BOOT_STATE_COPY_CHUNK;
        if (fal_partition_read(factory, (uint32_t)pos, boot_state_copy_buf, chunk) !=
            (int)chunk) {
            LOG_E("factory restore: factory read failed at %u", (unsigned)pos);
            return false;
        }
        if (fal_partition_write(dl, (uint32_t)pos, boot_state_copy_buf, chunk) !=
            (int)chunk) {
            LOG_E("factory restore: download write failed at %u", (unsigned)pos);
            return false;
        }
        pos += chunk;
    }

    /* Verify the copied payload CRC; QBoot re-validates before release. */
    crc = boot_ota_crc32_init();
    pos = 0U;
    while (pos < (size_t)info->hdr.pkg_size) {
        size_t chunk = (size_t)info->hdr.pkg_size - pos;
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
    if (boot_ota_crc32_final(crc) != info->hdr.pkg_crc) {
        LOG_E("factory restore: download verify CRC mismatch");
        return false;
    }
    (void)app;
    return true;
}

static boot_image_status_t validate_factory_image(const struct fal_partition *factory,
                                                   const struct fal_partition *app,
                                                   boot_image_info_t *out_info)
{
    boot_image_status_t status;
    if (factory == NULL || app == NULL)
        return BOOT_IMAGE_ERR_BOUNDS;
    status = boot_image_validate_partition(factory, app->len, BOOT_STATE_PROD_CODE,
                                           out_info);
    if (status != BOOT_IMAGE_OK)
        LOG_E("factory restore: invalid factory image (%s)",
              boot_image_status_str(status));
    return status;
}

/*
 * Before a 3/3 rollback, detect a newly uploaded, fully valid, unreleased
 * download image that differs from the image being rolled back. Such an image
 * must be given a new trial instead of being overwritten by factory restore.
 */
typedef enum {
    DOWNLOAD_PENDING_NO = 0,
    DOWNLOAD_PENDING_YES,
    DOWNLOAD_PENDING_IO
} download_pending_t;

static download_pending_t download_has_new_image(const struct fal_partition *dl,
                                                 const struct fal_partition *app,
                                                 const BootState *state)
{
    boot_image_info_t info;
    boot_image_status_t status;
    bool sign_present;
    status = boot_image_validate_partition(dl, app->len, BOOT_STATE_PROD_CODE, &info);
    if (status == BOOT_IMAGE_ERR_IO)
        return DOWNLOAD_PENDING_IO;
    if (status != BOOT_IMAGE_OK)
        return DOWNLOAD_PENDING_NO;
    if (boot_state_same_image(state, info.hdr.pkg_crc, info.hdr.time_stamp))
        return DOWNLOAD_PENDING_NO;
    if (!read_release_sign(dl, &info.hdr, &sign_present))
        return DOWNLOAD_PENDING_IO;
    if (sign_present) {
        LOG_W("download image is marked released but differs from trial state");
        return DOWNLOAD_PENDING_NO;
    }
    return DOWNLOAD_PENDING_YES;
}

static restore_result_t restore_factory_to_download(const struct fal_partition *factory,
                                                    const struct fal_partition *dl,
                                                    const struct fal_partition *app,
                                                    boot_image_info_t *out_info)
{
    boot_image_status_t status = validate_factory_image(factory, app, out_info);
    if (status == BOOT_IMAGE_ERR_IO)
        return RESTORE_IO;
    if (status != BOOT_IMAGE_OK)
        return RESTORE_INVALID;
    if (!copy_factory_image(factory, dl, app, out_info))
        return RESTORE_IO;
    return RESTORE_OK;
}

boot_prepare_result_t boot_state_prepare_boot(void)
{
    const struct fal_partition *sys = fal_partition_find(BOOT_STATE_PART_NAME);
    const struct fal_partition *dl;
    const struct fal_partition *factory;
    const struct fal_partition *app;
    BootState state;

    if (sys == NULL || sys->len < (size_t)BOOT_STATE_SLOT_SIZE * BOOT_STATE_SLOT_COUNT ||
        !load_from(sys, &state, NULL))
        return BOOT_PREPARE_NORMAL;

    dl = fal_partition_find(BOOT_STATE_DOWNLOAD_PART);
    factory = fal_partition_find(BOOT_STATE_FACTORY_PART);
    app = fal_partition_find(BOOT_STATE_APP_PART);

    if (state.mode == BOOT_STATE_FACTORY_RESTORE) {
        boot_image_info_t info;
        restore_result_t result;
        LOG_W("factory restore requested (generation %u)", (unsigned)state.generation);
        if (factory == NULL || dl == NULL || app == NULL) {
            LOG_E("factory restore: partition lookup failed; request retained");
            return BOOT_PREPARE_FAIL_CLOSED;
        }
        result = restore_factory_to_download(factory, dl, app, &info);
        if (result == RESTORE_INVALID) {
            LOG_E("factory restore: invalid factory image; clearing request and booting current app");
            boot_state_mark_confirmed(&state);
            if (!store_to(sys, &state))
                LOG_E("factory restore: cannot persist cleared request");
            return BOOT_PREPARE_NORMAL;
        }
        if (result == RESTORE_IO) {
            LOG_E("factory restore: I/O failure; request retained for next boot");
            return BOOT_PREPARE_FAIL_CLOSED;
        }
        if (info.has_confirm_marker) {
            boot_state_mark_trial(&state, info.hdr.pkg_crc, info.hdr.time_stamp, 1U);
        } else {
            LOG_W("factory restore: legacy image has no confirmation marker; not arming trial");
            boot_state_mark_confirmed_image(&state, info.hdr.pkg_crc, info.hdr.time_stamp);
        }
        if (!store_to(sys, &state)) {
            LOG_E("factory restore: cannot persist queued state");
            return BOOT_PREPARE_FAIL_CLOSED;
        }
        LOG_I("factory image queued: raw=%u pkg=%u crc=0x%08X%s",
              (unsigned)info.hdr.raw_size, (unsigned)info.hdr.pkg_size,
              (unsigned)info.hdr.pkg_crc,
              info.has_confirm_marker ? "" : " (legacy, confirmed)");
        return BOOT_PREPARE_RESTORE_QUEUED;
    }

    if (state.mode == BOOT_STATE_TRIAL) {
        if (state.trial_count >= BOOT_STATE_MAX_TRIALS) {
            boot_image_info_t info;
            boot_image_status_t status;
            download_pending_t pending;

            LOG_W("unconfirmed firmware reached %u/%u trials; rolling back to factory",
                  (unsigned)state.trial_count, (unsigned)BOOT_STATE_MAX_TRIALS);
            if (dl != NULL && app != NULL) {
                pending = download_has_new_image(dl, app, &state);
                if (pending == DOWNLOAD_PENDING_YES) {
                    LOG_W("new valid download image differs from failed trial; skipping factory rollback");
                    return BOOT_PREPARE_NORMAL;
                }
                if (pending == DOWNLOAD_PENDING_IO) {
                    LOG_E("rollback: cannot inspect download image; failing closed");
                    return BOOT_PREPARE_FAIL_CLOSED;
                }
            }
            if (factory == NULL || dl == NULL || app == NULL) {
                LOG_E("rollback failed: partition lookup failed; booting current app");
                return BOOT_PREPARE_NORMAL;
            }
            status = validate_factory_image(factory, app, &info);
            if (status == BOOT_IMAGE_ERR_IO) {
                LOG_E("rollback: factory image read I/O failure; booting current app");
                return BOOT_PREPARE_NORMAL;
            }
            if (status != BOOT_IMAGE_OK) {
                LOG_E("rollback failed: no valid factory image; booting current app");
                return BOOT_PREPARE_NORMAL;
            }
            if (info.has_confirm_marker &&
                boot_state_same_image(&state, info.hdr.pkg_crc, info.hdr.time_stamp)) {
                LOG_E("rollback skipped: factory image matches the unconfirmed image; breaking loop");
                return BOOT_PREPARE_NORMAL;
            }
            if (!copy_factory_image(factory, dl, app, &info)) {
                LOG_E("rollback: factory copy failed; retaining trial state");
                return BOOT_PREPARE_NORMAL;
            }
            if (info.has_confirm_marker) {
                boot_state_mark_trial(&state, info.hdr.pkg_crc, info.hdr.time_stamp, 1U);
            } else {
                LOG_W("rollback: legacy factory image has no confirmation marker; marking confirmed");
                boot_state_mark_confirmed_image(&state, info.hdr.pkg_crc, info.hdr.time_stamp);
            }
            if (!store_to(sys, &state)) {
                LOG_E("rollback: cannot persist restored state");
                return BOOT_PREPARE_FAIL_CLOSED;
            }
            LOG_I("rollback image queued: raw=%u pkg=%u crc=0x%08X%s",
                  (unsigned)info.hdr.raw_size, (unsigned)info.hdr.pkg_size,
                  (unsigned)info.hdr.pkg_crc,
                  info.has_confirm_marker ? "" : " (legacy, confirmed)");
            return BOOT_PREPARE_RESTORE_QUEUED;
        }
        state.trial_count++;
        if (!store_to(sys, &state)) {
            LOG_E("cannot persist boot trial counter; failing closed");
            return BOOT_PREPARE_FAIL_CLOSED;
        }
        LOG_W("boot trial %u/%u; waiting for application confirmation",
              (unsigned)state.trial_count, (unsigned)BOOT_STATE_MAX_TRIALS);
    }
    return BOOT_PREPARE_NORMAL;
}

bool boot_state_note_download(void)
{
    const struct fal_partition *dl = fal_partition_find(BOOT_STATE_DOWNLOAD_PART);
    const struct fal_partition *app = fal_partition_find(BOOT_STATE_APP_PART);
    const struct fal_partition *sys = fal_partition_find(BOOT_STATE_PART_NAME);
    uint8_t hdr_bytes[BOOT_RBL_HEADER_SIZE];
    boot_rbl_header_t hdr;
    boot_rbl_status_t status;
    boot_image_status_t image_status;
    boot_image_info_t info;
    BootState state;
    bool sign_present = false;
    const bool has_partitions = sys != NULL && dl != NULL && app != NULL &&
        sys->len >= (size_t)BOOT_STATE_SLOT_SIZE * BOOT_STATE_SLOT_COUNT;

    if (!has_partitions) {
        LOG_E("cannot persist pending firmware trial: partition unavailable");
        return false;
    }
    if (fal_partition_read(dl, 0U, hdr_bytes, sizeof(hdr_bytes)) != (int)sizeof(hdr_bytes)) {
        LOG_E("cannot read download header; failing closed");
        return false;
    }
    status = boot_ota_validate_rbl_header(hdr_bytes, 0U, app->len, dl->len,
                                          BOOT_STATE_PROD_CODE, &hdr, NULL);
    if (status != BOOT_RBL_OK) {
        /* Audit will clear an invalid header; do not arm trial state. */
        LOG_W("download header invalid (%s); not arming trial", boot_ota_status_str(status));
        return true;
    }
    if (!read_release_sign(dl, &hdr, &sign_present)) {
        LOG_E("cannot read download release sign; failing closed");
        return false;
    }
    if (sign_present)
        return true; /* Already released and running; leave trial state untouched. */

    image_status = boot_image_validate_partition(dl, app->len, BOOT_STATE_PROD_CODE, &info);
    if (image_status == BOOT_IMAGE_ERR_IO) {
        LOG_E("download image read failed; failing closed");
        return false;
    }
    if (image_status != BOOT_IMAGE_OK) {
        LOG_E("download image invalid (%s); not arming trial",
              boot_image_status_str(image_status));
        return true;
    }

    load_from(sys, &state, NULL); /* defaults to CONFIRMED if no valid record */
    if (info.has_confirm_marker) {
        if (boot_state_same_image(&state, info.hdr.pkg_crc, info.hdr.time_stamp) &&
            state.mode == BOOT_STATE_TRIAL) {
            LOG_I("same pending firmware already in trial %u/%u",
                  (unsigned)state.trial_count, (unsigned)BOOT_STATE_MAX_TRIALS);
            return true;
        }
        boot_state_mark_trial(&state, info.hdr.pkg_crc, info.hdr.time_stamp, 1U);
        if (!store_to(sys, &state)) {
            LOG_E("cannot persist pending firmware trial");
            return false;
        }
        LOG_I("pending firmware detected; trial 1/%u (crc=0x%08X)",
              (unsigned)BOOT_STATE_MAX_TRIALS, (unsigned)info.hdr.pkg_crc);
        return true;
    }

    if (state.mode == BOOT_STATE_CONFIRMED &&
        boot_state_same_image(&state, info.hdr.pkg_crc, info.hdr.time_stamp))
        return true;
    LOG_W("download image has no boot-confirmation marker; skipping trial/rollback (legacy)");
    boot_state_mark_confirmed_image(&state, info.hdr.pkg_crc, info.hdr.time_stamp);
    if (!store_to(sys, &state)) {
        LOG_E("cannot persist legacy image confirmation");
        return false;
    }
    return true;
}
