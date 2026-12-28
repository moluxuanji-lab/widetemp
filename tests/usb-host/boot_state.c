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
static uint32_t fault_addr = UINT32_MAX;

static void reset_faults(void)
{
    fault_op = FAL_FAULT_ANY;
    fault_part = NULL;
    fault_slot = -1;
    fault_remaining = 0;
    fault_addr = UINT32_MAX;
}

static void set_fault(int op, const struct fal_partition *part, int slot, int remaining)
{
    fault_op = op;
    fault_part = part;
    fault_slot = slot;
    fault_remaining = remaining;
    fault_addr = UINT32_MAX;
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
    if (fault_addr != UINT32_MAX && addr != fault_addr)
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

static void fail_download_read_at(uint32_t addr)
{
    set_fault(FAL_FAULT_READ, &download_part, -1, 1);
    fault_addr = addr;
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

static bool corrupt_readback, skip_slot_read;
static bool wrote_slot;
int fal_partition_read(const struct fal_partition *part, uint32_t addr,
                       uint8_t *buf, size_t size)
{
    uint8_t *mem = (uint8_t *)mem_for(part);
    assert(mem != NULL && addr <= part->len && size <= part->len - addr && buf != NULL);
    if (fault_hit(FAL_FAULT_READ, part, addr))
        return -1;
    if (part == &system_part && skip_slot_read)
        return (int)size;
    memcpy(buf, mem + addr, size);
    if (part == &system_part && corrupt_readback && wrote_slot)
        buf[0] ^= 1U;
    return (int)size;
}

int fal_partition_write(const struct fal_partition *part, uint32_t addr,
                        const uint8_t *buf, size_t size)
{
    uint8_t *mem = (uint8_t *)mem_for(part);
    assert(mem != NULL && addr <= part->len && size <= part->len - addr && buf != NULL);
    if (fault_hit(FAL_FAULT_WRITE, part, addr))
        return -1;
    if (part == &system_part) wrote_slot = true;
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
                                    unsigned flags)
{
    image_meta_t meta;
    static qlz_state_compress compress_state;
    size_t pos = 0U;
    size_t offset = 0U;

    for (size_t i = 0U; i < RAW_IMAGE_SIZE; ++i)
        build_raw_buf[i] = (uint8_t)((seed * 17U + i * 3U + (i >> 5)) & 0x7FU);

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

static image_meta_t put_download(uint32_t seed, uint32_t timestamp, unsigned flags)
{
    memset(download_mem, 0xFF, sizeof(download_mem));
    return build_rbl_image(download_mem, seed, timestamp, flags);
}

static image_meta_t put_factory(uint32_t seed, uint32_t timestamp, unsigned flags)
{
    memset(factory_mem, 0xFF, sizeof(factory_mem));
    return build_rbl_image(factory_mem, seed, timestamp, flags);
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

static uint32_t release_sign_offset(const image_meta_t *meta)
{
    return ((BOOT_RBL_HEADER_SIZE + meta->pkg_size + 7U) / 8U) * 8U;
}

static void write_release_sign(const struct fal_partition *part, const image_meta_t *meta)
{
    size_t offset = release_sign_offset(meta);
    uint8_t *mem = mem_for(part);
    write_le32(mem + offset, BOOT_RBL_RELEASE_SIGN_WORD);
}

static bool release_sign_set(const struct fal_partition *part, const image_meta_t *meta)
{
    size_t offset = release_sign_offset(meta);
    uint8_t *mem = mem_for(part);
    return mem[offset + 0] == 0xAA && mem[offset + 1] == 0xAA &&
           mem[offset + 2] == 0x55 && mem[offset + 3] == 0x55;
}

static void test_codec(void)
{
    BootState state, decoded;
    uint8_t record[BOOT_STATE_RECORD_SIZE];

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
}

static void test_pending_and_same_image(void)
{
    BootState state;
    image_meta_t meta;
    uint32_t generation;

    reset_all();
    meta = put_download(3U, 100U, 0U);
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

static void test_invalid_download_not_armed(void)
{
    BootState state;
    image_meta_t meta;

    reset_all();
    meta = put_download(7U, 300U, RBL_FLAG_CORRUPT_PKG_CRC);
    assert(!boot_state_note_download());
    assert(!boot_state_load(&state));
    assert(system_mem[0] == 0xFF && system_mem[BOOT_STATE_SLOT_SIZE] == 0xFF);

    reset_all();
    meta = put_download(8U, 301U, RBL_FLAG_CORRUPT_RAW_CRC);
    (void)meta;
    assert(!boot_state_note_download());
    assert(!boot_state_load(&state));

    /* Header valid, compressed payload damaged, package CRC recomputed so the
       raw/decompress check must be what rejects it. */
    reset_all();
    meta = put_download(9U, 302U, 0U);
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
    assert(!boot_state_note_download());
    assert(!boot_state_load(&state));
}

static void test_trials_and_rollback(void)
{
    BootState state;
    image_meta_t factory;

    reset_all();
    factory = put_factory(11U, 777U, 0U);
    put_download(12U, 400U, 0U);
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


}

static void test_trial3_new_download(void)
{
    BootState state;
    image_meta_t newer;
    image_meta_t released;

    reset_all();
    put_factory(21U, 900U, 0U);
    put_download(22U, 500U, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */
    assert(boot_state_load(&state) && state.trial_count == 3U);

    /* New valid pending image must not be overwritten by factory rollback. */
    newer = put_download(23U, 501U, 0U);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_DOWNLOAD_PENDING);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 3U && state.image_timestamp == 500U);
    {
        boot_image_info_t info;
        assert(boot_image_validate_partition(&download_part, app_part.len,
                                             TEST_PROD_CODE, &info) == BOOT_IMAGE_OK);
        assert(info.hdr.pkg_crc == newer.pkg_crc && info.hdr.time_stamp == 501U);
    }
    put_download(22U, 500U, 0U);
    assert(!boot_state_note_download() && boot_state_blocks_app());
    newer = put_download(23U, 501U, 0U);
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.trial_count == 1U &&
           state.image_timestamp == 501U && state.image_crc == newer.pkg_crc);

    /* A different image that is already released is not a pending upload. */
    reset_all();
    put_factory(24U, 902U, 0U);
    put_download(25U, 502U, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */
    released = put_download(26U, 503U, 0U);
    write_release_sign(&download_part, &released);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
    assert(boot_state_load(&state) && state.trial_count == 1U &&
           state.image_timestamp == 902U);

    /* Reading the download image during the 3/3 check fails closed. */
    reset_all();
    put_factory(27U, 903U, 0U);
    put_download(28U, 504U, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */
    arm_fault_count(FAL_FAULT_READ, &download_part, -1, 1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 3U && state.image_timestamp == 504U);

    /* Reading the release sign after a valid new image also fails closed. */
    newer = put_download(29U, 505U, 0U);
    fail_download_read_at(release_sign_offset(&newer));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    assert(fault_remaining == 0);
    reset_faults();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 3U && state.image_timestamp == 504U);
}

static void test_explicit_restore_and_errors(void)
{
    BootState state;
    image_meta_t factory;
    boot_image_info_t info;

    /* Valid factory restore queues trial 1. */
    reset_all();
    factory = put_factory(31U, 901U, 0U);
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 1U && state.image_timestamp == 901U &&
           state.image_crc == factory.pkg_crc);
    assert(memcmp(download_mem, factory_mem, factory.total_size) == 0);

    /* Invalid header/package CRC clears the request and leaves download intact. */
    reset_all();
    put_factory(33U, 903U, RBL_FLAG_CORRUPT_PKG_CRC);
    memset(download_mem, 0x3C, sizeof(download_mem));
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(download_mem[0] == 0x3C);

    /* Package CRC valid but raw CRC/decompression invalid is rejected too. */
    reset_all();
    put_factory(34U, 904U, RBL_FLAG_CORRUPT_RAW_CRC);
    memset(download_mem, 0x3D, sizeof(download_mem));
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(download_mem[0] == 0x3D);

    /* Explicit factory->len precheck rejects a short factory partition. */
    reset_all();
    factory = put_factory(35U, 905U, 0U);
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
    put_factory(36U, 906U, 0U);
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

static void test_rollback_failure(void)
{
    BootState state;

    reset_all();
    put_factory(41U, 1000U, RBL_FLAG_CORRUPT_RAW_CRC);
    put_download(42U, 700U, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */

    /* Invalid factory at 3/3 records failure and keeps trial state. */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    assert(boot_state_blocks_app());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 3U && state.image_timestamp == 700U);

    /* A transient factory read I/O error also preserves trial state for retry. */
    reset_all();
    put_factory(43U, 1001U, 0U);
    put_download(44U, 701U, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */
    arm_fault_count(FAL_FAULT_READ, &factory_part, -1, 1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    assert(boot_state_blocks_app());
    reset_faults();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 3U && state.image_timestamp == 701U);

    /* A transient download write failure while copying factory retains the
       trial state; the next boot retries the rollback. */
    reset_all();
    put_factory(45U, 1002U, 0U);
    put_download(46U, 702U, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */
    arm_fault(FAL_FAULT_WRITE, &download_part, -1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    assert(boot_state_blocks_app());
    reset_faults();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 3U && state.image_timestamp == 702U);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
    assert(boot_state_load(&state) && state.trial_count == 1U &&
           state.image_timestamp == 1002U);

    /* Persisting the restored trial state fails closed; the copied factory
       image is then treated as a new valid download on the next boot. */
    reset_all();
    put_factory(47U, 1003U, 0U);
    put_download(48U, 703U, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 3 */
    arm_fault(FAL_FAULT_ERASE, &system_part, -1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 3U && state.image_timestamp == 703U);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_DOWNLOAD_PENDING);
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 1U && state.image_timestamp == 1003U);
}

static void test_note_download_io_and_header_failures(void)
{
    BootState state;

    /* Reading the download header fails closed and does not arm a trial. */
    reset_all();
    put_download(71U, 1300U, 0U);
    arm_fault_count(FAL_FAULT_READ, &download_part, -1, 1);
    assert(!boot_state_note_download());
    reset_faults();
    assert(!boot_state_load(&state));

    image_meta_t released = put_download(72U, 1300U, 0U);
    write_release_sign(&download_part, &released);
    assert(!boot_state_note_download() && boot_state_blocks_app());
    reset_all();
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);

    /* An invalid header is left for the audit path to clear and is not armed. */
    reset_all();
    put_download(72U, 1301U, 0U);
    download_mem[0] ^= 0xFFU;
    assert(boot_state_note_download());
    assert(!boot_state_load(&state));

    /* A raw-size mismatch is rejected by full image validation. */
    reset_all();
    put_download(73U, 1302U, RBL_FLAG_CORRUPT_RAW_SIZE);
    assert(!boot_state_note_download());
    write_le32(download_mem + 84, RAW_IMAGE_SIZE - 1U);
    write_le32(download_mem + 80, boot_ota_crc32(build_raw_buf, RAW_IMAGE_SIZE - 1U));
    write_le32(download_mem + 92, boot_ota_crc32(download_mem, 92U));
    assert(!boot_state_note_download());
    image_meta_t malformed = put_download(73U, 1303U, 0U);
    memset(download_mem + BOOT_RBL_HEADER_SIZE + 5, 0, 4);
    write_le32(download_mem + 76, boot_ota_crc32(download_mem + 96, malformed.pkg_size));
    write_le32(download_mem + 92, boot_ota_crc32(download_mem, 92U));
    boot_image_info_t invalid;
    assert(boot_image_validate_partition(&download_part, app_part.len, TEST_PROD_CODE,
                                         &invalid) == BOOT_IMAGE_ERR_DECOMPRESS);
    assert(!boot_state_note_download());
    image_meta_t damaged = put_download(73U, 1303U, 0U);
    memset(download_mem + BOOT_RBL_HEADER_SIZE, 0, 4);
    write_le32(download_mem + 76, boot_ota_crc32(download_mem + 96, damaged.pkg_size));
    write_le32(download_mem + 92, boot_ota_crc32(download_mem, 92U));
    assert(!boot_state_note_download());
    assert(!boot_state_load(&state));

    /* Release-sign read I/O failure fails closed. */
    reset_all();
    image_meta_t pending = put_download(74U, 1303U, 0U);
    fail_download_read_at(release_sign_offset(&pending));
    assert(!boot_state_note_download());
    assert(fault_remaining == 0);
    reset_faults();
    assert(!boot_state_load(&state));

    /* Full image validation read I/O failure fails closed. */
    reset_all();
    put_download(75U, 1304U, 0U);
    fail_download_read_at(BOOT_RBL_HEADER_SIZE);
    assert(!boot_state_note_download());
    assert(fault_remaining == 0);
    reset_faults();
    assert(!boot_state_load(&state));
}

static void test_store_generation_wrap_and_api_guards(void)
{
    BootState state;
    BootState loaded;
    uint8_t record[BOOT_STATE_RECORD_SIZE];
    boot_image_info_t info;

    /* Generation wraps from UINT32_MAX to 1 while the new slot stays newest. */
    reset_all();
    boot_state_default(&state);
    state.generation = UINT32_MAX;
    boot_state_encode(record, &state);
    memcpy(system_mem, record, sizeof(record));
    boot_state_default(&state);
    boot_state_mark_trial(&state, 9U, 9U, 1U);
    assert(boot_state_store(&state));
    assert(state.generation == 1U);
    assert(boot_state_load(&loaded) && loaded.generation == 1U &&
           loaded.mode == BOOT_STATE_TRIAL && loaded.trial_count == 1U);
    assert(!boot_state_load(NULL));
    assert(!boot_state_store(NULL));

    /* Direct restore helper copies a valid factory and rejects an invalid one. */
    reset_all();
    put_factory(81U, 1400U, 0U);
    assert(boot_state_restore_factory());
    assert(boot_image_validate_partition(&download_part, app_part.len,
                                         TEST_PROD_CODE, &info) == BOOT_IMAGE_OK);
    assert(info.hdr.time_stamp == 1400U);
    reset_all();
    put_factory(82U, 1401U, RBL_FLAG_CORRUPT_RAW_CRC);
    memset(download_mem, 0x5A, sizeof(download_mem));
    assert(!boot_state_restore_factory());
    assert(download_mem[0] == 0x5A);
}

static void test_store_retry_fallback_and_failures(void)
{
    BootState state;
    BootState loaded;
    uint32_t first_generation;
    image_meta_t factory;

    reset_all();
    boot_state_default(&state);
    boot_state_mark_confirmed(&state);
    state.image_crc = 1U;
    state.image_timestamp = 1U;
    assert(boot_state_store(&state));
    first_generation = state.generation;

    /* Retry once inside the same target slot. */
    state.image_timestamp = 2U;
    arm_fault_count(FAL_FAULT_ERASE, &system_part, 1, 1);
    assert(boot_state_store(&state));
    reset_faults();
    assert(boot_state_load(&loaded) && loaded.image_timestamp == 2U &&
           loaded.generation == first_generation + 1U);

    for (int operation = 0; operation < 2; ++operation) {
        state.image_timestamp = 3U;
        arm_fault(operation ? FAL_FAULT_WRITE : FAL_FAULT_ERASE, &system_part, 0);
        assert(!boot_state_store(&state));
        reset_faults();
        assert(boot_state_load(&loaded) && loaded.image_timestamp == 2U &&
               loaded.generation == first_generation + 1U);
    }
    arm_fault(FAL_FAULT_READ, &system_part, 1);
    assert(!boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();

    skip_slot_read = true;
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED && boot_state_blocks_app());
    assert(!boot_state_store(&state));
    skip_slot_read = false;
    wrote_slot = false;
    corrupt_readback = true;
    assert(!boot_state_store(&state));
    corrupt_readback = false;
    assert(boot_state_decode(system_mem + BOOT_STATE_SLOT_SIZE, BOOT_STATE_RECORD_SIZE,
                             &loaded) && loaded.image_timestamp == 2U);

    /* Persistent failure of both slots reports false. */
    state.image_timestamp = 4U;
    arm_fault(FAL_FAULT_ANY, &system_part, -1);
    assert(!boot_state_store(&state));
    reset_faults();

    /* note_download must fail closed when trial state cannot be stored. */
    reset_all();
    put_download(51U, 1100U, 0U);
    arm_fault(FAL_FAULT_ERASE, &system_part, -1);
    assert(!boot_state_note_download());
    reset_faults();
    assert(!boot_state_load(&loaded));

    /* prepare_boot trial increment must fail closed on persistence failure. */
    reset_all();
    put_download(52U, 1101U, 0U);
    assert(boot_state_note_download());
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL); /* 2 */
    assert(boot_state_load(&loaded) && loaded.trial_count == 2U);
    arm_fault(FAL_FAULT_ERASE, &system_part, -1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();
    assert(boot_state_load(&loaded) && loaded.trial_count == 2U);

    /* Restore queued state persistence failure is fail-closed too. */
    reset_all();
    factory = put_factory(53U, 1102U, 0U);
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

static void test_damaged_trial_recovery(void)
{
    BootState state;
    reset_all();
    image_meta_t factory = put_factory(58U, 1600U, 0U);
    boot_state_default(&state);
    state.image_crc = 1U;
    state.image_timestamp = 2U;
    assert(boot_state_store(&state));
    image_meta_t image = put_download(59U, 1601U, 0U);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_note_download());
    write_release_sign(&download_part, &image);
    system_mem[BOOT_STATE_SLOT_SIZE + 20U] ^= 1U;
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL && boot_state_blocks_app());
    download_mem[96] ^= 1U;
    assert(!boot_state_note_download() && boot_state_blocks_app());
    download_mem[96] ^= 1U;
    arm_fault(FAL_FAULT_ERASE, &system_part, 1);
    assert(!boot_state_note_download() && boot_state_blocks_app());
    reset_faults();
    assert(boot_state_load(&state) && state.image_crc == 1U);
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 2U && state.image_crc == image.pkg_crc);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.trial_count == 3U);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
    assert(boot_state_load(&state) && state.image_crc == factory.pkg_crc);
    memset(system_mem, 0, sizeof(system_mem));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED && boot_state_blocks_app());
}

static void write_valid_app_image(uint32_t seed, const image_meta_t *qboot_tail_src)
{
    memset(app_mem, 0xFF, sizeof(app_mem));
    write_le32(app_mem + 0U, 0x20020000U);
    write_le32(app_mem + 4U, 0x08020241U);
    for (size_t i = 8U; i < RAW_IMAGE_SIZE; ++i)
        app_mem[i] = (uint8_t)((seed * 29U + i * 7U) & 0xFFU);
    if (qboot_tail_src != NULL) {
        uint8_t *tail = app_mem + APP_SIZE - BOOT_RBL_HEADER_SIZE;
        memcpy(tail,
               qboot_tail_src == (const image_meta_t *)1 ? download_mem : factory_mem,
               BOOT_RBL_HEADER_SIZE);
        /* Keep valid vectors while ensuring tail raw_crc matches app_mem[0..raw_size). */
        write_le32(tail + 80U, boot_ota_crc32(app_mem, RAW_IMAGE_SIZE));
        write_le32(tail + 92U, boot_ota_crc32(tail, 92U));
    }
}

static bool read_digest_test(uint32_t *crc_out)
{
    uint32_t best_gen = 0U;
    uint32_t best_crc = 0U;
    bool found = false;
    for (unsigned slot = 0U; slot < 2U; ++slot) {
        const uint8_t *r = system_mem + (size_t)(2U + slot) * BOOT_STATE_SLOT_SIZE;
        if (boot_state_get32(r + 0) != UINT32_C(0x57544144) ||
            boot_state_get16(r + 4) != UINT16_C(1) ||
            boot_state_get32(r + 16) != boot_state_crc32(r, 16U))
            continue;
        uint32_t gen = boot_state_get32(r + 8);
        if (!found || boot_state_generation_newer(gen, best_gen)) {
            best_gen = gen;
            best_crc = boot_state_get32(r + 12);
            found = true;
        }
    }
    if (crc_out)
        *crc_out = best_crc;
    return found;
}

static void test_direct_flash_variant_1a(void)
{
    BootState state;
    uint32_t d1 = 0U, d2 = 0U;
    image_meta_t dl_meta, fac_meta;

    /* 1. Rescuing FACTORY_RESTORE after direct J-Link app flash clears state & pending download. */
    reset_all();
    put_factory(61U, 1700U, 0U);
    put_download(62U, 1701U, 0U);
    write_valid_app_image(1U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(read_digest_test(&d1));
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    /* Simulate direct SWD flash of a different app binary (no QBoot tail). */
    write_valid_app_image(2U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(!boot_state_blocks_app());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED &&
           state.trial_count == 0U && state.image_crc == 0U && state.image_timestamp == 0U);
    assert(boot_state_get32(download_mem) == UINT32_MAX);
    assert(read_digest_test(&d2) && d2 != d1);

    /* 2. Rescuing TRIAL 3/3 WITH valid factory image does not roll back new J-Link app. */
    reset_all();
    put_factory(63U, 1710U, 0U);
    dl_meta = put_download(64U, 1711U, 0U);
    write_release_sign(&download_part, &dl_meta);
    write_valid_app_image(3U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    boot_state_default(&state);
    boot_state_mark_trial(&state, dl_meta.pkg_crc, dl_meta.timestamp, BOOT_STATE_MAX_TRIALS);
    assert(boot_state_store(&state));
    write_valid_app_image(4U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(!boot_state_blocks_app());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(boot_state_get32(download_mem) == UINT32_MAX);

    /* 3. Rescuing TRIAL 3/3 WITHOUT valid factory image unblocks new J-Link app. */
    reset_all();
    dl_meta = put_download(65U, 1720U, 0U);
    write_release_sign(&download_part, &dl_meta);
    write_valid_app_image(5U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    boot_state_default(&state);
    boot_state_mark_trial(&state, dl_meta.pkg_crc, dl_meta.timestamp, BOOT_STATE_MAX_TRIALS);
    assert(boot_state_store(&state));
    write_valid_app_image(6U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(!boot_state_blocks_app());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);

    /* 4. Clearing stale unreleased download on CONFIRMED app change. */
    reset_all();
    write_valid_app_image(7U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    boot_state_default(&state);
    boot_state_mark_confirmed(&state);
    assert(boot_state_store(&state));
    put_download(66U, 1730U, 0U);
    write_valid_app_image(8U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(!boot_state_blocks_app());
    assert(boot_state_get32(download_mem) == UINT32_MAX);

    /* 5. Normal QBoot OTA trial 1 -> 2 -> 3 -> rollback still works with valid app + tail fw_info. */
    reset_all();
    fac_meta = put_factory(67U, 1740U, 0U);
    dl_meta = put_download(68U, 1741U, 0U);
    assert(boot_state_note_download());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL && state.trial_count == 1U);
    write_valid_app_image(68U, (const image_meta_t *)1);
    write_release_sign(&download_part, &dl_meta);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.trial_count == 2U);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.trial_count == 3U);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 1U && state.image_crc == fac_meta.pkg_crc);

    /* 6. Normal FACTORY_RESTORE after J-Link baseline boot (unchanged app CRC) still restores. */
    reset_all();
    fac_meta = put_factory(69U, 1750U, 0U);
    write_valid_app_image(9U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.image_crc == fac_meta.pkg_crc);

    /* 7. Mid-release power loss (unreleased download matches TRIAL state) is NOT wiped. */
    reset_all();
    write_valid_app_image(10U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    dl_meta = put_download(70U, 1760U, 0U);
    assert(boot_state_note_download());
    /* Simulate interrupted QBoot write leaving different app bytes with no tail. */
    write_valid_app_image(11U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL && state.trial_count == 2U);
    assert(boot_state_get32(download_mem) != UINT32_MAX);

    /* 8. QBoot OTA confirmed on Boot 1 records digest; later FACTORY_RESTORE works,
       and later direct J-Link flash clears FACTORY_RESTORE. */
    reset_all();
    fac_meta = put_factory(71U, 1770U, 0U);
    dl_meta = put_download(72U, 1771U, 0U);
    write_valid_app_image(72U, (const image_meta_t *)1);
    write_release_sign(&download_part, &dl_meta);
    boot_state_default(&state);
    boot_state_mark_confirmed(&state);
    state.image_crc = dl_meta.pkg_crc;
    state.image_timestamp = dl_meta.timestamp;
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(read_digest_test(&d1));
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot() == BOOT_PREPARE_RESTORE_QUEUED);
    /* Now simulate direct J-Link flash while FACTORY_RESTORE is set. */
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    write_valid_app_image(12U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(!boot_state_blocks_app());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);

    /* 9. Legacy upgrade (digest SLOT_EMPTY) rescues TRIAL without QBoot tail. */
    reset_all();
    dl_meta = put_download(73U, 1780U, 0U);
    write_release_sign(&download_part, &dl_meta);
    boot_state_default(&state);
    boot_state_mark_trial(&state, dl_meta.pkg_crc, dl_meta.timestamp, BOOT_STATE_MAX_TRIALS);
    assert(boot_state_store(&state));
    write_valid_app_image(13U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(!boot_state_blocks_app());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(boot_state_get32(download_mem) == UINT32_MAX);

    /* 10. I/O failure during direct-flash cleanup fails closed. */
    reset_all();
    write_valid_app_image(14U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    put_download(74U, 1790U, 0U);
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    write_valid_app_image(15U, NULL);
    arm_fault(FAL_FAULT_ERASE, &download_part, -1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();

    /* 11. Legacy non-WTAD log garbage in sectors 2 & 3 is treated as empty and reclaimed. */
    reset_all();
    memcpy(system_mem + 2U * BOOT_STATE_SLOT_SIZE, "01-01 11:51:25 W/ old log", 25U);
    memcpy(system_mem + 3U * BOOT_STATE_SLOT_SIZE, "01-01 11:51:25 W/ old log", 25U);
    put_factory(75U, 1800U, 0U);
    put_download(76U, 1801U, 0U);
    write_valid_app_image(16U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(read_digest_test(&d1));
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    write_valid_app_image(17U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(!boot_state_blocks_app());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(boot_state_get32(download_mem) == UINT32_MAX);
    assert(read_digest_test(&d2) && d2 != d1);

    /* 12. Corrupt WTAD in slot 0 + empty slot 1 recovers via slot 1 without overwriting slot 0. */
    reset_all();
    write_valid_app_image(18U, NULL);
    memset(system_mem + 2U * BOOT_STATE_SLOT_SIZE, 0xFF, BOOT_STATE_SLOT_SIZE);
    memset(system_mem + 3U * BOOT_STATE_SLOT_SIZE, 0xFF, BOOT_STATE_SLOT_SIZE);
    boot_state_put32(system_mem + 2U * BOOT_STATE_SLOT_SIZE, UINT32_C(0x57544144));
    boot_state_put16(system_mem + 2U * BOOT_STATE_SLOT_SIZE + 4U, UINT16_C(1));
    boot_state_put32(system_mem + 2U * BOOT_STATE_SLOT_SIZE + 16U, 0xDEADBEEFU);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(read_digest_test(&d1));
    assert(boot_state_get32(system_mem + 2U * BOOT_STATE_SLOT_SIZE + 16U) == 0xDEADBEEFU);
    /* Subsequent direct flash while FACTORY_RESTORE is active is rescued via recovered digest. */
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    write_valid_app_image(19U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(!boot_state_blocks_app());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(read_digest_test(&d2) && d2 != d1);
    /* A/B ping-pong now rotates gen=2 into slot 0 while preserving valid gen=1 (d1) in slot 1. */
    assert(boot_state_get32(system_mem + 2U * BOOT_STATE_SLOT_SIZE + 8U) == 2U);
    assert(boot_state_get32(system_mem + 3U * BOOT_STATE_SLOT_SIZE + 8U) == 1U);
    assert(boot_state_get32(system_mem + 3U * BOOT_STATE_SLOT_SIZE + 12U) == d1);

    /* 12b. Corrupt WTAD slot 0 + empty slot 1 under stale TRIAL rescues immediately into slot 1. */
    reset_all();
    dl_meta = put_download(77U, 1810U, 0U);
    write_release_sign(&download_part, &dl_meta);
    boot_state_default(&state);
    boot_state_mark_trial(&state, dl_meta.pkg_crc, dl_meta.timestamp, BOOT_STATE_MAX_TRIALS);
    assert(boot_state_store(&state));
    boot_state_put32(system_mem + 2U * BOOT_STATE_SLOT_SIZE, UINT32_C(0x57544144));
    boot_state_put16(system_mem + 2U * BOOT_STATE_SLOT_SIZE + 4U, UINT16_C(1));
    boot_state_put32(system_mem + 2U * BOOT_STATE_SLOT_SIZE + 16U, 0xCAFEBABEU);
    write_valid_app_image(20U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(!boot_state_blocks_app());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(boot_state_get32(download_mem) == UINT32_MAX);
    assert(read_digest_test(&d1));
    assert(boot_state_get32(system_mem + 2U * BOOT_STATE_SLOT_SIZE + 16U) == 0xCAFEBABEU);

    /* 13. BOTH WTAD digest slots damaged fails closed and leaves both slots untouched. */
    reset_all();
    write_valid_app_image(21U, NULL);
    for (unsigned s = 2U; s < 4U; ++s) {
        boot_state_put32(system_mem + (size_t)s * BOOT_STATE_SLOT_SIZE, UINT32_C(0x57544144));
        boot_state_put16(system_mem + (size_t)s * BOOT_STATE_SLOT_SIZE + 4U, UINT16_C(1));
        boot_state_put32(system_mem + (size_t)s * BOOT_STATE_SLOT_SIZE + 16U, 0xBAD00000U + s);
    }
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    assert(boot_state_get32(system_mem + 2U * BOOT_STATE_SLOT_SIZE + 16U) == 0xBAD00002U);
    assert(boot_state_get32(system_mem + 3U * BOOT_STATE_SLOT_SIZE + 16U) == 0xBAD00003U);

    /* 14. TRIAL + unreleased download with valid header but corrupt payload does NOT block rescue. */
    reset_all();
    write_valid_app_image(22U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    dl_meta = put_download(78U, 1820U, RBL_FLAG_CORRUPT_PKG_CRC);
    boot_state_default(&state);
    boot_state_mark_trial(&state, dl_meta.pkg_crc, dl_meta.timestamp, BOOT_STATE_MAX_TRIALS);
    assert(boot_state_store(&state));
    write_valid_app_image(23U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    assert(!boot_state_blocks_app());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(boot_state_get32(download_mem) == UINT32_MAX);

    /* 15. App read I/O failure fails closed and retains FACTORY_RESTORE state. */
    reset_all();
    write_valid_app_image(24U, NULL);
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    arm_fault(FAL_FAULT_READ, &app_part, -1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_FACTORY_RESTORE);

    /* 16. Digest read I/O failure fails closed and retains TRIAL state. */
    reset_all();
    dl_meta = put_download(79U, 1830U, 0U);
    write_release_sign(&download_part, &dl_meta);
    write_valid_app_image(25U, NULL);
    boot_state_default(&state);
    boot_state_mark_trial(&state, dl_meta.pkg_crc, dl_meta.timestamp, 1U);
    assert(boot_state_store(&state));
    arm_fault(FAL_FAULT_READ, &system_part, 2);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL && state.trial_count == 1U);

    /* 17. Download read I/O failure during mid_release check fails closed and retains TRIAL state. */
    reset_all();
    write_valid_app_image(26U, NULL);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_NORMAL);
    dl_meta = put_download(80U, 1840U, 0U);
    boot_state_default(&state);
    boot_state_mark_trial(&state, dl_meta.pkg_crc, dl_meta.timestamp, 1U);
    assert(boot_state_store(&state));
    write_valid_app_image(27U, NULL);
    arm_fault(FAL_FAULT_READ, &download_part, -1);
    assert(boot_state_prepare_boot() == BOOT_PREPARE_FAIL_CLOSED);
    reset_faults();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL && state.trial_count == 1U);
}

int main(void)
{
    test_codec();
    test_damaged_trial_recovery();
    test_pending_and_same_image();
    test_invalid_download_not_armed();
    test_trials_and_rollback();
    test_trial3_new_download();
    test_explicit_restore_and_errors();
    test_rollback_failure();
    test_note_download_io_and_header_failures();
    test_store_retry_fallback_and_failures();
    test_store_generation_wrap_and_api_guards();
    test_corrupt_newest_slot_falls_back();
    test_direct_flash_variant_1a();
    puts("boot_state passed");
    return 0;
}
