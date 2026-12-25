#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "boot_ota_policy.h"
#include "boot_state.h"
#include "boot_rtconfig_host.h"
#include "boot_macros.inc"

#define CHECK(expr)                                                                     \
    do                                                                                  \
    {                                                                                   \
        if (!(expr))                                                                    \
        {                                                                               \
            fprintf(stderr, "CHECK failed at %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            abort();                                                                    \
        }                                                                               \
    } while (0)

typedef int rt_err_t, rt_bool_t;
typedef uint32_t rt_uint32_t;
typedef void *rt_device_t;
enum { RT_FALSE = 0, RT_TRUE = 1, RT_ERROR = 1, RT_EOK = 0 };
#define RT_NULL NULL
#define LOG_E(...) ((void)0)
#define LOG_I(...) ((void)0)
#define LOG_W(...) ((void)0)
#define RT_USING_SFUD
#define FAL_USING_NOR_FLASH_DEV_NAME "W25Q01"
#ifndef UDISK_MOUNTPOINT
#define UDISK_MOUNTPOINT "/"
#endif

#ifndef DT_REG
#define DT_REG 8
#endif
#ifndef DT_DIR
#define DT_DIR 4
#endif

struct dfs_filesystem { rt_device_t dev_id; };
struct sfud_flash { int init_ok; };
typedef struct sfud_flash *sfud_flash_t;
struct fal_partition { const char *name; size_t len; };

struct mock_dirent {
    int d_type;
    char d_name[256];
};
typedef struct {
    int index;
    int count;
    const struct mock_dirent *entries;
} MOCK_DIR;

#define dirent mock_dirent
#define DIR MOCK_DIR

static int dev_ud0_0_tag, dev_udisk0_tag, dev_other_tag;
static rt_device_t found_ud0_0, found_udisk0;
static struct dfs_filesystem mock_fs, *mock_lookup;
static struct sfud_flash mock_sfud;
static sfud_flash_t mock_sfud_ptr;
static struct fal_partition mock_dl = { DOWNLOAD_PART, 1024U * 1024U };
static struct fal_partition mock_app = { APP_PART, 384U * 1024U };
static bool mock_dl_present = true;
static bool mock_app_present = true;

static int mock_fal_read_ret;
static uint8_t mock_dl_hdr[BOOT_RBL_HEADER_SIZE];
static int mock_fal_read_fail_count;
static int mock_fal_read_calls;
static int mock_fal_erase_fail_count;
static int mock_fal_erase_calls;
static size_t mock_fal_erase_last_offset;
static size_t mock_fal_erase_last_len;

static int mock_mount_succeed_after;
static int mock_mount_checks;
static int mock_delay_calls;
static rt_uint32_t mock_delay_total_ms;

static MOCK_DIR mock_dir;
static int mock_dir_open_ok;
static int mock_dir_count;
static struct mock_dirent mock_dir_entries[32];

static int jump_calls;
static int reset_calls;
static int load_calls;
static char loaded_paths[24][128];
static char load_succeed_name[128];

static int unlink_calls;
static int rename_calls;
static int mock_rename_ret;
static char last_unlinked[136];
static char last_rename_src[128];
static char last_rename_dst[136];
static char fs_ops_order[16];
static int fs_ops_len;

static const char *expected_scan_dir(void)
{
    return (strcmp(UDISK_MOUNTPOINT, "/") == 0) ? "/app" : UDISK_MOUNTPOINT "/app";
}

static char *rt_strncpy(char *dst, const char *src, size_t n)
{
    return strncpy(dst, src, n);
}

static int rt_snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return r;
}

static void rt_thread_mdelay(rt_uint32_t ms)
{
    ++mock_delay_calls;
    mock_delay_total_ms += ms;
}

static void rt_hw_cpu_reset(void)
{
    ++reset_calls;
}

static rt_device_t rt_device_find(const char *name)
{
    if (strcmp(name, "ud0-0") == 0) return found_ud0_0;
    if (strcmp(name, "udisk0") == 0) return found_udisk0;
    return NULL;
}

static struct dfs_filesystem *dfs_filesystem_lookup(const char *path)
{
    (void)path;
    ++mock_mount_checks;
    if (mock_mount_succeed_after >= 0 && mock_mount_checks <= mock_mount_succeed_after)
    {
        return NULL;
    }
    return mock_lookup;
}

static sfud_flash_t rt_sfud_flash_find_by_dev_name(const char *name)
{
    (void)name;
    return mock_sfud_ptr;
}

static const struct fal_partition *fal_partition_find(const char *name)
{
    if (strcmp(name, DOWNLOAD_PART) == 0) return mock_dl_present ? &mock_dl : NULL;
    if (strcmp(name, APP_PART) == 0) return mock_app_present ? &mock_app : NULL;
    return NULL;
}

static int fal_partition_read(const struct fal_partition *part, uint32_t addr, uint8_t *buf, size_t size)
{
    CHECK(part == &mock_dl && addr == 0U);
    ++mock_fal_read_calls;
    if (mock_fal_read_ret < 0)
    {
        return mock_fal_read_ret;
    }
    if (mock_fal_read_fail_count > 0 && size == BOOT_RBL_HEADER_SIZE)
    {
        --mock_fal_read_fail_count;
        return -1;
    }
    if (buf != NULL)
    {
        if (size == BOOT_RBL_HEADER_SIZE)
        {
            memcpy(buf, mock_dl_hdr, size);
        }
        else
        {
            memset(buf, 0xFF, size);
        }
    }
    return (int)size;
}

static int fal_partition_erase(const struct fal_partition *part, uint32_t addr, size_t size)
{
    CHECK(part == &mock_dl && addr == 0U);
    ++mock_fal_erase_calls;
    mock_fal_erase_last_offset = (size_t)addr;
    mock_fal_erase_last_len = size;
    if (mock_fal_erase_fail_count > 0)
    {
        --mock_fal_erase_fail_count;
        return -1;
    }
    return (int)size;
}

static MOCK_DIR *mock_opendir(const char *path)
{
    CHECK(strcmp(path, expected_scan_dir()) == 0);
    if (!mock_dir_open_ok)
    {
        return NULL;
    }
    mock_dir.index = 0;
    mock_dir.count = mock_dir_count;
    mock_dir.entries = mock_dir_entries;
    return &mock_dir;
}

static struct mock_dirent *mock_readdir(MOCK_DIR *dir)
{
    if (dir == NULL || dir->index >= dir->count)
    {
        return NULL;
    }
    return (struct mock_dirent *)&dir->entries[dir->index++];
}

static int mock_closedir(MOCK_DIR *dir)
{
    (void)dir;
    return 0;
}

static int mock_unlink(const char *path)
{
    ++unlink_calls;
    strncpy(last_unlinked, path, sizeof(last_unlinked) - 1U);
    last_unlinked[sizeof(last_unlinked) - 1U] = '\0';
    if (fs_ops_len < (int)sizeof(fs_ops_order) - 1)
    {
        fs_ops_order[fs_ops_len++] = 'U';
        fs_ops_order[fs_ops_len] = '\0';
    }
    return 0;
}

static int mock_rename(const char *src, const char *dst)
{
    ++rename_calls;
    strncpy(last_rename_src, src, sizeof(last_rename_src) - 1U);
    last_rename_src[sizeof(last_rename_src) - 1U] = '\0';
    strncpy(last_rename_dst, dst, sizeof(last_rename_dst) - 1U);
    last_rename_dst[sizeof(last_rename_dst) - 1U] = '\0';
    if (fs_ops_len < (int)sizeof(fs_ops_order) - 1)
    {
        fs_ops_order[fs_ops_len++] = 'R';
        fs_ops_order[fs_ops_len] = '\0';
    }
    return mock_rename_ret;
}

#define opendir mock_opendir
#define readdir mock_readdir
#define closedir mock_closedir
#define unlink mock_unlink
#define rename mock_rename

static void qbt_jump_to_app(void)
{
    ++jump_calls;
}

static rt_err_t fw_load(const char *fw_path)
{
    if (load_calls < 24)
    {
        strncpy(loaded_paths[load_calls], fw_path, sizeof(loaded_paths[0]) - 1U);
        loaded_paths[load_calls][sizeof(loaded_paths[0]) - 1U] = '\0';
    }
    ++load_calls;
    if (load_succeed_name[0] != '\0' && strcmp(fw_path, load_succeed_name) == 0)
    {
        return RT_EOK;
    }
    return RT_ERROR;
}

static int prepare_calls, note_calls;
static boot_prepare_result_t mock_prepare_result;
static bool mock_note_result;
static boot_prepare_result_t mock_prepare(void)
{
    ++prepare_calls;
    return mock_prepare_result;
}
static bool note_pending_download(void)
{
    ++note_calls;
    return mock_note_result;
}
bool boot_state_blocks_app(void) { return !prepare_calls || mock_prepare_result == BOOT_PREPARE_FAIL_CLOSED; }
#define boot_state_prepare_boot mock_prepare
#define boot_state_note_download note_pending_download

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

static void reset_env(void)
{
    found_ud0_0 = NULL;
    found_udisk0 = NULL;
    mock_lookup = NULL;
    mock_sfud.init_ok = 1;
    mock_sfud_ptr = &mock_sfud;
    mock_dl.len = 1024U * 1024U;
    mock_app.len = 384U * 1024U;
    mock_dl_present = true;
    mock_app_present = true;
    mock_fal_read_ret = 4;
    memset(mock_dl_hdr, 0xFF, sizeof(mock_dl_hdr));
    mock_fal_read_fail_count = 0;
    mock_fal_read_calls = 0;
    mock_fal_erase_fail_count = 0;
    mock_fal_erase_calls = 0;
    mock_fal_erase_last_offset = 0;
    mock_fal_erase_last_len = 0;
    mock_mount_succeed_after = -1;
    mock_mount_checks = 0;
    mock_delay_calls = 0;
    mock_delay_total_ms = 0;
    mock_dir_open_ok = 1;
    mock_dir_count = 0;
    jump_calls = 0;
    reset_calls = 0;
    load_calls = 0;
    memset(loaded_paths, 0, sizeof(loaded_paths));
    load_succeed_name[0] = '\0';
    unlink_calls = 0;
    rename_calls = 0;
    mock_rename_ret = 0;
    last_unlinked[0] = '\0';
    last_rename_src[0] = '\0';
    last_rename_dst[0] = '\0';
    fs_ops_order[0] = '\0';
    fs_ops_len = 0;
    prepare_calls = note_calls = 0;
    mock_prepare_result = BOOT_PREPARE_NORMAL;
    mock_note_result = true;
}

static void add_dir_entry(int d_type, const char *name)
{
    CHECK(mock_dir_count < (int)(sizeof(mock_dir_entries) / sizeof(mock_dir_entries[0])));
    mock_dir_entries[mock_dir_count].d_type = d_type;
    strncpy(mock_dir_entries[mock_dir_count].d_name, name, sizeof(mock_dir_entries[0].d_name) - 1U);
    mock_dir_entries[mock_dir_count].d_name[sizeof(mock_dir_entries[0].d_name) - 1U] = '\0';
    ++mock_dir_count;
}

static void test_crc32_golden_vector(void)
{
    static const uint8_t msg[] = "123456789";
    CHECK(boot_ota_crc32(msg, 9U) == 0xCBF43926U);
}

static void test_scan_dir_macro(void)
{
    CHECK(strcmp(fw_scan_dir(), expected_scan_dir()) == 0);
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
    const char *prod = EXPECTED_PROD_CODE;
    const char *bad_parts[] = { "bl", "paras", "factory", "system", "filesystem" };
    uint8_t hdr[BOOT_RBL_HEADER_SIZE];
    boot_rbl_header_t parsed;
    boot_rbl_status_t reason;
    size_t erase_len = 0U;
    size_t i;

    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, APP_PART, prod, (uint32_t)max_raw, 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, &parsed, &erase_len) == BOOT_RBL_OK);
    CHECK(erase_len == 204U);
    CHECK(parsed.raw_size == max_raw && parsed.pkg_size == 100U);
    CHECK(boot_ota_audit_download_header(hdr, app_len, dl_len, prod, &reason) == BOOT_DL_AUDIT_VALID_APP);

    /* Image length mismatch */
    CHECK(boot_ota_validate_rbl_header(hdr, 197U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_SIZE);

    /* raw_size = max_raw + 1 rejected by both validate and audit */
    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, APP_PART, prod, (uint32_t)(max_raw + 1U), 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_RAW_SIZE);
    CHECK(boot_ota_audit_download_header(hdr, app_len, dl_len, prod, &reason) == BOOT_DL_AUDIT_REJECT_ERASE);
    CHECK(reason == BOOT_RBL_ERR_RAW_SIZE);

    /* raw_size = 0 rejected */
    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, APP_PART, prod, 0U, 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_RAW_SIZE);

    /* Non-app target partitions rejected by both validate and audit */
    for (i = 0; i < sizeof(bad_parts) / sizeof(bad_parts[0]); ++i)
    {
        make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, bad_parts[i], prod, 1024U, 100U);
        CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_PART_NAME);
        CHECK(boot_ota_audit_download_header(hdr, app_len, dl_len, prod, &reason) == BOOT_DL_AUDIT_REJECT_ERASE);
        CHECK(reason == BOOT_RBL_ERR_PART_NAME);
    }

    /* Non-NUL-terminated part_name / prod_code rejected */
    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, APP_PART, prod, 1024U, 100U);
    memset(&hdr[12], 'a', 16);
    write_le32(&hdr[92], boot_ota_crc32(hdr, BOOT_RBL_CRC_OFFSET));
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_PART_NAME);

    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, APP_PART, prod, 1024U, 100U);
    memset(&hdr[52], '0', 24);
    write_le32(&hdr[92], boot_ota_crc32(hdr, BOOT_RBL_CRC_OFFSET));
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_PROD_CODE);

    /* Unsupported algorithms */
    make_header(hdr, "RBL", 0x0202U, BOOT_RBL_ALGO2_CRC, APP_PART, prod, 1024U, 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_ALGO);
    make_header(hdr, "RBL", 0x0100U, BOOT_RBL_ALGO2_CRC, APP_PART, prod, 1024U, 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_ALGO);
    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, 0x0000U, APP_PART, prod, 1024U, 100U);
    CHECK(boot_ota_validate_rbl_header(hdr, 196U, app_len, dl_len, prod, NULL, NULL) == BOOT_RBL_ERR_ALGO);

    /* Corrupt header CRC */
    make_header(hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC, APP_PART, prod, 1024U, 100U);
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

    /* Exact fit (11 + 5 + 1 = 17) and minimum fit (1 + 5 + 1 = 7) */
    CHECK(boot_ota_format_done_path("/app/fw.rbl", done, 17U));
    CHECK(strcmp(done, "/app/fw.rbl.done") == 0);
    CHECK(!boot_ota_format_done_path("/app/fw.rbl", done, 16U));
    CHECK(boot_ota_format_done_path("a", done, 7U));
    CHECK(strcmp(done, "a.done") == 0);
    CHECK(!boot_ota_format_done_path("a", done, 6U));
    CHECK(!boot_ota_format_done_path("a", done, 5U));
    CHECK(!boot_ota_format_done_path("a", done, 1U));
    CHECK(!boot_ota_format_done_path("a", done, 0U));
    CHECK(!boot_ota_format_done_path("", done, sizeof(done)));
    CHECK(!boot_ota_format_done_path(NULL, done, sizeof(done)));
}

static void test_wait_for_udisk_mount_real(void)
{
    /* Immediate mount: 0 retries, 0 ms */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    CHECK(wait_for_udisk_mount() == RT_EOK);
    CHECK(mock_delay_calls == 0 && mock_delay_total_ms == 0U);

    /* Succeeds on 3rd retry: 3 x 250 ms = 750 ms */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    mock_mount_succeed_after = 3;
    CHECK(wait_for_udisk_mount() == RT_EOK);
    CHECK(mock_delay_calls == 3 && mock_delay_total_ms == 750U);

    /* Fails after exactly 8 x 250 ms = 2000 ms */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_other_tag;
    CHECK(wait_for_udisk_mount() == RT_ERROR);
    CHECK(mock_delay_calls == (int)UDISK_MOUNT_RETRY_MAX);
    CHECK(mock_delay_total_ms == UDISK_MOUNT_RETRY_MAX * UDISK_MOUNT_RETRY_DELAY_MS);
}

static void test_mark_done_real(void)
{
    char done_path[136];

    /* Unlinks stale .done before renaming; succeeds cleanly */
    reset_env();
    mark_rbl_file_done("/app/fw.rbl", done_path, sizeof(done_path));
    CHECK(unlink_calls == 1 && rename_calls == 1);
    CHECK(strcmp(fs_ops_order, "UR") == 0);
    CHECK(strcmp(last_unlinked, "/app/fw.rbl.done") == 0);
    CHECK(strcmp(last_rename_src, "/app/fw.rbl") == 0);
    CHECK(strcmp(last_rename_dst, "/app/fw.rbl.done") == 0);

    /* Rename failure is tolerated without aborting */
    reset_env();
    mock_rename_ret = -1;
    mark_rbl_file_done("/app/fw.rbl", done_path, sizeof(done_path));
    CHECK(unlink_calls == 1 && rename_calls == 1);

    /* Too-small done_path skips unlink/rename */
    reset_env();
    mark_rbl_file_done("/app/fw.rbl", done_path, 16U);
    CHECK(unlink_calls == 0 && rename_calls == 0);
}

static void test_multi_candidate_fallback_real(void)
{
    char over_name_len[130];
    char over_path_len[120];
    char exp_p[128];
    char exp_done[136];
    int i;

    /* 125 'z' + ".rbl\0" = 129 chars (name_len == 129 >= sizeof(best_name) == 128). */
    memset(over_name_len, 'z', sizeof(over_name_len) - 5U);
    memcpy(over_name_len + sizeof(over_name_len) - 5U, ".rbl", 5U);

    /* 115 'y' + ".rbl\0" = 119 chars (name_len < 128, but dir + '/' + 119 + ".done\0" > 128). */
    memset(over_path_len, 'y', sizeof(over_path_len) - 5U);
    memcpy(over_path_len + sizeof(over_path_len) - 5U, ".rbl", 5U);

    /* Mixed dir: 01_bad, 02_bad, 03_good, 04_later, existing .done, dir entry, over-name, over-path */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    add_dir_entry(DT_REG, "04_later.rbl");
    add_dir_entry(DT_REG, "00_prev.rbl.done");
    add_dir_entry(DT_DIR, "00_dir.rbl");
    add_dir_entry(DT_REG, over_name_len);
    add_dir_entry(DT_REG, over_path_len);
    add_dir_entry(DT_REG, "02_bad.rbl");
    add_dir_entry(DT_REG, "03_good.rbl");
    add_dir_entry(DT_REG, "01_bad.rbl");
    snprintf(load_succeed_name, sizeof(load_succeed_name), "%s/03_good.rbl", expected_scan_dir());

    CHECK(fw_from_udisk() == 0);
    CHECK(jump_calls == 0 && reset_calls == 0);
    CHECK(load_calls == 3);
    snprintf(exp_p, sizeof(exp_p), "%s/01_bad.rbl", expected_scan_dir());
    CHECK(strcmp(loaded_paths[0], exp_p) == 0);
    snprintf(exp_p, sizeof(exp_p), "%s/02_bad.rbl", expected_scan_dir());
    CHECK(strcmp(loaded_paths[1], exp_p) == 0);
    snprintf(exp_p, sizeof(exp_p), "%s/03_good.rbl", expected_scan_dir());
    CHECK(strcmp(loaded_paths[2], exp_p) == 0);
    CHECK(unlink_calls == 1 && rename_calls == 1);
    snprintf(exp_done, sizeof(exp_done), "%s/03_good.rbl.done", expected_scan_dir());
    CHECK(strcmp(last_rename_src, exp_p) == 0);
    CHECK(strcmp(last_rename_dst, exp_done) == 0);

    /* Only over-path candidate present: skipped by needed > out_path_size check */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    add_dir_entry(DT_REG, over_path_len);
    CHECK(fw_from_udisk() == 0);
    CHECK(load_calls == 0 && unlink_calls == 0 && rename_calls == 0 && jump_calls == 0);

    /* Directory open failure: no crash, no loads, proceeds to audit */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    mock_dir_open_ok = 0;
    CHECK(fw_from_udisk() == 0);
    CHECK(load_calls == 0 && jump_calls == 0 && mock_fal_read_calls == 2);

    /* All-bad dir: tries every candidate in order, never renames any, runs audit */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    add_dir_entry(DT_REG, "b_bad.rbl");
    add_dir_entry(DT_REG, "a_bad.rbl");
    CHECK(fw_from_udisk() == 0);
    CHECK(load_calls == 2 && unlink_calls == 0 && rename_calls == 0 && jump_calls == 0);
    snprintf(exp_p, sizeof(exp_p), "%s/a_bad.rbl", expected_scan_dir());
    CHECK(strcmp(loaded_paths[0], exp_p) == 0);
    snprintf(exp_p, sizeof(exp_p), "%s/b_bad.rbl", expected_scan_dir());
    CHECK(strcmp(loaded_paths[1], exp_p) == 0);

    /* 17 bad candidates: stops at UDISK_MAX_RBL_CANDIDATES (16) and never tries the 17th */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    for (i = 0; i < (int)UDISK_MAX_RBL_CANDIDATES + 1; ++i)
    {
        char nm[16];
        snprintf(nm, sizeof(nm), "f%02d.rbl", i);
        add_dir_entry(DT_REG, nm);
    }
    CHECK(fw_from_udisk() == 0);
    CHECK(load_calls == (int)UDISK_MAX_RBL_CANDIDATES);
    snprintf(exp_p, sizeof(exp_p), "%s/f15.rbl", expected_scan_dir());
    CHECK(strcmp(loaded_paths[15], exp_p) == 0);
}

static void test_audit_fail_closed_real(void)
{
    /* Empty download partition (0xFF): valid, 0 erases, no jump/reset */
    reset_env();
    CHECK(audit_download_partition() == RT_EOK);
    CHECK(mock_fal_erase_calls == 0 && jump_calls == 0 && reset_calls == 0);

    /* Valid app header: 0 erases, no jump/reset */
    reset_env();
    make_header(mock_dl_hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                APP_PART, EXPECTED_PROD_CODE, 1024U, 100U);
    CHECK(audit_download_partition() == RT_EOK);
    CHECK(mock_fal_erase_calls == 0 && jump_calls == 0 && reset_calls == 0);

    /* Reject header (part_name="bl"): erases min(dl_len, 4096) at offset 0 */
    reset_env();
    make_header(mock_dl_hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                "bl", EXPECTED_PROD_CODE, 1024U, 100U);
    CHECK(audit_download_partition() == RT_EOK);
    CHECK(mock_fal_erase_calls == 1);
    CHECK(mock_fal_erase_last_offset == 0U && mock_fal_erase_last_len == BOOT_NOR_ERASE_SECTOR_SIZE);

    /* Realistic partition sizes (dl=1 MiB, app=384 KiB) catch app/dl argument swap */
    reset_env();
    mock_dl.len = 1024U * 1024U;
    mock_app.len = 384U * 1024U;
    make_header(mock_dl_hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                APP_PART, EXPECTED_PROD_CODE, (uint32_t)(mock_app.len - BOOT_RBL_HEADER_SIZE + 1U), 100U);
    CHECK(audit_download_partition() == RT_EOK);
    CHECK(mock_fal_erase_calls == 1);
    CHECK(mock_fal_erase_last_offset == 0U && mock_fal_erase_last_len == BOOT_NOR_ERASE_SECTOR_SIZE);

    /* Valid magic/CRC header exceeding dl_part->len after release-sign alignment (BOOT_RBL_ERR_DL_SPACE) */
    reset_env();
    mock_dl.len = 4096U;
    make_header(mock_dl_hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                APP_PART, EXPECTED_PROD_CODE, 4096U, 4000U);
    CHECK(audit_download_partition() == RT_EOK);
    CHECK(mock_fal_erase_calls == 1);
    CHECK(mock_fal_erase_last_offset == 0U && mock_fal_erase_last_len == 4096U);

    /* Transient erase failure (1 fail then succeed): passes on attempt 2 */
    reset_env();
    make_header(mock_dl_hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                "bl", EXPECTED_PROD_CODE, 1024U, 100U);
    mock_fal_erase_fail_count = 1;
    CHECK(audit_download_partition() == RT_EOK);
    CHECK(mock_fal_erase_calls == 2 && jump_calls == 0 && reset_calls == 0);

    /* Transient read failures (2 fail then succeed): passes on attempt 3 */
    reset_env();
    mock_fal_read_fail_count = 2;
    CHECK(audit_download_partition() == RT_EOK);
    CHECK(mock_fal_read_calls == 3);

    /* Partition lookup failures: return RT_ERROR and fail closed via jump_to_app_or_reset() */
    reset_env();
    mock_dl_present = false;
    CHECK(audit_download_partition() == RT_ERROR);
    reset_env();
    mock_app_present = false;
    CHECK(audit_download_partition() == RT_ERROR);

    /* Persistent read failures (3 fail): jump_to_app_or_reset() resets if qbt_jump_to_app() returns */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    mock_fal_read_fail_count = (int)AUDIT_IO_RETRY_MAX;
    CHECK(fw_from_udisk() == -RT_ERROR);
    CHECK(mock_fal_read_calls == 1 + (int)AUDIT_IO_RETRY_MAX);
    CHECK(jump_calls == 1 && reset_calls == 1);
    CHECK(mock_delay_total_ms == FAIL_STOP_REBOOT_DELAY_MS);

    /* Persistent erase failures (3 fail): jump_to_app_or_reset() resets if qbt_jump_to_app() returns */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    make_header(mock_dl_hdr, "RBL", BOOT_RBL_ALGO_QUICKLZ, BOOT_RBL_ALGO2_CRC,
                "bl", EXPECTED_PROD_CODE, 1024U, 100U);
    mock_fal_erase_fail_count = (int)AUDIT_IO_RETRY_MAX;
    CHECK(fw_from_udisk() == -RT_ERROR);
    CHECK(mock_fal_erase_calls == (int)AUDIT_IO_RETRY_MAX);
    CHECK(jump_calls == 1 && reset_calls == 1);
    CHECK(mock_delay_total_ms == FAIL_STOP_REBOOT_DELAY_MS);
}

static void test_mount_and_nor_fallback(void)
{
    /* check_mount accepts both ud0-0 and udisk0 only when mounted at UDISK_MOUNTPOINT */
    reset_env();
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

    /* NOR unavailable: jump_to_app_or_reset() resets if qbt_jump_to_app() returns (residual #11) */
    reset_env();
    mock_sfud_ptr = NULL;
    CHECK(fw_from_udisk() == -RT_ERROR);
    CHECK(jump_calls == 0 && reset_calls == 1 && mock_fal_read_calls == 0);
    CHECK(mock_delay_total_ms == FAIL_STOP_REBOOT_DELAY_MS);

    /* SFUD present but init_ok == 0: jump_to_app_or_reset() */
    reset_env();
    mock_sfud.init_ok = 0;
    CHECK(fw_from_udisk() == -RT_ERROR);
    CHECK(jump_calls == 0 && reset_calls == 1 && mock_fal_read_calls == 0);
    CHECK(mock_delay_total_ms == FAIL_STOP_REBOOT_DELAY_MS);

    /* SFUD init_ok == 1 but read probe fails: jump_to_app_or_reset() */
    reset_env();
    mock_fal_read_ret = -1;
    CHECK(fw_from_udisk() == -RT_ERROR);
    CHECK(jump_calls == 0 && reset_calls == 1 && mock_fal_read_calls == 1);
    CHECK(mock_delay_total_ms == FAIL_STOP_REBOOT_DELAY_MS);

    /* NOR ready, no USB mounted: waits 8 x 250 ms and audits empty download partition */
    reset_env();
    CHECK(fw_from_udisk() == 0);
    CHECK(jump_calls == 0 && reset_calls == 0);
    CHECK(mock_delay_calls == (int)UDISK_MOUNT_RETRY_MAX && mock_fal_read_calls == 2);
}

static void test_boot_state_hooks(void)
{
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    mock_prepare_result = BOOT_PREPARE_RESTORE_QUEUED;
    CHECK(fw_from_udisk() == 0);
    CHECK(prepare_calls == 1 && note_calls == 0 && load_calls == 0 &&
          mock_mount_checks == 0 && mock_fal_read_calls == 2);

    /* 3/3 already selected a valid pending download: do not let a USB
       candidate overwrite it, but still validate and arm its trial. */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    add_dir_entry(DT_REG, "old-or-damaged.rbl");
    snprintf(load_succeed_name, sizeof(load_succeed_name), "%s/old-or-damaged.rbl",
             expected_scan_dir());
    mock_prepare_result = BOOT_PREPARE_DOWNLOAD_PENDING;
    CHECK(fw_from_udisk() == 0);
    CHECK(prepare_calls == 1 && load_calls == 0 && note_calls == 1 &&
          mock_mount_checks == 0 && mock_fal_read_calls == 2);

    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    CHECK(fw_from_udisk() == 0);
    CHECK(prepare_calls == 1 && note_calls == 1 && mock_fal_read_calls == 2);

    /* State persistence failure in prepare blocks firmware release. */
    reset_env();
    mock_prepare_result = BOOT_PREPARE_FAIL_CLOSED;
    CHECK(fw_from_udisk() == -RT_ERROR);
    CHECK(prepare_calls == 1 && note_calls == 0 && load_calls == 0 &&
          jump_calls == 0 && reset_calls == 1 &&
          mock_delay_total_ms == FAIL_STOP_REBOOT_DELAY_MS);

    /* note_download persistence failure also blocks firmware release. */
    reset_env();
    found_ud0_0 = &dev_ud0_0_tag;
    mock_lookup = &mock_fs;
    mock_fs.dev_id = &dev_ud0_0_tag;
    mock_note_result = false;
    CHECK(fw_from_udisk() == -RT_ERROR);
    CHECK(prepare_calls == 1 && note_calls == 1 &&
          jump_calls == 1 && reset_calls == 1 &&
          mock_delay_total_ms == FAIL_STOP_REBOOT_DELAY_MS);
}

int main(void)
{
    test_boot_state_hooks();
    test_crc32_golden_vector();
    test_scan_dir_macro();
    test_erase_length();
    test_validate_and_audit();
    test_filenames_and_done_path();
    test_wait_for_udisk_mount_real();
    test_mark_done_real();
    test_multi_candidate_fallback_real();
    test_audit_fail_closed_real();
    test_mount_and_nor_fallback();
    return 0;
}
