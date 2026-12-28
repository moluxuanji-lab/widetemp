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

#define BOOT_DIGEST_MAGIC          UINT32_C(0x57544144) /* "WTAD" */
#define BOOT_DIGEST_VERSION        UINT16_C(1)
#define BOOT_DIGEST_RECORD_SIZE    20U
#define BOOT_DIGEST_SLOT_BASE      2U
#define BOOT_DIGEST_SLOT_COUNT     2U
#define BOOT_DIGEST_MIN_PART_LEN   ((size_t)BOOT_STATE_SLOT_SIZE * (BOOT_DIGEST_SLOT_BASE + BOOT_DIGEST_SLOT_COUNT))

#define BOOT_APP_FLASH_BASE        UINT32_C(0x08020000)
#define BOOT_APP_SRAM_START        UINT32_C(0x20000000)
#define BOOT_APP_SRAM_END          UINT32_C(0x20020000)
#define BOOT_APP_VEC_MIN_SIZE      UINT32_C(0x188)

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

typedef enum { SLOT_IO = -2, SLOT_DAMAGED = -1, SLOT_EMPTY, SLOT_VALID, SLOT_FALLBACK } slot_result_t;

static bool checked_read(const struct fal_partition *part, uint32_t offset,
                         uint8_t *data, size_t size)
{
    uint8_t second[BOOT_RBL_HEADER_SIZE];
    if (size > sizeof(second))
        return false;
    memset(data, 0x55, size);
    memset(second, 0xAA, size);
    return fal_partition_read(part, offset, data, size) == (int)size &&
           fal_partition_read(part, offset, second, size) == (int)size &&
           memcmp(data, second, size) == 0;
}

static slot_result_t read_slot(const struct fal_partition *part, unsigned slot, BootState *state)
{
    uint8_t record[BOOT_STATE_RECORD_SIZE];
    const size_t offset = (size_t)slot * BOOT_STATE_SLOT_SIZE;
    if (!checked_read(part, offset, record, sizeof(record)))
        return SLOT_IO;
    if (boot_state_decode(record, sizeof(record), state))
        return SLOT_VALID;
    for (size_t index = 0; index < sizeof(record); ++index)
        if (record[index] != 0xFF)
            return SLOT_DAMAGED;
    return SLOT_EMPTY;
}

static slot_result_t load_from(const struct fal_partition *part, BootState *state, int *slot)
{
    BootState first, second;
    const slot_result_t ok_first = read_slot(part, 0U, &first);
    const slot_result_t ok_second = read_slot(part, 1U, &second);
    if (ok_first == SLOT_IO || ok_second == SLOT_IO) {
        LOG_E("boot state read failed");
        return SLOT_IO;
    }
    if (ok_first == SLOT_VALID && ok_second == SLOT_VALID) {
        if (boot_state_generation_newer(second.generation, first.generation)) {
            *state = second;
            if (slot) *slot = 1;
        } else {
            *state = first;
            if (slot) *slot = 0;
        }
        return SLOT_VALID;
    }
    if (ok_first == SLOT_VALID) {
        *state = first;
        if (slot) *slot = 0;
        return ok_second == SLOT_DAMAGED ? SLOT_FALLBACK : SLOT_VALID;
    }
    if (ok_second == SLOT_VALID) {
        *state = second;
        if (slot) *slot = 1;
        return ok_first == SLOT_DAMAGED ? SLOT_FALLBACK : SLOT_VALID;
    }
    boot_state_default(state);
    if (slot) *slot = -1;
    return ok_first == SLOT_EMPTY && ok_second == SLOT_EMPTY ? SLOT_EMPTY : SLOT_DAMAGED;
}

static bool write_slot(const struct fal_partition *part, unsigned slot,
                       const uint8_t record[BOOT_STATE_RECORD_SIZE])
{
    const size_t offset = (size_t)slot * BOOT_STATE_SLOT_SIZE;
    uint8_t check[BOOT_STATE_RECORD_SIZE];
    if (fal_partition_erase(part, offset, BOOT_STATE_SLOT_SIZE) < 0 ||
        fal_partition_write(part, offset, record, BOOT_STATE_RECORD_SIZE) !=
            (int)BOOT_STATE_RECORD_SIZE ||
        !checked_read(part, offset, check, sizeof(check)) ||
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
    const slot_result_t loaded = load_from(part, &current, &latest_slot);
    if (loaded < SLOT_EMPTY)
        return false;
    const bool has_current = loaded >= SLOT_VALID;
    const unsigned primary_slot = has_current ? (unsigned)(1 - latest_slot) : 0U;
    const unsigned fallback_slot = 1U;
    uint8_t record[BOOT_STATE_RECORD_SIZE];
    unsigned attempt;

    state->generation =
        has_current ? (current.generation == UINT32_MAX ? 1U : current.generation + 1U) : 1U;
    boot_state_encode(record, state);
    for (attempt = 0U; attempt < BOOT_STATE_WRITE_ATTEMPTS; ++attempt) {
        if (write_slot(part, primary_slot, record))
            return true;
    }
    if (has_current)
        return false;
    LOG_W("boot state primary slot %u failed; falling back to slot %u",
          primary_slot, fallback_slot);
    for (attempt = 0U; attempt < BOOT_STATE_WRITE_ATTEMPTS; ++attempt) {
        if (write_slot(part, fallback_slot, record))
            return true;
    }
    return false;
}

bool boot_state_load(BootState *out)
{
    const struct fal_partition *part;
    if (out == NULL)
        return false;
    part = fal_partition_find(BOOT_STATE_PART_NAME);
    if (part == NULL || part->len < (size_t)BOOT_STATE_SLOT_SIZE * BOOT_STATE_SLOT_COUNT)
        return false;
    return load_from(part, out, NULL) >= SLOT_VALID;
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

static bool read_release_sign(const struct fal_partition *part,
                              const boot_rbl_header_t *hdr, bool *present)
{
    uint8_t bytes[BOOT_RBL_RELEASE_SIGN_SIZE];
    const size_t sign_offset =
        ((BOOT_RBL_HEADER_SIZE + (size_t)hdr->pkg_size + BOOT_RBL_RELEASE_SIGN_ALIGN - 1U) /
         BOOT_RBL_RELEASE_SIGN_ALIGN) * BOOT_RBL_RELEASE_SIGN_ALIGN;
    if (!checked_read(part, (uint32_t)sign_offset, bytes, sizeof(bytes)))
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

bool boot_state_restore_factory(void)
{
    const struct fal_partition *factory = fal_partition_find(BOOT_STATE_FACTORY_PART);
    const struct fal_partition *dl = fal_partition_find(BOOT_STATE_DOWNLOAD_PART);
    const struct fal_partition *app = fal_partition_find(BOOT_STATE_APP_PART);
    boot_image_info_t info;
    if (factory == NULL || dl == NULL || app == NULL)
        return false;
    return restore_factory_to_download(factory, dl, app, &info) == RESTORE_OK;
}

typedef struct {
    uint32_t generation;
    uint32_t app_crc;
} BootAppDigest;

typedef struct {
    bool valid_vectors;
    bool has_qboot_tail;
    uint32_t full_crc;
    boot_rbl_header_t tail_hdr;
} app_flash_info_t;

static void digest_encode(uint8_t record[BOOT_DIGEST_RECORD_SIZE], const BootAppDigest *d)
{
    boot_state_put32(record + 0, BOOT_DIGEST_MAGIC);
    boot_state_put16(record + 4, BOOT_DIGEST_VERSION);
    boot_state_put16(record + 6, 0U);
    boot_state_put32(record + 8, d->generation);
    boot_state_put32(record + 12, d->app_crc);
    boot_state_put32(record + 16, boot_state_crc32(record, 16U));
}

static bool digest_decode(const uint8_t record[BOOT_DIGEST_RECORD_SIZE], BootAppDigest *out)
{
    if (boot_state_get32(record + 0) != BOOT_DIGEST_MAGIC ||
        boot_state_get16(record + 4) != BOOT_DIGEST_VERSION ||
        boot_state_get32(record + 16) != boot_state_crc32(record, 16U))
        return false;
    out->generation = boot_state_get32(record + 8);
    out->app_crc = boot_state_get32(record + 12);
    return true;
}

static slot_result_t read_digest_slot(const struct fal_partition *part, unsigned slot,
                                      BootAppDigest *out)
{
    uint8_t record[BOOT_DIGEST_RECORD_SIZE];
    const size_t offset = (size_t)(BOOT_DIGEST_SLOT_BASE + slot) * BOOT_STATE_SLOT_SIZE;
    if (!checked_read(part, (uint32_t)offset, record, sizeof(record)))
        return SLOT_IO;
    if (digest_decode(record, out))
        return SLOT_VALID;
    /* Legacy boards may hold old log data in sectors 2-3; only treat corrupt
       WTAD-tagged records as damaged so uninitialized space can be claimed. */
    if (boot_state_get32(record + 0) == BOOT_DIGEST_MAGIC)
        return SLOT_DAMAGED;
    return SLOT_EMPTY;
}

typedef enum {
    DIGEST_IO = -2,
    DIGEST_BOTH_DAMAGED = -1,
    DIGEST_EMPTY = 0,
    DIGEST_RECOVERABLE = 1, /* one damaged WTAD slot + one empty slot */
    DIGEST_VALID = 2,
    DIGEST_FALLBACK = 3     /* one valid slot + one damaged WTAD slot */
} digest_result_t;

typedef enum {
    APP_INSPECT_IO = -1,
    APP_INSPECT_INVALID = 0,
    APP_INSPECT_VALID = 1
} app_inspect_t;

typedef enum {
    MID_RELEASE_NO = 0,
    MID_RELEASE_YES,
    MID_RELEASE_IO
} mid_release_t;

static digest_result_t load_digest(const struct fal_partition *part, BootAppDigest *out,
                                   int *slot, int *empty_slot)
{
    BootAppDigest first, second;
    const slot_result_t r0 = read_digest_slot(part, 0U, &first);
    const slot_result_t r1 = read_digest_slot(part, 1U, &second);
    if (r0 == SLOT_IO || r1 == SLOT_IO)
        return DIGEST_IO;
    if (r0 == SLOT_VALID && r1 == SLOT_VALID) {
        if (boot_state_generation_newer(second.generation, first.generation)) {
            *out = second;
            if (slot) *slot = 1;
        } else {
            *out = first;
            if (slot) *slot = 0;
        }
        if (empty_slot) *empty_slot = -1;
        return DIGEST_VALID;
    }
    if (r0 == SLOT_VALID) {
        *out = first;
        if (slot) *slot = 0;
        if (empty_slot) *empty_slot = r1 == SLOT_EMPTY ? 1 : -1;
        return r1 == SLOT_DAMAGED ? DIGEST_FALLBACK : DIGEST_VALID;
    }
    if (r1 == SLOT_VALID) {
        *out = second;
        if (slot) *slot = 1;
        if (empty_slot) *empty_slot = r0 == SLOT_EMPTY ? 0 : -1;
        return r0 == SLOT_DAMAGED ? DIGEST_FALLBACK : DIGEST_VALID;
    }
    out->generation = 0U;
    out->app_crc = 0U;
    if (slot) *slot = -1;
    if (r0 == SLOT_EMPTY && r1 == SLOT_EMPTY) {
        if (empty_slot) *empty_slot = 0;
        return DIGEST_EMPTY;
    }
    if (r0 == SLOT_DAMAGED && r1 == SLOT_DAMAGED) {
        if (empty_slot) *empty_slot = -1;
        return DIGEST_BOTH_DAMAGED;
    }
    if (empty_slot) *empty_slot = r0 == SLOT_EMPTY ? 0 : 1;
    return DIGEST_RECOVERABLE;
}

static bool write_digest_slot(const struct fal_partition *part, unsigned slot,
                              const uint8_t record[BOOT_DIGEST_RECORD_SIZE])
{
    const size_t offset = (size_t)(BOOT_DIGEST_SLOT_BASE + slot) * BOOT_STATE_SLOT_SIZE;
    uint8_t check[BOOT_DIGEST_RECORD_SIZE];
    return fal_partition_erase(part, (uint32_t)offset, BOOT_STATE_SLOT_SIZE) >= 0 &&
           fal_partition_write(part, (uint32_t)offset, record, BOOT_DIGEST_RECORD_SIZE) ==
               (int)BOOT_DIGEST_RECORD_SIZE &&
           checked_read(part, (uint32_t)offset, check, sizeof(check)) &&
           memcmp(record, check, BOOT_DIGEST_RECORD_SIZE) == 0;
}

static bool store_digest(const struct fal_partition *part, BootAppDigest *d)
{
    int latest_slot = -1;
    int empty_slot = -1;
    BootAppDigest current;
    const digest_result_t loaded = load_digest(part, &current, &latest_slot, &empty_slot);
    if (loaded < DIGEST_EMPTY)
        return false;
    const bool has_current = loaded >= DIGEST_VALID;
    const unsigned primary_slot = has_current
        ? (unsigned)(1 - latest_slot)
        : (loaded == DIGEST_RECOVERABLE ? (unsigned)empty_slot : 0U);
    uint8_t record[BOOT_DIGEST_RECORD_SIZE];
    d->generation =
        has_current ? (current.generation == UINT32_MAX ? 1U : current.generation + 1U) : 1U;
    digest_encode(record, d);
    for (unsigned attempt = 0U; attempt < BOOT_STATE_WRITE_ATTEMPTS; ++attempt) {
        if (write_digest_slot(part, primary_slot, record))
            return true;
    }
    if (has_current || loaded == DIGEST_RECOVERABLE)
        return false;
    for (unsigned attempt = 0U; attempt < BOOT_STATE_WRITE_ATTEMPTS; ++attempt) {
        if (write_digest_slot(part, 1U, record))
            return true;
    }
    return false;
}

static app_inspect_t inspect_internal_app(const struct fal_partition *app,
                                          const struct fal_partition *dl,
                                          app_flash_info_t *info)
{
    uint8_t tail_bytes[BOOT_RBL_HEADER_SIZE];
    uint32_t full_crc = boot_ota_crc32_init();
    uint32_t raw_crc = boot_ota_crc32_init();
    bool tail_hdr_valid = false;
    size_t pos = 0U;

    memset(info, 0, sizeof(*info));
    if (app == NULL || app->len <= BOOT_RBL_HEADER_SIZE + BOOT_APP_VEC_MIN_SIZE)
        return APP_INSPECT_INVALID;
    if (fal_partition_read(app, (uint32_t)(app->len - BOOT_RBL_HEADER_SIZE),
                           tail_bytes, sizeof(tail_bytes)) != (int)sizeof(tail_bytes))
        return APP_INSPECT_IO;
    tail_hdr_valid =
        boot_ota_validate_rbl_header(tail_bytes, 0U, app->len,
                                     dl ? dl->len : (1024U * 1024U),
                                     BOOT_STATE_PROD_CODE, &info->tail_hdr, NULL) == BOOT_RBL_OK &&
        info->tail_hdr.raw_size > 0U &&
        info->tail_hdr.raw_size <= app->len - BOOT_RBL_HEADER_SIZE;

    while (pos < app->len) {
        size_t chunk = app->len - pos;
        if (chunk > BOOT_STATE_COPY_CHUNK)
            chunk = BOOT_STATE_COPY_CHUNK;
        if (fal_partition_read(app, (uint32_t)pos, boot_state_copy_buf, chunk) != (int)chunk)
            return APP_INSPECT_IO;
        if (pos == 0U && chunk >= 8U) {
            const uint32_t sp = boot_state_get32(boot_state_copy_buf);
            const uint32_t rst = boot_state_get32(boot_state_copy_buf + 4U);
            const uint32_t rst_addr = rst & ~1U;
            info->valid_vectors =
                sp > BOOT_APP_SRAM_START && sp <= BOOT_APP_SRAM_END && (sp & 3U) == 0U &&
                (rst & 1U) == 1U &&
                rst_addr >= BOOT_APP_FLASH_BASE + BOOT_APP_VEC_MIN_SIZE &&
                rst_addr < BOOT_APP_FLASH_BASE + (uint32_t)(app->len - BOOT_RBL_HEADER_SIZE);
        }
        full_crc = boot_ota_crc32_update(full_crc, boot_state_copy_buf, chunk);
        if (tail_hdr_valid && pos < (size_t)info->tail_hdr.raw_size) {
            size_t raw_chunk = (size_t)info->tail_hdr.raw_size - pos;
            if (raw_chunk > chunk)
                raw_chunk = chunk;
            raw_crc = boot_ota_crc32_update(raw_crc, boot_state_copy_buf, raw_chunk);
        }
        pos += chunk;
    }
    info->full_crc = boot_ota_crc32_final(full_crc);
    info->has_qboot_tail =
        tail_hdr_valid && (boot_ota_crc32_final(raw_crc) == info->tail_hdr.raw_crc);
    return info->valid_vectors ? APP_INSPECT_VALID : APP_INSPECT_INVALID;
}

static mid_release_t download_matches_unreleased_state(const struct fal_partition *dl,
                                                       const struct fal_partition *app,
                                                       const BootState *state)
{
    boot_image_info_t info;
    boot_image_status_t status;
    bool sign_present = false;
    status = boot_image_validate_partition(dl, app->len, BOOT_STATE_PROD_CODE, &info);
    if (status == BOOT_IMAGE_ERR_IO)
        return MID_RELEASE_IO;
    if (status != BOOT_IMAGE_OK)
        return MID_RELEASE_NO;
    if (!boot_state_same_image(state, info.hdr.pkg_crc, info.hdr.time_stamp))
        return MID_RELEASE_NO;
    if (!read_release_sign(dl, &info.hdr, &sign_present))
        return MID_RELEASE_IO;
    return sign_present ? MID_RELEASE_NO : MID_RELEASE_YES;
}

static bool clear_download_header(const struct fal_partition *dl)
{
    uint8_t head[4];
    size_t clear_len;
    if (dl == NULL)
        return true;
    if (!checked_read(dl, 0U, head, sizeof(head)))
        return false;
    if (boot_state_get32(head) == UINT32_MAX)
        return true;
    clear_len = dl->len < BOOT_NOR_ERASE_SECTOR_SIZE ? dl->len : BOOT_NOR_ERASE_SECTOR_SIZE;
    for (unsigned attempt = 0U; attempt < BOOT_STATE_WRITE_ATTEMPTS; ++attempt) {
        if (fal_partition_erase(dl, 0U, clear_len) >= 0)
            return true;
    }
    return false;
}

static bool block_current_app = true;
static bool require_new_image;

bool boot_state_blocks_app(void)
{
    return block_current_app;
}

boot_prepare_result_t boot_state_prepare_boot(void)
{
    const struct fal_partition *sys = fal_partition_find(BOOT_STATE_PART_NAME);
    const struct fal_partition *dl;
    const struct fal_partition *factory;
    const struct fal_partition *app;
    BootState state;
    app_flash_info_t app_info;

    block_current_app = true;
    require_new_image = false;
    if (sys == NULL || sys->len < (size_t)BOOT_STATE_SLOT_SIZE * BOOT_STATE_SLOT_COUNT)
        return BOOT_PREPARE_FAIL_CLOSED;
    const slot_result_t loaded = load_from(sys, &state, NULL);
    if (loaded < SLOT_EMPTY)
        return BOOT_PREPARE_FAIL_CLOSED;

    dl = fal_partition_find(BOOT_STATE_DOWNLOAD_PART);
    factory = fal_partition_find(BOOT_STATE_FACTORY_PART);
    app = fal_partition_find(BOOT_STATE_APP_PART);

    if (app != NULL && sys->len >= BOOT_DIGEST_MIN_PART_LEN) {
        const app_inspect_t app_res = inspect_internal_app(app, dl, &app_info);
        if (app_res == APP_INSPECT_IO) {
            LOG_E("app read failed; failing closed");
            return BOOT_PREPARE_FAIL_CLOSED;
        }
        if (app_res == APP_INSPECT_VALID) {
            BootAppDigest digest;
            const digest_result_t digest_res = load_digest(sys, &digest, NULL, NULL);
            if (digest_res < DIGEST_EMPTY) {
                LOG_E("app digest unavailable (%d); failing closed", (int)digest_res);
                return BOOT_PREPARE_FAIL_CLOSED;
            }
            const bool no_valid_digest =
                digest_res == DIGEST_EMPTY || digest_res == DIGEST_RECOVERABLE;
            const bool matches_state_qboot =
                loaded >= SLOT_VALID && app_info.has_qboot_tail &&
                boot_state_same_image(&state, app_info.tail_hdr.pkg_crc,
                                      app_info.tail_hdr.time_stamp);

            if (matches_state_qboot) {
                if (no_valid_digest || digest.app_crc != app_info.full_crc) {
                    digest.app_crc = app_info.full_crc;
                    if (!store_digest(sys, &digest))
                        LOG_W("app digest update failed");
                }
            } else {
                mid_release_t mid_release = MID_RELEASE_NO;
                if (loaded >= SLOT_VALID && state.mode == BOOT_STATE_TRIAL && dl != NULL) {
                    mid_release = download_matches_unreleased_state(dl, app, &state);
                    if (mid_release == MID_RELEASE_IO) {
                        LOG_E("download read failed; failing closed");
                        return BOOT_PREPARE_FAIL_CLOSED;
                    }
                }
                /* Without an existing digest (first boot), only non-zero OTA metadata
                   flags FACTORY_RESTORE as stale so a zero-metadata restore still runs.
                   Once booted once, WTAD is persisted and detects every direct flash. */
                if (mid_release == MID_RELEASE_NO && !app_info.has_qboot_tail &&
                    ((!no_valid_digest && digest.app_crc != app_info.full_crc) ||
                     (no_valid_digest && loaded >= SLOT_VALID &&
                      (state.mode == BOOT_STATE_TRIAL ||
                       (state.mode == BOOT_STATE_FACTORY_RESTORE &&
                        (state.image_crc != 0U || state.image_timestamp != 0U)))))) {
                    if (!clear_download_header(dl)) {
                        LOG_E("direct flash: download clear failed");
                        return BOOT_PREPARE_FAIL_CLOSED;
                    }
                    boot_state_default(&state);
                    if (!store_to(sys, &state)) {
                        LOG_E("direct flash: state reset failed");
                        return BOOT_PREPARE_FAIL_CLOSED;
                    }
                    digest.app_crc = app_info.full_crc;
                    if (!store_digest(sys, &digest)) {
                        LOG_E("direct flash: digest write failed");
                        return BOOT_PREPARE_FAIL_CLOSED;
                    }
                    block_current_app = false;
                    LOG_W("direct app flash (crc=0x%08X); state reset",
                          (unsigned)app_info.full_crc);
                    return BOOT_PREPARE_NORMAL;
                } else if (no_valid_digest) {
                    digest.app_crc = app_info.full_crc;
                    if (!store_digest(sys, &digest))
                        LOG_W("app digest init failed");
                }
            }
        }
    }

    block_current_app = state.mode == BOOT_STATE_TRIAL || loaded == SLOT_FALLBACK;
    if (state.mode == BOOT_STATE_CONFIRMED)
        return BOOT_PREPARE_NORMAL;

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
        boot_state_mark_trial(&state, info.hdr.pkg_crc, info.hdr.time_stamp, 1U);
        if (!store_to(sys, &state)) {
            LOG_E("factory restore: cannot persist queued state");
            return BOOT_PREPARE_FAIL_CLOSED;
        }
        LOG_I("factory image queued: raw=%u pkg=%u crc=0x%08X",
              (unsigned)info.hdr.raw_size, (unsigned)info.hdr.pkg_size,
              (unsigned)info.hdr.pkg_crc);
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
                    require_new_image = true;
                    LOG_W("new valid download image differs from failed trial; skipping factory rollback");
                    return BOOT_PREPARE_DOWNLOAD_PENDING;
                }
                if (pending == DOWNLOAD_PENDING_IO) {
                    LOG_E("rollback: cannot inspect download image; failing closed");
                    return BOOT_PREPARE_FAIL_CLOSED;
                }
            }
            if (factory == NULL || dl == NULL || app == NULL) {
                LOG_E("rollback failed: partition lookup failed; blocking boot");
                return BOOT_PREPARE_FAIL_CLOSED;
            }
            status = validate_factory_image(factory, app, &info);
            if (status == BOOT_IMAGE_ERR_IO) {
                LOG_E("rollback: factory image read I/O failure; blocking boot");
                return BOOT_PREPARE_FAIL_CLOSED;
            }
            if (status != BOOT_IMAGE_OK) {
                LOG_E("rollback failed: no valid factory image; blocking boot");
                return BOOT_PREPARE_FAIL_CLOSED;
            }
            if (!copy_factory_image(factory, dl, app, &info)) {
                LOG_E("rollback: factory copy failed; retaining trial state");
                return BOOT_PREPARE_FAIL_CLOSED;
            }
            boot_state_mark_trial(&state, info.hdr.pkg_crc, info.hdr.time_stamp, 1U);
            if (!store_to(sys, &state)) {
                LOG_E("rollback: cannot persist restored state");
                return BOOT_PREPARE_FAIL_CLOSED;
            }
            LOG_I("rollback image queued: raw=%u pkg=%u crc=0x%08X",
                  (unsigned)info.hdr.raw_size, (unsigned)info.hdr.pkg_size,
                  (unsigned)info.hdr.pkg_crc);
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
    if (!checked_read(dl, 0U, hdr_bytes, sizeof(hdr_bytes))) {
        LOG_E("cannot read download header; failing closed");
        return false;
    }
    status = boot_ota_validate_rbl_header(hdr_bytes, 0U, app->len, dl->len,
                                          BOOT_STATE_PROD_CODE, &hdr, NULL);
    if (status != BOOT_RBL_OK) {
        if (block_current_app)
            return false;
        /* Audit will clear an invalid header; do not arm trial state. */
        LOG_W("download header invalid (%s); not arming trial", boot_ota_status_str(status));
        return true;
    }
    if (!read_release_sign(dl, &hdr, &sign_present)) {
        LOG_E("cannot read download release sign; failing closed");
        return false;
    }
    const slot_result_t loaded = load_from(sys, &state, NULL);
    if (loaded < SLOT_EMPTY) {
        block_current_app = true;
        return false;
    }
    if (require_new_image && (sign_present || boot_state_same_image(&state, hdr.pkg_crc, hdr.time_stamp)))
        return false;
    if (sign_present) {
        if (loaded >= SLOT_VALID && boot_state_same_image(&state, hdr.pkg_crc, hdr.time_stamp))
            return true;
        block_current_app = true;
        if (loaded != SLOT_FALLBACK || state.mode != BOOT_STATE_CONFIRMED) {
            LOG_E("released image lacks matching boot state");
            return false;
        }
        LOG_W("damaged trial slot; validating released image before resuming trial");
    }

    image_status = boot_image_validate_partition(dl, app->len, BOOT_STATE_PROD_CODE, &info);
    if (image_status == BOOT_IMAGE_ERR_IO) {
        LOG_E("download image read failed; failing closed");
        return false;
    }
    if (image_status != BOOT_IMAGE_OK) {
        LOG_E("download image invalid (%s); not arming trial",
              boot_image_status_str(image_status));
        return false;
    }

    if (boot_state_same_image(&state, info.hdr.pkg_crc, info.hdr.time_stamp) &&
        state.mode == BOOT_STATE_TRIAL) {
        LOG_I("same pending firmware already in trial %u/%u",
              (unsigned)state.trial_count, (unsigned)BOOT_STATE_MAX_TRIALS);
        return true;
    }
    boot_state_mark_trial(&state, info.hdr.pkg_crc, info.hdr.time_stamp, sign_present ? 2U : 1U);
    if (!store_to(sys, &state)) {
        LOG_E("cannot persist pending firmware trial");
        return false;
    }
    LOG_I("pending firmware detected; trial %u/%u (crc=0x%08X)",
          (unsigned)state.trial_count, (unsigned)BOOT_STATE_MAX_TRIALS, (unsigned)info.hdr.pkg_crc);
    return true;
}
