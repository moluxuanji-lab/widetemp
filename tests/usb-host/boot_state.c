#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <quicklz.h>

#include "boot_image_check.h"
#include "boot_ota_policy.h"
#include "boot_state.h"
#include "boot_state_host.h"

#define SYSTEM_SIZE   (1024U * 1024U)
#define DOWNLOAD_SIZE (1024U * 1024U)
#define FACTORY_SIZE  (1024U * 1024U)
#define APP_SIZE      (384U * 1024U)
#define RAW_IMAGE_SIZE 9000U
#define COMP_BUF_SIZE (4096U + 512U)

#define RBL_FLAG_CORRUPT_PKG_CRC 1U
#define RBL_FLAG_CORRUPT_RAW_CRC 2U
#define RBL_FLAG_CORRUPT_RAW_SIZE 4U

#ifdef QBOOT_USING_PRODUCT_CODE
#define TEST_PROD_CODE QBOOT_PRODUCT_CODE
#else
#define TEST_PROD_CODE NULL
#endif

static uint8_t system_mem[SYSTEM_SIZE];
static uint8_t download_mem[DOWNLOAD_SIZE];
static uint8_t factory_mem[FACTORY_SIZE];
static uint8_t app_mem[APP_SIZE];

static struct fal_partition system_part = { "system", SYSTEM_SIZE };
static struct fal_partition download_part = { "download", DOWNLOAD_SIZE };
static struct fal_partition factory_part = { "factory", FACTORY_SIZE };
static struct fal_partition app_part = { "app", APP_SIZE };

enum {
    FAL_FAULT_READ = 0,
    FAL_FAULT_WRITE = 1,
    FAL_FAULT_ERASE = 2,
    FAL_FAULT_ANY = -1
};

static int fault_op = FAL_FAULT_ANY;
static const struct fal_partition *fault_part;
static int fault_slot = -1;
static int fault_remaining;

static void reset_faults(void)
{
    fault_op = FAL_FAULT_ANY;
    fault_part = NULL;
    fault_slot = -1;
    fault_remaining = 0;
}

static void set_fault(int op, const struct fal_partition *part, int slot, int remaining)
{
    fault_op = op;
    fault_part = part;
    fault_slot = slot;
    fault_remaining = remaining;
}

static bool fault_hit(int op, const struct fal_partition *part, uint32_t addr)
{
    if (fault_remaining == 0)
        return false;
    if (fault_op != FAL_FAULT_ANY && fault_op != op)
        return false;
    if (fault_part != NULL && fault_part != part)
        return false;
    if (fault_slot >= 0 && part == &system_part &&
        (int)(addr / BOOT_STATE_SLOT_SIZE) != fault_slot)
        return false;
    if (fault_remaining > 0)
        --fault_remaining;
    return true;
}

static void arm_fault(int op, const struct fal_partition *part, int slot)
{
    set_fault(op, part, slot, -1);
}

static void arm_fault_count(int op, const struct fal_partition *part, int slot, int count)
{
    set_fault(op, part, slot, count);
}

static uint8_t *mem_for(const struct fal_partition *part)
{
    if (part == &system_part) return system_mem;
    if (part == &download_part) return download_mem;
    if (part == &factory_part) return factory_mem;
    if (part == &app_part) return app_mem;
    return NULL;
}

const struct fal_partition *fal_partition_find(const char *name)
{
    if (strcmp(name, "system") == 0) return &system_part;
    if (strcmp(name, "download") == 0) return &download_part;
    if (strcmp(name, "factory") == 0) return &factory_part;
    if (strcmp(name, "app") == 0) return &app_part;
    return NULL;
}

int fal_partition_read(const struct fal_partition *part, uint32_t addr,
                       uint8_t *buf, size_t size)
{
    uint8_t *mem = (uint8_t *)mem_for(part);
    assert(mem != NULL && addr <= part->len && size <= part->len - addr && buf != NULL);
    if (fault_hit(FAL_FAULT_READ, part, addr))
        return -1;
    memcpy(buf, mem + addr, size);
    return (int)size;
}

int fal_partition_write(const struct fal_partition *part, uint32_t addr,
                        const uint8_t *buf, size_t size)
{
    uint8_t *mem = (uint8_t *)mem_for(part);
    assert(mem != NULL && addr <= part->len && size <= part->len - addr && buf != NULL);
    if (fault_hit(FAL_FAULT_WRITE, part, addr))
        return -1;
    memcpy(mem + addr, buf, size);
    return (int)size;
}

int fal_partition_erase(const struct fal_partition *part, uint32_t addr, size_t size)
{
    uint8_t *mem = (uint8_t *)mem_for(part);
    assert(mem != NULL && addr <= part->len && size <= part->len - addr);
    if (fault_hit(FAL_FAULT_ERASE, part, addr))
        return -1;
    memset(mem + addr, 0xFF, size);
    return (int)size;
}

static void write_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void write_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

typedef struct {
    size_t total_size;
    uint32_t pkg_crc;
    uint32_t raw_crc;
    uint32_t raw_size;
    uint32_t pkg_size;
    uint32_t timestamp;
} image_meta_t;

static uint8_t build_raw_buf[RAW_IMAGE_SIZE];
static uint8_t build_comp_buf[COMP_BUF_SIZE];

static image_meta_t build_rbl_image(uint8_t *dst, uint32_t seed, uint32_t timestamp,
                                    bool marker, unsigned flags)
{
    image_meta_t meta;
    static qlz_state_compress compress_state;
    size_t pos = 0U;
    size_t offset = 0U;

    for (size_t i = 0U; i < RAW_IMAGE_SIZE; ++i)
        build_raw_buf[i] = (uint8_t)((seed * 17U + i * 3U + (i >> 5)) & 0x7FU);
    if (marker) {
        /* Deliberately cross the 4096-byte QuickLZ block boundary. */
        static const char marker_text[] = BOOT_STATE_CONFIRM_MARKER;
        memcpy(build_raw_buf + 4088U, marker_text, sizeof(marker_text) - 1U);
    }

    memset(&compress_state, 0, sizeof(compress_state));
    while (offset < RAW_IMAGE_SIZE) {
        size_t block = RAW_IMAGE_SIZE - offset;
        size_t compressed;
        if (block > 4096U)
            block = 4096U;
        compressed = qlz_compress(build_raw_buf + offset, (char *)build_comp_buf,
                                  block, &compress_state);
        assert(compressed > 0U && compressed <= COMP_BUF_SIZE);
        assert(96U + pos + 4U + compressed <= 1024U * 1024U);
        dst[96U + pos + 0U] = (uint8_t)(compressed >> 24);
        dst[96U + pos + 1U] = (uint8_t)(compressed >> 16);
        dst[96U + pos + 2U] = (uint8_t)(compressed >> 8);
        dst[96U + pos + 3U] = (uint8_t)compressed;
        memcpy(dst + 96U + pos + 4U, build_comp_buf, compressed);
        pos += 4U + compressed;
        offset += block;
    }

    memset(dst, 0, BOOT_RBL_HEADER_SIZE);
    memcpy(dst, "RBL", 4);
    write_le16(dst + 4, BOOT_RBL_ALGO_QUICKLZ);
    write_le16(dst + 6, BOOT_RBL_ALGO2_CRC);
    write_le32(dst + 8, timestamp);
    memcpy(dst + 12, "app", 4);
    memcpy(dst + 28, "v1.1.0", 7);
#ifdef QBOOT_PRODUCT_CODE
    memcpy(dst + 52, QBOOT_PRODUCT_CODE, strlen(QBOOT_PRODUCT_CODE));
#endif
    meta.pkg_crc = boot_ota_crc32(dst + BOOT_RBL_HEADER_SIZE, pos);
    meta.raw_crc = boot_ota_crc32(build_raw_buf, RAW_IMAGE_SIZE);
    meta.raw_size = RAW_IMAGE_SIZE;
    meta.pkg_size = (uint32_t)pos;
    meta.timestamp = timestamp;
    meta.total_size = BOOT_RBL_HEADER_SIZE + pos;
    write_le32(dst + 76, (flags & RBL_FLAG_CORRUPT_PKG_CRC) ? meta.pkg_crc ^ 1U : meta.pkg_crc);
    write_le32(dst + 80, (flags & RBL_FLAG_CORRUPT_RAW_CRC) ? meta.raw_crc ^ 1U : meta.raw_crc);
    write_le32(dst + 84, (flags & RBL_FLAG_CORRUPT_RAW_SIZE) ? meta.raw_size + 1U : meta.raw_size);
    write_le32(dst + 88, meta.pkg_size);
    write_le32(dst + 92, boot_ota_crc32(dst, 92U));
    return meta;
}

static image_meta_t put_download(uint32_t seed, uint32_t timestamp, bool marker, unsigned flags)
{
    memset(download_mem, 0xFF, sizeof(download_mem));
    return build_rbl_image(download_mem, seed, timestamp, marker, flags);
}

static image_meta_t put_factory(uint32_t seed, uint32_t timestamp, bool marker, unsigned flags)
{
    memset(factory_mem, 0xFF, sizeof(factory_mem));
    return build_rbl_image(factory_mem, seed, timestamp, marker, flags);
}

static void reset_all(void)
{
    memset(system_mem, 0xFF, sizeof(system_mem));
    memset(download_mem, 0xFF, sizeof(download_mem));
    memset(factory_mem, 0xFF, sizeof(factory_mem));
    memset(app_mem, 0xFF, sizeof(app_mem));
    system_part.len = SYSTEM_SIZE;
    download_part.len = DOWNLOAD_SIZE;
    factory_part.len = FACTORY_SIZE;
    app_part.len = APP_SIZE;
    reset_faults();
}

static void write_release_sign(const struct fal_partition *part, const image_meta_t *meta)
{
    size_t offset = ((BOOT_RBL_HEADER_SIZE + meta->pkg_size + 7U) / 8U) * 8U;
    uint8_t *mem = mem_for(part);
    write_le32(mem + offset, BOOT_RBL_RELEASE_SIGN_WORD);
}

static bool release_sign_set(const struct fal_partition *part, const image_meta_t *meta)
{
    size_t offset = ((BOOT_RBL_HEADER_SIZE + meta->pkg_size + 7U) / 8U) * 8U;
    uint8_t *mem = mem_for(part);
    return mem[offset + 0] == 0xAA && mem[offset + 1] == 0xAA &&
           mem[offset + 2] == 0x55 && mem[offset + 3] == 0x55;
}

static void test_codec_and_shared_helpers(void)
{
    BootState state, decoded, first, second, selected;
    uint8_t record[BOOT_STATE_RECORD_SIZE];
    int slot = 99;

    boot_state_default(&state);
    assert(state.mode == BOOT_STATE_CONFIRMED);
    boot_state_mark_trial(&state, 0x12345678U, 42U, 2U);
    assert(boot_state_encode(record, &state) == BOOT_STATE_RECORD_SIZE);
    assert(boot_state_decode(record, sizeof(record), &decoded));
    assert(decoded.mode == BOOT_STATE_TRIAL && decoded.trial_count == 2 &&
           decoded.image_crc == 0x12345678U && decoded.image_timestamp == 42U);
    record[20] ^= 1U;
    assert(!boot_state_decode(record, sizeof(record), &decoded));
    boot_state_mark_trial(&state, 1U, 1U, BOOT_STATE_MAX_TRIALS + 1U);
    boot_state_encode(record, &state);
    assert(!boot_state_decode(record, sizeof(record), &decoded));
    assert(boot_state_generation_newer(2U, 1U));
    assert(!boot_state_generation_newer(1U, 2U));

    boot_state_default(&first);
    boot_state_default(&second);
    first.generation = 5U;
    second.generation = 6U;
    assert(boot_state_select_slot(&first, true, &second, true, &selected, &slot));
    assert(slot == 1 && selected.generation == 6U);
    assert(boot_state_select_slot(&first, true, &second, false, &selected, &slot));
    assert(slot == 0 && selected.generation == 5U);
    assert(boot_state_select_slot(&first, false, &second, true, &selected, &slot));
    assert(slot == 1 && selected.generation == 6U);
    assert(!boot_state_select_slot(&first, false, &second, false, &selected, &slot));
    assert(slot == -1 && selected.mode == BOOT_STATE_CONFIRMED);
    assert(boot_state_next_generation(false, 0U) == 1U);
    assert(boot_state_next_generation(true, 7U) == 8U);
    assert(boot_state_next_generation(true, UINT32_MAX) == 1U);

    boot_state_mark_confirmed_image(&state, 0xAABBCCDDU, 123U);
    assert(state.mode == BOOT_STATE_CONFIRMED && state.trial_count == 0U &&
           state.image_crc == 0xAABBCCDDU && state.image_timestamp == 123U);
}

static void test_pending_and_same_image(void)
{
    BootState state;
    image_meta_t meta;
    uint32_t generation;

    reset_all();
    meta = put_download(3U, 100U, true, 0U);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_note_download());
    assert(boot_state_load(&state));
    assert(state.mode == BOOT_STATE_TRIAL && state.trial_count == 1U &&
           state.image_timestamp == 100U && state.image_crc == meta.pkg_crc);
    generation = state.generation;
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.generation == generation &&
           state.trial_count == 1U);

    /* A released image must not reset a confirmed state. */
    boot_state_mark_confirmed(&state);
    assert(boot_state_store(&state));
    write_release_sign(&download_part, &meta);
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
}

static void test_legacy_image_skips_trial(void)
{
    BootState state;
    image_meta_t meta;
    uint32_t generation;

    reset_all();
    meta = put_download(4U, 200U, false, 0U);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_note_download());
    assert(boot_state_load(&state));
    assert(state.mode == BOOT_STATE_CONFIRMED && state.trial_count == 0U &&
           state.image_timestamp == 200U && state.image_crc == meta.pkg_crc);
    generation = state.generation;
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.generation == generation);

    /* Replacing an armed trial with a legacy image must stop trial counting. */
    reset_all();
    put_download(5U, 201U, true, 0U);
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL);
    put_download(6U, 202U, false, 0U);
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED &&
           state.image_timestamp == 202U);
}

static void test_invalid_download_not_armed(void)
{
    BootState state;
    image_meta_t meta;

    reset_all();
    meta = put_download(7U, 300U, true, RBL_FLAG_CORRUPT_PKG_CRC);
    assert(boot_state_note_download());
    assert(!boot_state_load(&state));
    assert(system_mem[0] == 0xFF && system_mem[BOOT_STATE_SLOT_SIZE] == 0xFF);

    reset_all();
    meta = put_download(8U, 301U, true, RBL_FLAG_CORRUPT_RAW_CRC);
    (void)meta;
    assert(boot_state_note_download());
    assert(!boot_state_load(&state));

    /* Header valid, compressed payload damaged, package CRC recomputed so the
       raw/decompress check must be what rejects it. */
    reset_all();
    meta = put_download(9U, 302U, true, 0U);
    download_mem[BOOT_RBL_HEADER_SIZE + 12U] ^= 0x5AU;
    write_le32(download_mem + 76,
               boot_ota_crc32(download_mem + BOOT_RBL_HEADER_SIZE, meta.pkg_size));
    write_le32(download_mem + 92, boot_ota_crc32(download_mem, 92U));
    {
        boot_image_info_t info;
        boot_image_status_t st = boot_image_validate_partition(
            &download_part, app_part.len, TEST_PROD_CODE, &info);
        assert(st != BOOT_IMAGE_OK);
    }
    assert(boot_state_note_download());
    assert(!boot_state_load(&state));
}

static void test_trials_and_rollback(void)
{
    BootState state;
    image_meta_t factory;

    reset_all();
    factory = put_factory(11U, 777U, true, 0U);
    put_download(12U, 400U, true, 0U);
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.trial_count == 1U);

    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.trial_count == 2U);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.trial_count == 3U);

    /* Same download image (already the failed trial) triggers rollback. */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 1U && state.image_timestamp == 777U &&
           state.image_crc == factory.pkg_crc);
    assert(memcmp(download_mem, factory_mem, factory.total_size) == 0);
    assert(!release_sign_set(&download_part, &factory));

    /* Legacy factory rollback restores directly to CONFIRMED, never trial. */
    reset_all();
    factory = put_factory(13U, 778U, false, 0U);
    put_download(14U, 401U, true, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED &&
           state.trial_count == 0U && state.image_timestamp == 778U &&
           state.image_crc == factory.pkg_crc);
    assert(memcmp(download_mem, factory_mem, factory.total_size) == 0);
}

static void test_trial3_new_download_and_loop_guard(void)
{
    BootState state;
    image_meta_t newer;
    size_t generation;

    reset_all();
    put_factory(21U, 900U, true, 0U);
    put_download(22U, 500U, true, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */
    assert(boot_state_load(&state) && state.trial_count == 3U);

    /* New valid pending image must not be overwritten by factory rollback. */
    newer = put_download(23U, 501U, true, 0U);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 3U && state.image_timestamp == 500U);
    {
        boot_image_info_t info;
        assert(boot_image_validate_partition(&download_part, app_part.len,
                                             TEST_PROD_CODE, &info) == BOOT_IMAGE_OK);
        assert(info.hdr.pkg_crc == newer.pkg_crc && info.hdr.time_stamp == 501U);
    }
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.trial_count == 1U &&
           state.image_timestamp == 501U && state.image_crc == newer.pkg_crc);

    /* Factory containing the same unconfirmed image must not loop copying. */
    reset_all();
    (void)put_factory(24U, 600U, true, 0U);
    put_download(24U, 600U, true, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */
    assert(boot_state_load(&state) && state.trial_count == 3U);
    generation = state.generation;
    memset(download_mem + 64U, 0x5A, 64U); /* marker that copy must not happen */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(download_mem[64] == 0x5A);
    assert(boot_state_load(&state) && state.trial_count == 3U &&
           state.generation == generation);
}

static void test_explicit_restore_and_errors(void)
{
    BootState state;
    image_meta_t factory;
    boot_image_info_t info;

    /* Marker factory restore queues trial 1. */
    reset_all();
    factory = put_factory(31U, 901U, true, 0U);
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 1U && state.image_timestamp == 901U &&
           state.image_crc == factory.pkg_crc);
    assert(memcmp(download_mem, factory_mem, factory.total_size) == 0);

    /* Legacy marker-less factory restores to CONFIRMED. */
    reset_all();
    factory = put_factory(32U, 902U, false, 0U);
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED &&
           state.image_timestamp == 902U && state.image_crc == factory.pkg_crc);

    /* Invalid header/package CRC clears the request and leaves download intact. */
    reset_all();
    put_factory(33U, 903U, true, RBL_FLAG_CORRUPT_PKG_CRC);
    memset(download_mem, 0x3C, sizeof(download_mem));
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(download_mem[0] == 0x3C);

    /* Package CRC valid but raw CRC/decompression invalid is rejected too. */
    reset_all();
    put_factory(34U, 904U, true, RBL_FLAG_CORRUPT_RAW_CRC);
    memset(download_mem, 0x3D, sizeof(download_mem));
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(download_mem[0] == 0x3D);

    /* Explicit factory->len precheck rejects a short factory partition. */
    reset_all();
    factory = put_factory(35U, 905U, true, 0U);
    factory_part.len = factory.total_size - 1U;
    assert(boot_image_validate_partition(&factory_part, app_part.len,
                                         TEST_PROD_CODE, &info) != BOOT_IMAGE_OK);
    memset(download_mem, 0x3E, sizeof(download_mem));
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(download_mem[0] == 0x3E);
    factory_part.len = FACTORY_SIZE;

    /* Transient factory read failure preserves the restore request. */
    reset_all();
    put_factory(36U, 906U, true, 0U);
    memset(download_mem, 0x3F, sizeof(download_mem));
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    arm_fault_count(FAL_FAULT_READ, &factory_part, -1, 1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_FACTORY_RESTORE);
    assert(download_mem[0] == 0x3F);

    /* Transient copy write failure also preserves the restore request. */
    arm_fault(FAL_FAULT_WRITE, &download_part, -1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_FACTORY_RESTORE);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
}

static void test_rollback_failure_and_loop_guard(void)
{
    BootState state;

    reset_all();
    put_factory(41U, 1000U, true, RBL_FLAG_CORRUPT_RAW_CRC);
    put_download(42U, 700U, true, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */

    /* Invalid factory at 3/3 records failure and keeps trial state. */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 3U && state.image_timestamp == 700U);

    /* A transient factory read I/O error also preserves trial state for retry. */
    reset_all();
    put_factory(43U, 1001U, true, 0U);
    put_download(44U, 701U, true, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */
    arm_fault_count(FAL_FAULT_READ, &factory_part, -1, 1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    reset_faults();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 3U && state.image_timestamp == 701U);
}

static void test_store_retry_fallback_and_failures(void)
{
    BootState state;
    BootState loaded;
    uint32_t first_generation;
    image_meta_t factory;

    reset_all();
    boot_state_default(&state);
    boot_state_mark_confirmed_image(&state, 1U, 1U);
    assert(boot_state_store(&state));
    first_generation = state.generation;

    /* Retry once inside the same target slot. */
    state.image_timestamp = 2U;
    arm_fault_count(FAL_FAULT_ERASE, &system_part, 1, 1);
    assert(boot_state_store(&state));
    reset_faults();
    assert(boot_state_load(&loaded) && loaded.image_timestamp == 2U &&
           loaded.generation == first_generation + 1U);

    /* Persistent erase failure of one slot falls back to the current slot. */
    state.image_timestamp = 3U;
    arm_fault(FAL_FAULT_ERASE, &system_part, 1);
    assert(boot_state_store(&state));
    reset_faults();
    assert(boot_state_load(&loaded) && loaded.image_timestamp == 3U &&
           loaded.generation == first_generation + 2U);

    /* Persistent write failure of the same target slot also falls back. */
    state.image_timestamp = 4U;
    arm_fault(FAL_FAULT_WRITE, &system_part, 1);
    assert(boot_state_store(&state));
    reset_faults();
    assert(boot_state_load(&loaded) && loaded.image_timestamp == 4U &&
           loaded.generation == first_generation + 3U);

    /* Persistent failure of both slots reports false. */
    state.image_timestamp = 4U;
    arm_fault(FAL_FAULT_ANY, &system_part, -1);
    assert(!boot_state_store(&state));
    reset_faults();

    /* note_download must fail closed when trial state cannot be stored. */
    reset_all();
    put_download(51U, 1100U, true, 0U);
    arm_fault(FAL_FAULT_ERASE, &system_part, -1);
    assert(!boot_state_note_download());
    reset_faults();
    assert(!boot_state_load(&loaded));

    /* prepare_boot trial increment must fail closed on persistence failure. */
    reset_all();
    put_download(52U, 1101U, true, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_load(&loaded) && loaded.trial_count == 2U);
    arm_fault(FAL_FAULT_ERASE, &system_part, -1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();
    assert(boot_state_load(&loaded) && loaded.trial_count == 2U);

    /* Restore queued state persistence failure is fail-closed too. */
    reset_all();
    factory = put_factory(53U, 1102U, true, 0U);
    (void)factory;
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    arm_fault(FAL_FAULT_ERASE, &system_part, -1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();
    assert(boot_state_load(&loaded) && loaded.mode == BOOT_STATE_FACTORY_RESTORE);
}

static void test_corrupt_newest_slot_falls_back(void)
{
    BootState state;

    reset_all();
    boot_state_default(&state);
    boot_state_mark_trial(&state, 1U, 1U, 1U);
    assert(boot_state_store(&state));
    state.trial_count = 2U;
    assert(boot_state_store(&state));
    assert(boot_state_load(&state) && state.trial_count == 2U);
    /* Corrupt the newest slot's CRC; the previous generation remains usable. */
    system_mem[BOOT_STATE_SLOT_SIZE + 20U] ^= 0xFFU;
    assert(boot_state_load(&state) && state.trial_count == 1U);
}

int main(void)
{
    test_codec_and_shared_helpers();
    test_pending_and_same_image();
    test_legacy_image_skips_trial();
    test_invalid_download_not_armed();
    test_trials_and_rollback();
    test_trial3_new_download_and_loop_guard();
    test_explicit_restore_and_errors();
    test_rollback_failure_and_loop_guard();
    test_store_retry_fallback_and_failures();
    test_corrupt_newest_slot_falls_back();
    puts("boot_state passed");
    return 0;
}
