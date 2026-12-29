// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Pure TFTP access policy, write-completion tracking, and QBoot RBL validation.
 * Kept free of RT-Thread/POSIX headers so it can be unit-tested on the host.
 *
 * Wire-format references (cross-project contracts):
 *  - QBoot fw_info_t (96 bytes LE):
 *    lince_FireExitingGuisherController-bootloader/packages/qboot-latest/src/qboot.c
 *  - QBoot release-sign alignment/word & algorithm bitmasks:
 *    lince_FireExitingGuisherController-bootloader/packages/qboot-latest/inc/qboot.h
 *  - Host OTA packager (QuickLZ, no encryption, QBOOT_PRODUCT_CODE):
 *    .github/scripts/package-ota.py
 */

#ifndef __TFTP_POLICY_H__
#define __TFTP_POLICY_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TFTP_POLICY_DEFAULT_BLKSIZE     (512U)
#define TFTP_POLICY_MAX_UPLOAD_SIZE     (1024U * 1024U)

/* Mirrors QBoot fw_info_t and QBOOT_RELEASE_SIGN_* in qboot.c / qboot.h. */
#define TFTP_RBL_HEADER_SIZE            (96U)
#define TFTP_RBL_RELEASE_SIGN_ALIGN     (8U)
#define TFTP_RBL_RELEASE_SIGN_SIZE      (4U)

/* Byte offsets of fields inside serialized QBoot fw_info_t (96 bytes LE). */
#define TFTP_RBL_OFF_TYPE               (0U)
#define TFTP_RBL_OFF_ALGO               (4U)
#define TFTP_RBL_OFF_ALGO2              (6U)
#define TFTP_RBL_OFF_TIME_STAMP         (8U)
#define TFTP_RBL_OFF_PART_NAME          (12U)
#define TFTP_RBL_OFF_FW_VER             (28U)
#define TFTP_RBL_OFF_PROD_CODE          (52U)
#define TFTP_RBL_OFF_PKG_CRC            (76U)
#define TFTP_RBL_OFF_RAW_CRC            (80U)
#define TFTP_RBL_OFF_RAW_SIZE           (84U)
#define TFTP_RBL_OFF_PKG_SIZE           (88U)
#define TFTP_RBL_OFF_HDR_CRC            (92U)

#define TFTP_RBL_ALGO_CRYPT_MASK        (0x000FU)
#define TFTP_RBL_ALGO_CRYPT_NONE        (0x0000U)
#define TFTP_RBL_ALGO_CMPRS_MASK        (0x0F00U)
#define TFTP_RBL_ALGO_CMPRS_QUICKLZ     (0x0200U)

typedef enum
{
    TFTP_UPGRADE_NONE = 0,
    TFTP_UPGRADE_APP,
    TFTP_UPGRADE_FACTORY,
} tftp_upgrade_target_t;

typedef struct
{
    uint32_t bytes_written;
    uint32_t max_bytes;
    bool received_final_block;
    bool write_failed;
} tftp_write_tracker_t;

typedef struct
{
    uint32_t file_size;
    uint32_t app_part_len;
    uint32_t target_part_len;
    const char *expected_prod_code;
} tftp_rbl_bounds_t;

typedef struct
{
    uint16_t algo;
    uint16_t algo2;
    uint32_t time_stamp;
    char part_name[16];
    char fw_ver[24];
    char prod_code[24];
    uint32_t pkg_crc;
    uint32_t raw_crc;
    uint32_t raw_size;
    uint32_t pkg_size;
    uint32_t hdr_crc;
} tftp_rbl_header_t;

typedef enum
{
    TFTP_RBL_OK = 0,
    TFTP_RBL_ERR_ARG,
    TFTP_RBL_ERR_SIZE,
    TFTP_RBL_ERR_MAGIC,
    TFTP_RBL_ERR_HDR_CRC,
    TFTP_RBL_ERR_ALGO,
    TFTP_RBL_ERR_PART_NAME,
    TFTP_RBL_ERR_PROD_CODE,
    TFTP_RBL_ERR_RAW_SIZE,
    TFTP_RBL_ERR_PKG_SIZE,
    TFTP_RBL_ERR_BODY_CRC,
    TFTP_RBL_ERR_PART_FIT,
} tftp_rbl_status_t;

/*
 * Classify a canonicalized absolute DFS path for TFTP WRQ writes.
 * Only single-segment "<name>.rbl" files directly under "/download/" or
 * "/factory/" are allowed. All other paths return TFTP_UPGRADE_NONE.
 */
tftp_upgrade_target_t tftp_policy_classify_write(const char *norm_path);

bool tftp_storage_busy(void);

/* Check whether a canonicalized absolute DFS path refers to /log/index.txt. */
bool tftp_policy_is_log_index(const char *norm_path);

/* Check whether a canonicalized transfer requires flushing async logs first. */
bool tftp_policy_requires_log_flush(bool is_write, const char *norm_path);

/* Strict RFC 1350 512-byte write-transfer completeness tracker. */
void tftp_write_tracker_init(tftp_write_tracker_t *tracker, uint32_t max_bytes);
bool tftp_write_tracker_can_accept(const tftp_write_tracker_t *tracker, int pos, int len);
void tftp_write_tracker_commit(tftp_write_tracker_t *tracker, uint32_t len);
void tftp_write_tracker_mark_failed(tftp_write_tracker_t *tracker);
bool tftp_write_tracker_is_complete(const tftp_write_tracker_t *tracker);

/* IEEE 802.3 CRC-32 matching QBoot crclib/crc32.c and Python zlib.crc32. */
uint32_t tftp_crc32_init(void);
uint32_t tftp_crc32_update(uint32_t crc, const uint8_t *data, size_t len);
uint32_t tftp_crc32_final(uint32_t crc);
uint32_t tftp_crc32_calc(const uint8_t *data, size_t len);

/* Validate the 96-byte QBoot RBL header against expected algorithm, product code, and sizes. */
tftp_rbl_status_t tftp_rbl_validate_header(const uint8_t header_bytes[TFTP_RBL_HEADER_SIZE],
                                           const tftp_rbl_bounds_t *bounds,
                                           tftp_rbl_header_t *out_hdr);

/* Compute erase length covering both the RBL image and trailing QBoot release sign. */
uint32_t tftp_rbl_erase_length(uint32_t file_size, uint32_t target_part_len);

const char *tftp_rbl_status_str(tftp_rbl_status_t status);

#ifdef __cplusplus
}
#endif

#endif /* __TFTP_POLICY_H__ */
