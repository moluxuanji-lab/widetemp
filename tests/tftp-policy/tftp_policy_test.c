// SPDX-License-Identifier: GPL-3.0-or-later
#include "tftp_policy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                               \
    do                                                                            \
    {                                                                             \
        if (!(cond))                                                              \
        {                                                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            exit(1);                                                              \
        }                                                                         \
    } while (0)

static const char TEST_PROD_CODE[] = "00010000000020250428";

static void write_u16_le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void write_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void build_rbl_header(uint8_t hdr[TFTP_RBL_HEADER_SIZE],
                             uint16_t algo,
                             uint16_t algo2,
                             const char *part_name,
                             const char *fw_ver,
                             const char *prod_code,
                             uint32_t pkg_crc,
                             uint32_t raw_crc,
                             uint32_t raw_size,
                             uint32_t pkg_size)
{
    memset(hdr, 0, TFTP_RBL_HEADER_SIZE);
    hdr[TFTP_RBL_OFF_TYPE + 0U] = 'R';
    hdr[TFTP_RBL_OFF_TYPE + 1U] = 'B';
    hdr[TFTP_RBL_OFF_TYPE + 2U] = 'L';
    hdr[TFTP_RBL_OFF_TYPE + 3U] = '\0';
    write_u16_le(hdr + TFTP_RBL_OFF_ALGO, algo);
    write_u16_le(hdr + TFTP_RBL_OFF_ALGO2, algo2);
    write_u32_le(hdr + TFTP_RBL_OFF_TIME_STAMP, 1767196800U);
    if (part_name != NULL)
    {
        strncpy((char *)(hdr + TFTP_RBL_OFF_PART_NAME), part_name, 15U);
    }
    if (fw_ver != NULL)
    {
        strncpy((char *)(hdr + TFTP_RBL_OFF_FW_VER), fw_ver, 23U);
    }
    if (prod_code != NULL)
    {
        strncpy((char *)(hdr + TFTP_RBL_OFF_PROD_CODE), prod_code, 23U);
    }
    write_u32_le(hdr + TFTP_RBL_OFF_PKG_CRC, pkg_crc);
    write_u32_le(hdr + TFTP_RBL_OFF_RAW_CRC, raw_crc);
    write_u32_le(hdr + TFTP_RBL_OFF_RAW_SIZE, raw_size);
    write_u32_le(hdr + TFTP_RBL_OFF_PKG_SIZE, pkg_size);
    write_u32_le(hdr + TFTP_RBL_OFF_HDR_CRC, tftp_crc32_calc(hdr, TFTP_RBL_OFF_HDR_CRC));
}

static void test_write_whitelist(void)
{
    /* Allowed upgrade targets */
    CHECK(tftp_policy_classify_write("/download/app.rbl") == TFTP_UPGRADE_APP);
    CHECK(tftp_policy_classify_write("/download/APPLICATION.RBL") == TFTP_UPGRADE_APP);
    CHECK(tftp_policy_classify_write("/download/fw_1.0-rc1.Rbl") == TFTP_UPGRADE_APP);
    CHECK(tftp_policy_classify_write("/factory/factory.rbl") == TFTP_UPGRADE_FACTORY);
    CHECK(tftp_policy_classify_write("/factory/BACKUP_01.RBL") == TFTP_UPGRADE_FACTORY);

    /* Denied paths: logs, config, root, non-.rbl, hidden/empty stems, subdirectories, traversal */
    CHECK(tftp_policy_classify_write(NULL) == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/download") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/download/") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/download/.rbl") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/download/..rbl") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/download/.hidden.rbl") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/download/test.txt") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/download/app.rbl.bak") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/download/sub/app.rbl") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/download/sub\\app.rbl") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/download/bad\nname.rbl") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/factory/") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/factory/.rbl") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/factory/sub/f.rbl") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/factory/f.bin") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/log/sys.log") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/log/data.log") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/log/index.txt") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/log/fake.rbl") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/config/device.cfg") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/config/fake.rbl") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("/app.rbl") == TFTP_UPGRADE_NONE);
    CHECK(tftp_policy_classify_write("download/app.rbl") == TFTP_UPGRADE_NONE);

    /* Virtual log index matcher */
    CHECK(tftp_policy_is_log_index("/log/index.txt"));
    CHECK(!tftp_policy_is_log_index(NULL));
    CHECK(!tftp_policy_is_log_index("log/index.txt"));
    CHECK(!tftp_policy_is_log_index("/log/index.txt/"));
    CHECK(!tftp_policy_is_log_index("/log/INDEX.TXT"));
    CHECK(!tftp_policy_is_log_index("/log/sys.log"));
}

static void test_log_flush_policy(void)
{
    CHECK(tftp_policy_requires_log_flush(false, "/log/index.txt"));
    CHECK(tftp_policy_requires_log_flush(false, "/log/sys.log"));
    CHECK(tftp_policy_requires_log_flush(false, "/log/sys_0.log"));
    CHECK(tftp_policy_requires_log_flush(false, "/log/data.log"));
    CHECK(tftp_policy_requires_log_flush(false, "/log/data_12.log"));

    CHECK(!tftp_policy_requires_log_flush(true, "/log/sys.log"));
    CHECK(!tftp_policy_requires_log_flush(true, "/log/index.txt"));
    CHECK(!tftp_policy_requires_log_flush(false, NULL));
    CHECK(!tftp_policy_requires_log_flush(false, ""));
    CHECK(!tftp_policy_requires_log_flush(false, "/"));
    CHECK(!tftp_policy_requires_log_flush(false, "/log"));
    CHECK(!tftp_policy_requires_log_flush(false, "/logs/sys.log"));
    CHECK(!tftp_policy_requires_log_flush(false, "/download/app.rbl"));
    CHECK(!tftp_policy_requires_log_flush(false, "/config/device.cfg"));
}

static void test_write_tracker(void)
{
    tftp_write_tracker_t t;

    /* 1. Multi-block non-multiple normal finish */
    tftp_write_tracker_init(&t, TFTP_POLICY_MAX_UPLOAD_SIZE);
    CHECK(!tftp_write_tracker_is_complete(&t));
    CHECK(tftp_write_tracker_can_accept(&t, 0, 512));
    tftp_write_tracker_commit(&t, 512U);
    CHECK(!tftp_write_tracker_is_complete(&t));
    CHECK(tftp_write_tracker_can_accept(&t, 512, 512));
    tftp_write_tracker_commit(&t, 512U);
    CHECK(!tftp_write_tracker_is_complete(&t));
    CHECK(tftp_write_tracker_can_accept(&t, 1024, 123));
    tftp_write_tracker_commit(&t, 123U);
    CHECK(tftp_write_tracker_is_complete(&t));
    CHECK(t.bytes_written == 1147U);
    /* Extra data after final block must be rejected */
    CHECK(!tftp_write_tracker_can_accept(&t, 1147, 1));

    /* 2. Exact 512-multiple + trailing 0-byte EOF block */
    tftp_write_tracker_init(&t, TFTP_POLICY_MAX_UPLOAD_SIZE);
    CHECK(tftp_write_tracker_can_accept(&t, 0, 512));
    tftp_write_tracker_commit(&t, 512U);
    CHECK(tftp_write_tracker_can_accept(&t, 512, 512));
    tftp_write_tracker_commit(&t, 512U);
    CHECK(!tftp_write_tracker_is_complete(&t));
    CHECK(tftp_write_tracker_can_accept(&t, 1024, 0));
    tftp_write_tracker_commit(&t, 0U);
    CHECK(tftp_write_tracker_is_complete(&t));
    CHECK(t.bytes_written == 1024U);

    /* 3. Mid-transfer abort (timeout/cancel/unplug after full 512-byte blocks) */
    tftp_write_tracker_init(&t, TFTP_POLICY_MAX_UPLOAD_SIZE);
    CHECK(tftp_write_tracker_can_accept(&t, 0, 512));
    tftp_write_tracker_commit(&t, 512U);
    CHECK(tftp_write_tracker_can_accept(&t, 512, 512));
    tftp_write_tracker_commit(&t, 512U);
    CHECK(!tftp_write_tracker_is_complete(&t));

    /* 4. 0-byte upload (either no blocks or a 0-byte first block) */
    tftp_write_tracker_init(&t, TFTP_POLICY_MAX_UPLOAD_SIZE);
    CHECK(!tftp_write_tracker_is_complete(&t));
    CHECK(tftp_write_tracker_can_accept(&t, 0, 0));
    tftp_write_tracker_commit(&t, 0U);
    CHECK(!tftp_write_tracker_is_complete(&t));
    CHECK(!tftp_write_tracker_can_accept(&t, 0, 10));

    /* 5. Single small block (< 512) is final immediately; subsequent blocks rejected */
    tftp_write_tracker_init(&t, TFTP_POLICY_MAX_UPLOAD_SIZE);
    CHECK(tftp_write_tracker_can_accept(&t, 0, 256));
    tftp_write_tracker_commit(&t, 256U);
    CHECK(tftp_write_tracker_is_complete(&t));
    CHECK(t.bytes_written == 256U);
    CHECK(!tftp_write_tracker_can_accept(&t, 256, 256));
    CHECK(!tftp_write_tracker_can_accept(&t, 256, 1));

    /* 6. Size limit enforcement & failure sticky bit */
    tftp_write_tracker_init(&t, 600U);
    CHECK(tftp_write_tracker_can_accept(&t, 0, 512));
    tftp_write_tracker_commit(&t, 512U);
    CHECK(!tftp_write_tracker_can_accept(&t, 512, 100));
    tftp_write_tracker_mark_failed(&t);
    CHECK(!tftp_write_tracker_is_complete(&t));
    CHECK(!tftp_write_tracker_can_accept(&t, 512, 10));

    /* 7. Invalid pos / len / failure clears completion */
    tftp_write_tracker_init(&t, TFTP_POLICY_MAX_UPLOAD_SIZE);
    CHECK(!tftp_write_tracker_can_accept(&t, -1, 10));
    CHECK(!tftp_write_tracker_can_accept(&t, 0, -1));
    CHECK(!tftp_write_tracker_can_accept(&t, 0, 513));
    CHECK(!tftp_write_tracker_can_accept(&t, 10, 10));
    CHECK(tftp_write_tracker_can_accept(&t, 0, 100));
    tftp_write_tracker_commit(&t, 100U);
    CHECK(tftp_write_tracker_is_complete(&t));
    tftp_write_tracker_mark_failed(&t);
    CHECK(!tftp_write_tracker_is_complete(&t));
}

static void test_crc32(void)
{
    static const uint8_t vec[] = "123456789";
    uint32_t crc;

    CHECK(tftp_crc32_calc(vec, 9U) == 0xCBF43926U);
    CHECK(tftp_crc32_calc(vec, 0U) == 0x00000000U);

    crc = tftp_crc32_init();
    crc = tftp_crc32_update(crc, vec, 4U);
    crc = tftp_crc32_update(crc, vec + 4U, 5U);
    CHECK(tftp_crc32_final(crc) == 0xCBF43926U);
}

static void test_rbl_validation(void)
{
    const uint32_t app_part_len = 384U * 1024U;
    const uint32_t target_part_len = 1024U * 1024U;
    const uint32_t max_raw_size = app_part_len - TFTP_RBL_HEADER_SIZE;
    static const uint8_t body[16] = {
        0x01, 0x02, 0x03, 0x04, 0x55, 0xAA, 0x10, 0x20,
        0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xA0
    };
    const uint32_t body_crc = tftp_crc32_calc(body, sizeof(body));
    uint8_t hdr[TFTP_RBL_HEADER_SIZE];
    tftp_rbl_bounds_t bounds;
    tftp_rbl_header_t parsed;

    bounds.file_size = TFTP_RBL_HEADER_SIZE + (uint32_t)sizeof(body);
    bounds.app_part_len = app_part_len;
    bounds.target_part_len = target_part_len;
    bounds.expected_prod_code = TEST_PROD_CODE;

    /* Valid QuickLZ-compressed unencrypted RBL */
    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ, 1U, "app", "dev-1234567",
                     TEST_PROD_CODE, body_crc, 0xDEADBEEFU, 64U, (uint32_t)sizeof(body));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, &parsed) == TFTP_RBL_OK);
    CHECK(strcmp(parsed.part_name, "app") == 0);
    CHECK(strcmp(parsed.fw_ver, "dev-1234567") == 0);
    CHECK(strcmp(parsed.prod_code, TEST_PROD_CODE) == 0);
    CHECK(parsed.pkg_crc == body_crc);
    CHECK(parsed.pkg_size == sizeof(body));
    CHECK(parsed.raw_size == 64U);

    /* Exact maximum app raw_size passes; 1 byte larger fails */
    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ, 1U, "app", "v1.0.0",
                     TEST_PROD_CODE, body_crc, 0x11223344U, max_raw_size, (uint32_t)sizeof(body));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_OK);

    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ, 1U, "app", "v1.0.0",
                     TEST_PROD_CODE, body_crc, 0x11223344U, max_raw_size + 1U, (uint32_t)sizeof(body));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_RAW_SIZE);

    /* Uncompressed (0x0000), GZIP (0x0100), FastLZ (0x0300), and encrypted (0x0202 / 0x0001) must fail */
    build_rbl_header(hdr, 0x0000U, 1U, "app", "v1.0.0", TEST_PROD_CODE,
                     body_crc, body_crc, (uint32_t)sizeof(body), (uint32_t)sizeof(body));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_ALGO);

    build_rbl_header(hdr, 0x0100U, 1U, "app", "v1.0.0", TEST_PROD_CODE,
                     body_crc, 0x11223344U, 64U, (uint32_t)sizeof(body));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_ALGO);

    build_rbl_header(hdr, 0x0300U, 1U, "app", "v1.0.0", TEST_PROD_CODE,
                     body_crc, 0x11223344U, 64U, (uint32_t)sizeof(body));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_ALGO);

    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ | 0x0002U, 1U, "app", "v1.0.0",
                     TEST_PROD_CODE, body_crc, 0x11223344U, 64U, (uint32_t)sizeof(body));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_ALGO);

    /* Wrong product code and non-NUL-terminated product code fail */
    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ, 1U, "app", "v1.0.0",
                     "99990000000020250428", body_crc, 0x11223344U, 64U, (uint32_t)sizeof(body));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_PROD_CODE);

    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ, 1U, "app", "v1.0.0",
                     TEST_PROD_CODE, body_crc, 0x11223344U, 64U, (uint32_t)sizeof(body));
    memset(hdr + TFTP_RBL_OFF_PROD_CODE, '1', 24U);
    write_u32_le(hdr + TFTP_RBL_OFF_HDR_CRC, tftp_crc32_calc(hdr, TFTP_RBL_OFF_HDR_CRC));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_PROD_CODE);

    /* File too small (< 96 bytes) */
    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ, 1U, "app", "v1.0.0",
                     TEST_PROD_CODE, body_crc, 0x11223344U, 64U, (uint32_t)sizeof(body));
    bounds.file_size = 95U;
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_SIZE);
    bounds.file_size = TFTP_RBL_HEADER_SIZE + (uint32_t)sizeof(body);

    /* Invalid magic */
    hdr[2] = 'X';
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_MAGIC);

    /* Corrupted header CRC */
    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ, 1U, "app", "v1.0.0",
                     TEST_PROD_CODE, body_crc, 0x11223344U, 64U, (uint32_t)sizeof(body));
    hdr[TFTP_RBL_OFF_HDR_CRC] ^= 0x01U;
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_HDR_CRC);

    /* Wrong part_name ("bl") & non-NUL-terminated part_name */
    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ, 1U, "bl", "v1.0.0",
                     TEST_PROD_CODE, body_crc, 0x11223344U, 64U, (uint32_t)sizeof(body));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_PART_NAME);

    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ, 1U, "app", "v1.0.0",
                     TEST_PROD_CODE, body_crc, 0x11223344U, 64U, (uint32_t)sizeof(body));
    memset(hdr + TFTP_RBL_OFF_PART_NAME, 'A', 16U);
    write_u32_le(hdr + TFTP_RBL_OFF_HDR_CRC, tftp_crc32_calc(hdr, TFTP_RBL_OFF_HDR_CRC));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_PART_NAME);

    /* Zero raw_size */
    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ, 1U, "app", "v1.0.0",
                     TEST_PROD_CODE, body_crc, 0x11223344U, 0U, (uint32_t)sizeof(body));
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_RAW_SIZE);

    /* Truncated file (file_size < 96 + pkg_size) AND trailing bytes (file_size > 96 + pkg_size) */
    build_rbl_header(hdr, TFTP_RBL_ALGO_CMPRS_QUICKLZ, 1U, "app", "v1.0.0",
                     TEST_PROD_CODE, body_crc, 0x11223344U, 64U, (uint32_t)sizeof(body));
    bounds.file_size = TFTP_RBL_HEADER_SIZE + (uint32_t)sizeof(body) - 1U;
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_PKG_SIZE);

    bounds.file_size = TFTP_RBL_HEADER_SIZE + (uint32_t)sizeof(body) + 1U;
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_PKG_SIZE);
    bounds.file_size = TFTP_RBL_HEADER_SIZE + (uint32_t)sizeof(body);

    /* Target partition too small to hold RBL + aligned release_sign */
    bounds.target_part_len = TFTP_RBL_HEADER_SIZE + (uint32_t)sizeof(body);
    CHECK(tftp_rbl_validate_header(hdr, &bounds, NULL) == TFTP_RBL_ERR_PART_FIT);
    bounds.target_part_len = target_part_len;

    /* Erase length calculation covers 8-byte aligned end + 4-byte QBoot release_sign */
    CHECK(tftp_rbl_erase_length(97U, target_part_len) == 108U);
    CHECK(tftp_rbl_erase_length(104U, target_part_len) == 108U);
    CHECK(tftp_rbl_erase_length(105U, target_part_len) == 116U);
    CHECK(tftp_rbl_erase_length(95U, target_part_len) == 0U);
    CHECK(tftp_rbl_erase_length(104U, 107U) == 0U);
}

int main(void)
{
    test_write_whitelist();
    test_log_flush_policy();
    test_write_tracker();
    test_crc32();
    test_rbl_validation();
    printf("All widetemp_tftp_policy tests passed.\n");
    return 0;
}
