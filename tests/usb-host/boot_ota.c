#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "boot_ota_policy.h"

#define CHECK(expr)                                                                 \
    do                                                                              \
    {                                                                               \
        if (!(expr))                                                                \
        {                                                                           \
            fprintf(stderr, "CHECK failed at %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            abort();                                                                \
        }                                                                           \
    } while (0)

typedef int rt_err_t, rt_bool_t;
typedef void *rt_device_t;
enum { RT_FALSE = 0, RT_TRUE = 1, RT_ERROR = 1, RT_EOK = 0 };
#define RT_NULL NULL
#define LOG_E(...) ((void)0)
#define LOG_I(...) ((void)0)
#define LOG_W(...) ((void)0)
#define RT_USING_SFUD
#define FAL_USING_NOR_FLASH_DEV_NAME "W25Q01"
#define DOWNLOAD_PART "download"
#define APP_PART "app"
#define UDISK_MOUNTPOINT "/"

struct dfs_filesystem { rt_device_t dev_id; };
struct sfud_flash { int init_ok; };
typedef struct sfud_flash *sfud_flash_t;
struct fal_partition { const char *name; size_t len; };

static int dev_ud0_0_tag, dev_udisk0_tag, dev_other_tag;
static rt_device_t found_ud0_0, found_udisk0;
static struct dfs_filesystem mock_fs, *mock_lookup;
static struct sfud_flash mock_sfud;
static sfud_flash_t mock_sfud_ptr;
static struct fal_partition mock_dl = { "download", 1024U * 1024U };
static struct fal_partition mock_app = { "app", 384U * 1024U };
static int mock_fal_read_ret;
static int jump_calls, mount_waits, scan_calls, load_calls, done_calls, audit_calls;

static rt_device_t rt_device_find(const char *name)
{
    if (strcmp(name, "ud0-0") == 0) return found_ud0_0;
    if (strcmp(name, "udisk0") == 0) return found_udisk0;
    return NULL;
}

static struct dfs_filesystem *dfs_filesystem_lookup(const char *path)
{
    (void)path;
    return mock_lookup;
}

static sfud_flash_t rt_sfud_flash_find_by_dev_name(const char *name)
{
    (void)name;
    return mock_sfud_ptr;
}

static const struct fal_partition *fal_partition_find(const char *name)
{
    if (strcmp(name, "download") == 0) return &mock_dl;
    if (strcmp(name, "app") == 0) return &mock_app;
    return NULL;
}

static int fal_partition_read(const struct fal_partition *part, uint32_t addr, uint8_t *buf, size_t size)
{
    (void)part;
    (void)addr;
    if (mock_fal_read_ret >= 0 && buf != NULL)
    {
        memset(buf, 0xFF, size);
    }
    return mock_fal_read_ret;
}

static void qbt_jump_to_app(void)
{
    ++jump_calls;
}

static rt_err_t wait_for_udisk_mount(void)
{
    ++mount_waits;
    return RT_ERROR;
}

static const char *fw_scan_dir(void)
{
    return "/app";
}

static rt_err_t find_rbl_file(const char *dir_path, char *out_path, size_t out_size)
{
    (void)dir_path;
    (void)out_path;
    (void)out_size;
    ++scan_calls;
    return RT_ERROR;
}

static rt_err_t fw_load(const char *fw_path)
{
    (void)fw_path;
    ++load_calls;
    return RT_EOK;
}

static void mark_rbl_file_done(const char *fw_path, char *done_path, size_t done_size)
{
    (void)fw_path;
    (void)done_path;
    (void)done_size;
    ++done_calls;
}

static void audit_download_partition(void)
{
    ++audit_calls;
}

#include "boot_ota.inc"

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

static void make_header(uint8_t hdr[BOOT_RBL_HEADER_SIZE],
                        const char *magic,
                        uint16_t algo,
                        uint16_t algo2,
                        const char *part_name,
                        const char *prod_code,
                        uint32_t raw_size,
                        uint32_t pkg_size)
{
    memset(hdr, 0, BOOT_RBL_HEADER_SIZE);
    memcpy(&hdr[0], magic, 4);
    write_le16(&hdr[4], algo);
    write_le16(&hdr[6], algo2);
    write_le32(&hdr[8], 1700000000U);
    strncpy((char *)&hdr[12], part_name, 15);
    strncpy((char *)&hdr[28], "v1.0.0", 23);
    strncpy((char *)&hdr[52], prod_code, 23);
    write_le32(&hdr[76], 0xAABBCCDDU);
    write_le32(&hdr[80], 0x11223344U);
    write_le32(&hdr[84], raw_size);
    write_le32(&hdr[88], pkg_size);
    write_le32(&hdr[92], boot_ota_crc32(hdr, BOOT_RBL_CRC_OFFSET));
}

static void test_erase_length(void)
{
    size_t out = 0U;
    size_t rem;

    CHECK(!boot_ota_rbl_erase_length(0U, 1024U, &out));
    CHECK(!boot_ota_rbl_erase_length(BOOT_RBL_HEADER_SIZE, 1024U, &out));
    CHECK(!boot_ota_rbl_erase_length(128U, 1024U, NULL));
    CHECK(!boot_ota_rbl_erase_length(SIZE_MAX - 2U, SIZE_MAX, &out));

    for (rem = 0U; rem < 8U; ++rem)
    {
        size_t sz = 104U + rem;
        size_t expected = (rem == 0U ? sz : sz + (8U - rem)) + 4U;
        CHECK(boot_ota_rbl_erase_length(sz, expected, &out));
        CHECK(out == expected);
        CHECK(!boot_ota_rbl_erase_length(sz, expected - 1U, &out));
    }
}

static void test_validate_and_audit(void)
{
    const size_t app_len = 384U * 1024U;
    const size_t max_raw = app_len - BOOT_RBL_HEADER_SIZE;
    const size_t dl_len = 1024U * 1024U;
    const char *prod = "00010000000020250428";
    const char *bad_parts[] = { "bl", "paras", "factory", "system", "filesystem" };
    uint8_t hdr[BOOT_RBL_HEADER_SIZE];
    boot_rbl_header_t parsed;
    boot_rbl_status_t reason;
    size_t erase_len = 0U;
    size_t i;

    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, "app", prod, (uint32_t)max_raw, 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, &parsed, &erase_len) == BOOT_RBL_OK);
    CHECK(erase_len == 204U);
    CHECK(parsed.raw_size == max_raw && parsed.pkg_size == 100U);
    CHECK(boot_ota_audit_download_header(hdr, app_len, dl_len, prod, &reason) == BOOT_DL_AUDIT_VALID_APP);

    /* Image length mismatch */
    CHECK(boot_ota_validate_rbl_header(hdr, 197U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_SIZE);

    /* raw_size = max_raw + 1 rejected by both validate and audit */
    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, "app", prod, (uint32_t)(max_raw + 1U), 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_RAW_SIZE);
    CHECK(boot_ota_audit_download_header(hdr, app_len, dl_len, prod, &reason) == BOOT_DL_AUDIT_REJECT_ERASE);
    CHECK(reason == BOOT_RBL_ERR_RAW_SIZE);

    /* raw_size = 0 rejected */
    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, "app", prod, 0U, 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_RAW_SIZE);

    /* Non-app target partitions rejected by both validate and audit */
    for (i = 0; i < sizeof(bad_parts) / sizeof(bad_parts[0]); ++i)
    {
        make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, bad_parts[i], prod, 1024U, 100U);
        CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_PART_NAME);
        CHECK(boot_ota_audit_download_header(hdr, app_len, dl_len, prod, &reason) == BOOT_DL_AUDIT_REJECT_ERASE);
        CHECK(reason == BOOT_RBL_ERR_PART_NAME);
    }

    /* Non-NUL-terminated part_name rejected */
    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, "app", prod, 1024U, 100U);
    memset(&hdr[12], 'a', 16);
    write_le32(&hdr[92], boot_ota_crc32(hdr, BOOT_RBL_CRC_OFFSET));
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_PART_NAME);

    /* Non-NUL-terminated prod_code rejected */
    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, "app", prod, 1024U, 100U);
    memset(&hdr[52], '0', 24);
    write_le32(&hdr[92], boot_ota_crc32(hdr, BOOT_RBL_CRC_OFFSET));
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_PROD_CODE);

    /* Unsupported algorithms */
    make_header(hdr, "RBL", 0x0202U, BOOT_RBL_ALGO2_CRC, "app", prod, 1024U, 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_ALGO);
    make_header(hdr, "RBL", 0x0100U, BOOT_RBL_ALGO2_CRC, "app", prod, 1024U, 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_ALGO);
    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, 0x0000U, "app", prod, 1024U, 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_ALGO);

    /* Corrupt header CRC */
    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, "app", prod, 1024U, 100U);
    hdr[20] ^= 0xFFU;
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_HDR_CRC);
    CHECK(boot_ota_audit_download_header(hdr, app_len, dl_len, prod, &reason) == BOOT_DL_AUDIT_REJECT_ERASE);
    CHECK(reason == BOOT_RBL_ERR_HDR_CRC);

    /* Erased flash or non-RBL bytes do not trigger erase */
    memset(hdr, 0xFF, sizeof(hdr));
    CHECK(boot_ota_audit_download_header(hdr, app_len, dl_len, prod, &reason) == BOOT_DL_AUDIT_EMPTY_OR_NO_RBL);
    CHECK(reason == BOOT_RBL_ERR_MAGIC);
    memset(hdr, 0x55, sizeof(hdr));
    CHECK(boot_ota_audit_download_header(hdr, app_len, dl_len, prod, &reason) == BOOT_DL_AUDIT_EMPTY_OR_NO_RBL);
}

static void test_filenames_and_done_path(void)
{
    char best[64];
    char done[32];

    CHECK(boot_ota_is_rbl_filename("a.rbl"));
    CHECK(boot_ota_is_rbl_filename("FW_01.RBL"));
    CHECK(!boot_ota_is_rbl_filename(NULL));
    CHECK(!boot_ota_is_rbl_filename(".rbl"));
    CHECK(!boot_ota_is_rbl_filename("."));
    CHECK(!boot_ota_is_rbl_filename(".."));
    CHECK(!boot_ota_is_rbl_filename("a/b.rbl"));
    CHECK(!boot_ota_is_rbl_filename("a\\b.rbl"));
    CHECK(!boot_ota_is_rbl_filename("fw.rbl.done"));

    best[0] = '\0';
    CHECK(boot_ota_is_better_rbl_candidate("z.rbl", best));
    strcpy(best, "z.rbl");
    CHECK(boot_ota_is_better_rbl_candidate("a.rbl", best));
    strcpy(best, "a.rbl");
    CHECK(!boot_ota_is_better_rbl_candidate("b.rbl", best));
    CHECK(!boot_ota_is_better_rbl_candidate("0.bin", best));

    CHECK(boot_ota_format_done_path("/app/fw.rbl", done, sizeof(done)));
    CHECK(strcmp(done, "/app/fw.rbl.done") == 0);
    CHECK(!boot_ota_format_done_path("/app/fw.rbl", done, 16U));
    CHECK(!boot_ota_format_done_path("/app/fw.rbl", done, 1U));
    CHECK(!boot_ota_format_done_path("", done, sizeof(done)));
    CHECK(!boot_ota_format_done_path(NULL, done, sizeof(done)));
}

static void test_mount_and_nor_fallback(void)
{
    /* check_mount accepts both ud0-0 and udisk0 only when mounted at / */
    found_ud0_0 = NULL;
    found_udisk0 = NULL;
    mock_lookup = NULL;
    CHECK(check_mount() == RT_ERROR);

    found_ud0_0 = &dev_ud0_0_tag;
    CHECK(check_mount() == RT_ERROR);
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_other_tag;
    CHECK(check_mount() == RT_ERROR);
    mock_fs.dev_id = &dev_ud0_0_tag;
    CHECK(check_mount() == RT_EOK);

    /* Superfloppy udisk0 fallback */
    found_ud0_0 = NULL;
    found_udisk0 = &dev_udisk0_tag;
    mock_fs.dev_id = &dev_udisk0_tag;
    CHECK(check_mount() == RT_EOK);

    /* NOR unavailable: fast jump to app, no USB wait, no audit */
    jump_calls = mount_waits = scan_calls = load_calls = done_calls = audit_calls = 0;
    mock_sfud_ptr = NULL;
    mock_fal_read_ret = 4;
    CHECK(fw_from_udisk() == 0);
    CHECK(jump_calls == 1 && mount_waits == 0 && audit_calls == 0);

    /* SFUD present but init_ok == 0: fast jump to app */
    jump_calls = mount_waits = scan_calls = load_calls = done_calls = audit_calls = 0;
    mock_sfud.init_ok = 0;
    mock_sfud_ptr = &mock_sfud;
    CHECK(fw_from_udisk() == 0);
    CHECK(jump_calls == 1 && mount_waits == 0 && audit_calls == 0);

    /* SFUD init_ok == 1 but read probe fails: fast jump to app */
    jump_calls = mount_waits = scan_calls = load_calls = done_calls = audit_calls = 0;
    mock_sfud.init_ok = 1;
    mock_fal_read_ret = -1;
    CHECK(fw_from_udisk() == 0);
    CHECK(jump_calls == 1 && mount_waits == 0 && audit_calls == 0);

    /* NOR ready: waits for USB and runs download partition audit */
    jump_calls = mount_waits = scan_calls = load_calls = done_calls = audit_calls = 0;
    mock_sfud.init_ok = 1;
    mock_fal_read_ret = 4;
    CHECK(fw_from_udisk() == 0);
    CHECK(jump_calls == 0 && mount_waits == 1 && audit_calls == 1);
}

int main(void)
{
    test_erase_length();
    test_validate_and_audit();
    test_filenames_and_done_path();
    test_mount_and_nor_fallback();
    return 0;
}
