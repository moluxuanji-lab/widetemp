#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "boot_ota_policy.h"
#include "boot_state.h"
#include "boot_state_host.h"

#define SYSTEM_SIZE   (1024U * 1024U)
#define DOWNLOAD_SIZE (1024U * 1024U)
#define FACTORY_SIZE  (1024U * 1024U)
#define APP_SIZE      (384U * 1024U)

static uint8_t system_mem[SYSTEM_SIZE];
static uint8_t download_mem[DOWNLOAD_SIZE];
static uint8_t factory_mem[FACTORY_SIZE];
static uint8_t app_mem[APP_SIZE];

static const struct fal_partition system_part = { "system", SYSTEM_SIZE };
static const struct fal_partition download_part = { "download", DOWNLOAD_SIZE };
static const struct fal_partition factory_part = { "factory", FACTORY_SIZE };
static const struct fal_partition app_part = { "app", APP_SIZE };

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
    memcpy(buf, mem + addr, size);
    return (int)size;
}

int fal_partition_write(const struct fal_partition *part, uint32_t addr,
                        const uint8_t *buf, size_t size)
{
    uint8_t *mem = (uint8_t *)mem_for(part);
    assert(mem != NULL && addr <= part->len && size <= part->len - addr && buf != NULL);
    memcpy(mem + addr, buf, size);
    return (int)size;
}

int fal_partition_erase(const struct fal_partition *part, uint32_t addr, size_t size)
{
    uint8_t *mem = (uint8_t *)mem_for(part);
    assert(mem != NULL && addr <= part->len && size <= part->len - addr);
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

static size_t build_rbl(uint8_t *dst, uint32_t payload_seed, uint32_t timestamp,
                        bool corrupt_payload)
{
    const uint32_t pkg_size = 4096U;
    const size_t total = BOOT_RBL_HEADER_SIZE + pkg_size;
    memset(dst, 0, total);
    memcpy(dst, "RBL", 4);
    write_le16(dst + 4, BOOT_RBL_ALGO_QUICKLZ);
    write_le16(dst + 6, BOOT_RBL_ALGO2_CRC);
    write_le32(dst + 8, timestamp);
    memcpy(dst + 12, "app", 4);
    memcpy(dst + 28, "v1.2.3", 7);
#ifdef QBOOT_PRODUCT_CODE
    memcpy(dst + 52, QBOOT_PRODUCT_CODE, strlen(QBOOT_PRODUCT_CODE));
#endif
    for (uint32_t i = 0; i < pkg_size; ++i)
        dst[BOOT_RBL_HEADER_SIZE + i] = (uint8_t)((i * 31U + payload_seed) & 0xFFU);
    const uint32_t crc = boot_ota_crc32(dst + BOOT_RBL_HEADER_SIZE, pkg_size) ^
                         (corrupt_payload ? 1U : 0U);
    write_le32(dst + 76, crc);
    write_le32(dst + 80, 0x11223344U);
    write_le32(dst + 84, 65536U); /* raw_size within app partition */
    write_le32(dst + 88, pkg_size);
    write_le32(dst + 92, boot_ota_crc32(dst, 92U));
    return total;
}

static void setup_factory(uint32_t timestamp, bool corrupt)
{
    memset(factory_mem, 0xFF, sizeof(factory_mem));
    build_rbl(factory_mem, 7U, timestamp, corrupt);
}

static size_t put_pending_download(uint32_t timestamp, uint32_t seed)
{
    size_t total;
    memset(download_mem, 0xFF, sizeof(download_mem));
    total = build_rbl(download_mem, seed, timestamp, false);
    return total;
}

static void reset_all(void)
{
    memset(system_mem, 0xFF, sizeof(system_mem));
    memset(download_mem, 0xFF, sizeof(download_mem));
    memset(factory_mem, 0xFF, sizeof(factory_mem));
    memset(app_mem, 0xFF, sizeof(app_mem));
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
    reset_all();
    put_pending_download(100U, 3U);
    assert(!boot_state_load(&state));
    assert(!boot_state_prepare_boot());
    boot_state_note_download();
    assert(boot_state_load(&state));
    assert(state.mode == BOOT_STATE_TRIAL && state.trial_count == 1U &&
           state.image_timestamp == 100U);
    uint32_t generation = state.generation;
    boot_state_note_download();
    assert(boot_state_load(&state) && state.generation == generation &&
           state.trial_count == 1U);

    /* A released image must not reset a confirmed state. */
    boot_state_mark_confirmed(&state);
    assert(boot_state_store(&state));
    memset(download_mem + (((BOOT_RBL_HEADER_SIZE + 4096U + 7U) / 8U) * 8U), 0, 4);
    {
        uint32_t word = BOOT_RBL_RELEASE_SIGN_WORD;
        memcpy(download_mem + (((BOOT_RBL_HEADER_SIZE + 4096U + 7U) / 8U) * 8U), &word, 4);
    }
    boot_state_note_download();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
}

static void test_trials_and_rollback(void)
{
    BootState state;
    reset_all();
    setup_factory(777U, false);
    put_pending_download(200U, 5U);
    boot_state_note_download();
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL && state.trial_count == 1U);

    /* Boot 2 and boot 3 increment the counter. */
    assert(!boot_state_prepare_boot());
    assert(boot_state_load(&state) && state.trial_count == 2U);
    assert(!boot_state_prepare_boot());
    assert(boot_state_load(&state) && state.trial_count == 3U);

    /* The next unconfirmed boot copies factory -> download and re-arms trial 1. */
    memset(download_mem, 0x5A, sizeof(download_mem));
    assert(boot_state_prepare_boot());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 1U && state.image_timestamp == 777U);
    assert(memcmp(download_mem, factory_mem, BOOT_RBL_HEADER_SIZE + 4096U) == 0);
    const size_t sign_pos = ((BOOT_RBL_HEADER_SIZE + 4096U + 7U) / 8U) * 8U;
    uint32_t sign = 0;
    memcpy(&sign, download_mem + sign_pos, sizeof(sign));
    assert(sign == 0xFFFFFFFFU);
}

static void test_explicit_restore_and_invalid_factory(void)
{
    BootState state;
    reset_all();
    setup_factory(900U, false);
    memset(download_mem, 0xA5, sizeof(download_mem));
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(boot_state_prepare_boot());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_TRIAL &&
           state.trial_count == 1U && state.image_timestamp == 900U);
    assert(memcmp(download_mem, factory_mem, BOOT_RBL_HEADER_SIZE + 4096U) == 0);

    /* Invalid factory image clears the request and leaves download intact. */
    reset_all();
    setup_factory(901U, true);
    memset(download_mem, 0x3C, sizeof(download_mem));
    boot_state_default(&state);
    boot_state_mark_restore(&state);
    assert(boot_state_store(&state));
    assert(!boot_state_prepare_boot());
    assert(boot_state_load(&state) && state.mode == BOOT_STATE_CONFIRMED);
    assert(download_mem[0] == 0x3C);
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
    test_codec();
    test_pending_and_same_image();
    test_trials_and_rollback();
    test_explicit_restore_and_invalid_factory();
    test_corrupt_newest_slot_falls_back();
    puts("boot_state passed");
    return 0;
}
