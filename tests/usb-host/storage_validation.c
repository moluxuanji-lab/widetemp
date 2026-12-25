#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <quicklz.h>

#include "boot_image_check.h"
#include "boot_ota_policy.h"
#include "boot_state_host.h"
#include "boot_rtconfig_host.h"
#include "boot_macros.inc"

#define CHECK(expr)                                                                 \
    do                                                                              \
    {                                                                               \
        if (!(expr))                                                                \
        {                                                                           \
            fprintf(stderr, "CHECK failed at %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            abort();                                                                \
        }                                                                           \
    } while (0)

typedef int rt_err_t, rt_bool_t, ml_bool;
typedef void *rt_device_t;
enum { RT_FALSE = 0, RT_TRUE = 1, RT_ERROR = 1, RT_EOK = 0 };
#define RT_NULL NULL
#define rt_kprintf(...) ((void)printf(__VA_ARGS__))
#define LOAD_LED 1

static struct dfs_filesystem { rt_device_t dev_id; } mount, *lookup;
#define rt_device_find(name) ((rt_device_t)NULL)
#define dfs_filesystem_lookup(path) lookup

static uint8_t download_mem[1024U * 1024U];
static uint8_t app_mem[384U * 1024U];
static struct fal_partition dl_part = { DOWNLOAD_PART, sizeof(download_mem) };
static struct fal_partition app_part = { APP_PART, sizeof(app_mem) };
static char file_buf[FILE_BUFF_SIZE];
static int erases, writes, led, closed;

static uint8_t image_buf[20000];
static size_t image_len, file_pos;
static bool file_open;

static FILE *mock_fopen(const char *path, const char *mode)
{
    (void)path;
    (void)mode;
    CHECK(!file_open);
    file_open = true;
    file_pos = 0U;
    return (FILE *)&file_pos;
}

static int mock_fclose(FILE *stream)
{
    CHECK(stream == (FILE *)&file_pos && file_open);
    file_open = false;
    ++closed;
    return 0;
}

static int mock_fseek(FILE *stream, long offset, int origin)
{
    (void)stream;
    if (origin == SEEK_END && offset == 0)
    {
        file_pos = image_len;
        return 0;
    }
    if (origin == SEEK_SET && offset >= 0 && (size_t)offset <= image_len)
    {
        file_pos = (size_t)offset;
        return 0;
    }
    return -1;
}

static long mock_ftell(FILE *stream)
{
    (void)stream;
    return (long)file_pos;
}

static size_t mock_fread(void *buf, size_t size, size_t count, FILE *stream)
{
    size_t available;
    size_t copied;

    (void)stream;
    CHECK(size == 1U && file_open);
    available = image_len > file_pos ? image_len - file_pos : 0U;
    copied = count < available ? count : available;
    if (copied > 0U)
    {
        memcpy(buf, image_buf + file_pos, copied);
        file_pos += copied;
    }
    return copied;
}

#define fopen mock_fopen
#define fclose mock_fclose
#define fseek mock_fseek
#define ftell mock_ftell
#define fread mock_fread

const struct fal_partition *fal_partition_find(const char *name)
{
    if (strcmp(name, DOWNLOAD_PART) == 0)
        return &dl_part;
    if (strcmp(name, APP_PART) == 0)
        return &app_part;
    return NULL;
}

int fal_partition_read(const struct fal_partition *part, uint32_t addr,
                       uint8_t *buf, size_t size)
{
    const uint8_t *mem = part == &dl_part ? download_mem : app_mem;
    if ((part != &dl_part && part != &app_part) ||
        addr > part->len || size > part->len - addr)
        return -1;
    memcpy(buf, mem + addr, size);
    return (int)size;
}

int fal_partition_write(const struct fal_partition *part, uint32_t addr,
                        const uint8_t *buf, size_t size)
{
    uint8_t *mem = part == &dl_part ? download_mem : app_mem;
    CHECK(part == &dl_part && addr <= part->len && size <= part->len - addr);
    memcpy(mem + addr, buf, size);
    ++writes;
    return (int)size;
}

int fal_partition_erase(const struct fal_partition *part, uint32_t addr, size_t size)
{
    uint8_t *mem = part == &dl_part ? download_mem : app_mem;
    CHECK(part == &dl_part && addr == 0U && size <= part->len);
    memset(mem + addr, 0xFF, size);
    ++erases;
    return (int)size;
}

#define dev_led_open(id) (++led)
#define dev_led_close(id) (--led)

#include "storage.inc"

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

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

#define RAW_IMAGE_SIZE 9000U
#define COMP_BUF_SIZE (4096U + 512U)
static uint8_t raw_buf[RAW_IMAGE_SIZE];
static uint8_t comp_buf[COMP_BUF_SIZE];
static uint8_t existing_image[sizeof(image_buf)];
static size_t existing_len;

static void build_valid_rbl(uint32_t seed)
{
    static qlz_state_compress state;
    size_t pos = 0U;
    size_t offset = 0U;
    uint32_t pkg_crc;
    uint32_t raw_crc;

    for (size_t i = 0U; i < RAW_IMAGE_SIZE; ++i)
        raw_buf[i] = (uint8_t)((seed * 17U + i * 3U + (i >> 5)) & 0x7FU);

    memset(&state, 0, sizeof(state));
    while (offset < RAW_IMAGE_SIZE)
    {
        size_t block = RAW_IMAGE_SIZE - offset;
        size_t compressed;
        if (block > 4096U)
            block = 4096U;
        compressed = qlz_compress(raw_buf + offset, (char *)comp_buf, block, &state);
        CHECK(compressed > 0U && compressed <= COMP_BUF_SIZE);
        image_buf[BOOT_RBL_HEADER_SIZE + pos + 0U] = (uint8_t)(compressed >> 24);
        image_buf[BOOT_RBL_HEADER_SIZE + pos + 1U] = (uint8_t)(compressed >> 16);
        image_buf[BOOT_RBL_HEADER_SIZE + pos + 2U] = (uint8_t)(compressed >> 8);
        image_buf[BOOT_RBL_HEADER_SIZE + pos + 3U] = (uint8_t)compressed;
        memcpy(image_buf + BOOT_RBL_HEADER_SIZE + pos + 4U, comp_buf, compressed);
        pos += 4U + compressed;
        offset += block;
    }
    image_len = BOOT_RBL_HEADER_SIZE + pos;
    pkg_crc = boot_ota_crc32(image_buf + BOOT_RBL_HEADER_SIZE, pos);
    raw_crc = boot_ota_crc32(raw_buf, RAW_IMAGE_SIZE);

    memset(image_buf, 0, BOOT_RBL_HEADER_SIZE);
    memcpy(image_buf, "RBL", 4);
    write_le16(image_buf + 4, BOOT_RBL_ALGO_QUICKLZ);
    write_le16(image_buf + 6, BOOT_RBL_ALGO2_CRC);
    write_le32(image_buf + 8, 1700000000U);
    memcpy(image_buf + 12, "app", 4);
    memcpy(image_buf + 28, "v1.0.0", 7);
    if (EXPECTED_PROD_CODE != NULL)
        memcpy(image_buf + 52, EXPECTED_PROD_CODE, strlen(EXPECTED_PROD_CODE));
    write_le32(image_buf + 76, pkg_crc);
    write_le32(image_buf + 80, raw_crc);
    write_le32(image_buf + 84, RAW_IMAGE_SIZE);
    write_le32(image_buf + 88, (uint32_t)pos);
    write_le32(image_buf + 92, boot_ota_crc32(image_buf, 92U));
}

static void rehash_header(void)
{
    write_le32(image_buf + 92, boot_ota_crc32(image_buf, 92U));
}

static void reset_counters(void)
{
    erases = writes = led = closed = 0;
    file_pos = 0U;
}

static void reset_case(void)
{
    reset_counters();
    memset(download_mem, 0x5A, sizeof(download_mem));
}

static void prepare_existing_trial_image(void)
{
    memset(download_mem, 0xFF, sizeof(download_mem));
    build_valid_rbl(20U);
    existing_len = image_len;
    memcpy(existing_image, image_buf, existing_len);
    memcpy(download_mem, existing_image, existing_len);
}

static bool existing_trial_image_preserved(void)
{
    boot_image_info_t info;
    boot_image_status_t status;

    CHECK(memcmp(download_mem, existing_image, existing_len) == 0);
    status = boot_image_validate_partition(&dl_part, app_part.len,
                                           EXPECTED_PROD_CODE, &info);
    return status == BOOT_IMAGE_OK && info.total_size == existing_len;
}

int main(void)
{
    mount.dev_id = NULL;
    lookup = NULL;
    CHECK(!check_is_mounted("/usb"));

    build_valid_rbl(7U);
    reset_case();
    CHECK(fw_load("valid.rbl") == RT_EOK);
    CHECK(erases == 1 && writes > 0 && led == 0 && closed == 1);
    CHECK(memcmp(download_mem, image_buf, image_len) == 0);

    prepare_existing_trial_image();
    build_valid_rbl(8U);
    write_le32(image_buf + 80, boot_ota_crc32(raw_buf, RAW_IMAGE_SIZE) ^ 1U);
    rehash_header();
    reset_counters();
    CHECK(fw_load("bad-raw-crc.rbl") == RT_ERROR);
    CHECK(erases == 0 && writes == 0 && led == 0 && closed == 1);
    CHECK(existing_trial_image_preserved());

    prepare_existing_trial_image();
    build_valid_rbl(9U);
    image_buf[BOOT_RBL_HEADER_SIZE + 5U] ^= 0xFFU;
    write_le32(image_buf + 76,
               boot_ota_crc32(image_buf + BOOT_RBL_HEADER_SIZE,
                              (size_t)read_le32(image_buf + 88)));
    rehash_header();
    reset_counters();
    CHECK(fw_load("bad-quicklz.rbl") == RT_ERROR);
    CHECK(erases == 0 && writes == 0 && led == 0 && closed == 1);
    CHECK(existing_trial_image_preserved());

    puts("storage validation passed");
    return 0;
}
