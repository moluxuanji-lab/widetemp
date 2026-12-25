#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "boot_image_check.h"
#include "boot_ota_policy.h"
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
#define LOG_E(...) ((void)0)
#define LOG_I(...) ((void)0)
#define LOG_W(...) ((void)0)
#define rt_kprintf(...) ((void)printf(__VA_ARGS__))
#define LOAD_LED 1

static struct dfs_filesystem { rt_device_t dev_id; } mount, *lookup;
static rt_device_t usb_device;
#define rt_device_find(name) usb_device
#define dfs_filesystem_lookup(path) lookup

static struct fal_partition { const char *name; size_t len; } dl_part = { "download", 16384 };
static struct fal_partition app_part = { "app", 384U * 1024U };
static char file_buf[FILE_BUFF_SIZE];

static uint8_t image_buf[20000];
static size_t image_len;
static size_t file_pos;
static int reads, erases, writes, led, closed;
static size_t written;
static size_t erase_sizes[4];
static int erase_count_log;
static enum
{
    OK,
    SHORT_VERIFY,
    SHORT_PASS2_FIRST,
    SHORT_PASS2_SECOND,
    ERASE_ERROR,
    WRITE_ERROR,
    CLEANUP_ERASE_FAIL_ONCE,
    CLEANUP_ERASE_FAIL_TWICE
} fault;

#define dev_led_open(id) (++led)
#define dev_led_close(id) (--led)
#define fopen(path, mode) stdin
#define fclose(stream) (++closed)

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

static size_t read_block(void *buf, size_t unit, size_t count, FILE *stream)
{
    size_t avail;
    size_t to_copy;

    (void)stream;
    CHECK(unit == 1U && count <= FILE_BUFF_SIZE && led == 1);
    ++reads;

    avail = image_len > file_pos ? image_len - file_pos : 0U;
    to_copy = count < avail ? count : avail;

    if ((fault == SHORT_VERIFY && reads == 2) ||
        (fault == SHORT_PASS2_FIRST && erases == 0 && file_pos == 0U && reads > 1) ||
        (fault == SHORT_PASS2_SECOND && erases == 1 && file_pos > 0U))
    {
        if (to_copy > 0U)
        {
            --to_copy;
        }
    }

    if (to_copy > 0U)
    {
        memcpy(buf, image_buf + file_pos, to_copy);
        file_pos += to_copy;
    }
    return to_copy;
}

#define fseek mock_fseek
#define ftell mock_ftell
#define fread read_block

static const struct fal_partition *mock_fal_partition_find(const char *name)
{
    if (strcmp(name, "download") == 0) return &dl_part;
    if (strcmp(name, "app") == 0) return &app_part;
    return NULL;
}
#define fal_partition_find mock_fal_partition_find

static int fal_partition_erase(const struct fal_partition *p, size_t offset, size_t size)
{
    CHECK(p == &dl_part && offset == 0U);
    if (erase_count_log < 4)
    {
        erase_sizes[erase_count_log++] = size;
    }
    ++erases;
    if (fault == ERASE_ERROR)
    {
        return -1;
    }
    if (fault == CLEANUP_ERASE_FAIL_ONCE && erases == 2)
    {
        return -1;
    }
    if (fault == CLEANUP_ERASE_FAIL_TWICE && erases >= 2)
    {
        return -1;
    }
    return (int)size;
}

static int fal_partition_write(const struct fal_partition *p, size_t offset, uint8_t *data, size_t n)
{
    CHECK(p == &dl_part && erases == 1 && offset == written && n > 0U && n <= FILE_BUFF_SIZE);
    CHECK(offset + n <= image_len);
    CHECK(memcmp(data, image_buf + offset, n) == 0);
    ++writes;
    if (fault == WRITE_ERROR || fault == CLEANUP_ERASE_FAIL_ONCE || fault == CLEANUP_ERASE_FAIL_TWICE)
    {
        return (int)n - 1;
    }
    written += n;
    return (int)n;
}

static boot_image_status_t validation_status;
static int validation_calls;

boot_image_status_t boot_image_validate_reader(size_t image_size,
                                                size_t image_capacity,
                                                size_t app_part_len,
                                                const char *expected_prod_code,
                                                boot_image_read_fn read,
                                                void *context,
                                                boot_image_info_t *out)
{
    (void)image_size;
    (void)image_capacity;
    (void)app_part_len;
    (void)expected_prod_code;
    (void)read;
    (void)context;
    (void)out;
    ++validation_calls;
    return validation_status;
}

#include "storage.inc"

static void write_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void write_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void build_rbl_image(size_t pkg_size,
                            const char *magic,
                            uint16_t algo,
                            uint16_t algo2,
                            const char *part_name,
                            const char *prod_code,
                            uint32_t raw_size,
                            bool bad_hdr_crc,
                            bool bad_pkg_crc)
{
    size_t i;
    uint32_t pkg_crc;
    uint32_t hdr_crc;

    image_len = BOOT_RBL_HEADER_SIZE + pkg_size;
    CHECK(image_len <= sizeof(image_buf));
    memset(image_buf, 0, image_len);

    for (i = 0; i < pkg_size; ++i)
    {
        image_buf[BOOT_RBL_HEADER_SIZE + i] = (uint8_t)((i * 37U + 13U) & 0xFFU);
    }
    pkg_crc = boot_ota_crc32(image_buf + BOOT_RBL_HEADER_SIZE, pkg_size);
    if (bad_pkg_crc)
    {
        pkg_crc ^= 1U;
    }

    memcpy(&image_buf[0], magic, 4);
    write_le16(&image_buf[4], algo);
    write_le16(&image_buf[6], algo2);
    write_le32(&image_buf[8], 1700000000U);
    strncpy((char *)&image_buf[12], part_name, 15);
    strncpy((char *)&image_buf[28], "v1.0.0", 23);
    strncpy((char *)&image_buf[52], prod_code, 23);
    write_le32(&image_buf[76], pkg_crc);
    write_le32(&image_buf[80], 0x12345678U);
    write_le32(&image_buf[84], raw_size);
    write_le32(&image_buf[88], (uint32_t)pkg_size);
    hdr_crc = boot_ota_crc32(image_buf, BOOT_RBL_CRC_OFFSET);
    if (bad_hdr_crc)
    {
        hdr_crc ^= 1U;
    }
    write_le32(&image_buf[92], hdr_crc);
}

static void reset_state(int failure)
{
    fault = failure;
    file_pos = 0;
    reads = erases = writes = closed = erase_count_log = 0;
    written = 0;
    validation_status = BOOT_IMAGE_OK;
    validation_calls = 0;
    memset(erase_sizes, 0, sizeof(erase_sizes));
}

static size_t expected_erase(size_t file_size)
{
    return (((file_size + 7U) / 8U) * 8U) + 4U;
}

int main(void)
{
    CHECK(!check_is_mounted("/usb"));
    usb_device = &dl_part;
    CHECK(!check_is_mounted("/usb"));
    lookup = &mount;
    mount.dev_id = &mount;
    CHECK(!check_is_mounted("/usb"));
    mount.dev_id = usb_device;
    CHECK(check_is_mounted("/usb"));

    /* Valid aligned image (96 + 4000 = 4096) -> erase 4096 + 4 = 4100 */
    dl_part.len = 16384U;
    build_rbl_image(4000U, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                    "app", EXPECTED_PROD_CODE, 4096U, false, false);
    reset_state(OK);
    CHECK(fw_load("fw.rbl") == RT_EOK);
    CHECK(led == 0 && closed == 1 && erases == 1 && writes == 1);
    CHECK(erase_sizes[0] == expected_erase(4096U));
    CHECK(erase_sizes[0] == 4100U);
    CHECK(written == 4096U);

    /* Valid unaligned image (96 + 4097 = 4193) -> erase align8(4193) + 4 = 4204 */
    build_rbl_image(4097U, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                    "app", EXPECTED_PROD_CODE, 8192U, false, false);
    reset_state(OK);
    CHECK(fw_load("fw.rbl") == RT_EOK);
    CHECK(led == 0 && closed == 1 && erases == 1 && writes == 2);
    CHECK(erase_sizes[0] == 4204U);
    CHECK(written == 4193U);

    /* Image fits raw dl_part.len (4096 <= 4096) but release sign needs 4100 -> 0 erases */
    dl_part.len = 4096U;
    build_rbl_image(4000U, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                    "app", EXPECTED_PROD_CODE, 4096U, false, false);
    reset_state(OK);
    CHECK(fw_load("fw.rbl") == RT_ERROR);
    CHECK(led == 0 && closed == 1 && erases == 0 && writes == 0);
    dl_part.len = 16384U;

    /* Invalid magic / header CRC / part_name / prod_code / raw_size / pkg_crc -> 0 erases */
    build_rbl_image(128U, "BAD", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                    "app", EXPECTED_PROD_CODE, 256U, false, false);
    reset_state(OK);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 0 && writes == 0 && led == 0 && closed == 1);

    build_rbl_image(128U, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                    "app", EXPECTED_PROD_CODE, 256U, true, false);
    reset_state(OK);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 0 && writes == 0 && led == 0 && closed == 1);

    build_rbl_image(128U, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                    "bl", EXPECTED_PROD_CODE, 256U, false, false);
    reset_state(OK);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 0 && writes == 0 && led == 0 && closed == 1);

    build_rbl_image(128U, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                    "app", "WRONG_PRODUCT", 256U, false, false);
    reset_state(OK);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 0 && writes == 0 && led == 0 && closed == 1);

    build_rbl_image(128U, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                    "app", EXPECTED_PROD_CODE, (uint32_t)(app_part.len - BOOT_RBL_HEADER_SIZE + 1U), false, false);
    reset_state(OK);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 0 && writes == 0 && led == 0 && closed == 1);

    build_rbl_image(128U, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                    "app", EXPECTED_PROD_CODE, 256U, false, true);
    reset_state(OK);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 0 && writes == 0 && led == 0 && closed == 1);

    /* Full payload failures are rejected before the current download is erased. */
    {
        static const boot_image_status_t invalid_statuses[] = {
            BOOT_IMAGE_ERR_DECOMPRESS,
            BOOT_IMAGE_ERR_RAW_SIZE,
            BOOT_IMAGE_ERR_RAW_CRC
        };
        for (size_t i = 0U; i < sizeof(invalid_statuses) / sizeof(invalid_statuses[0]); ++i)
        {
            build_rbl_image(128U, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                            "app", EXPECTED_PROD_CODE, 256U, false, false);
            reset_state(OK);
            validation_status = invalid_statuses[i];
            CHECK(fw_load("fw.rbl") == RT_ERROR);
            CHECK(validation_calls == 1 && erases == 0 && writes == 0 &&
                  led == 0 && closed == 1);
        }
    }

    /* Short read during Pass 1 verify -> 0 erases */
    build_rbl_image(4097U, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                    "app", EXPECTED_PROD_CODE, 8192U, false, false);
    reset_state(SHORT_VERIFY);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 0 && writes == 0 && led == 0 && closed == 1);

    /* Short read on Pass 2 block 1 (before erase) -> 0 erases */
    reset_state(SHORT_PASS2_FIRST);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 0 && writes == 0 && led == 0 && closed == 1);

    /* Short read on Pass 2 block 2 (after erase) -> cleanup erases sector 0 */
    reset_state(SHORT_PASS2_SECOND);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 2 && writes == 1 && led == 0 && closed == 1);
    CHECK(erase_sizes[1] == BOOT_NOR_ERASE_SECTOR_SIZE);

    /* Erase error -> 0 writes, no second cleanup erase */
    reset_state(ERASE_ERROR);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 1 && writes == 0 && led == 0 && closed == 1);

    /* Write error -> cleanup erases sector 0 */
    reset_state(WRITE_ERROR);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 2 && writes == 1 && led == 0 && closed == 1);
    CHECK(erase_sizes[1] == BOOT_NOR_ERASE_SECTOR_SIZE);

    /* Cleanup erase fails once -> retries once and succeeds (3 total erases) */
    reset_state(CLEANUP_ERASE_FAIL_ONCE);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 3 && writes == 1 && led == 0 && closed == 1);
    CHECK(erase_sizes[1] == BOOT_NOR_ERASE_SECTOR_SIZE && erase_sizes[2] == BOOT_NOR_ERASE_SECTOR_SIZE);

    /* Cleanup erase fails twice -> retries once, logs failure, returns RT_ERROR cleanly */
    reset_state(CLEANUP_ERASE_FAIL_TWICE);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 3 && writes == 1 && led == 0 && closed == 1);

    /* Realistic partition sizes (dl=1 MiB, app=384 KiB) catch app/dl argument swap */
    dl_part.len = 1024U * 1024U;
    build_rbl_image(128U, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                    "app", EXPECTED_PROD_CODE, (uint32_t)(app_part.len - BOOT_RBL_HEADER_SIZE + 1U), false, false);
    reset_state(OK);
    CHECK(fw_load("fw.rbl") == RT_ERROR && erases == 0 && writes == 0 && led == 0 && closed == 1);

    return 0;
}
