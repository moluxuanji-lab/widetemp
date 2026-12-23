#ifndef BOOT_OTA_POLICY_H
#define BOOT_OTA_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Wire-format constants mirrored from QBoot:
 *   - packages/qboot-latest/src/qboot.c:84-97 (fw_info_t layout, 96 B, CRC at 92)
 *   - packages/qboot-latest/inc/qboot.h:28-29 (QBOOT_RELEASE_SIGN_ALIGN_SIZE /
 *     QBOOT_RELEASE_SIGN_WORD)
 *   - QBOOT_APP_PART_NAME ("app")
 * Keep these definitions synchronized if QBoot's header layout, algorithm flags,
 * release-sign alignment, or target partition name changes.
 */
#define BOOT_RBL_HEADER_SIZE          96U
#define BOOT_RBL_CRC_OFFSET           92U
#define BOOT_RBL_ALGO_QUICKLZ         0x0200U
#define BOOT_RBL_ALGO2_CRC            0x0001U
#define BOOT_RBL_RELEASE_SIGN_ALIGN   8U
#define BOOT_RBL_RELEASE_SIGN_SIZE    4U
#define BOOT_RBL_RELEASE_SIGN_WORD    0x5555AAAAU
#define BOOT_NOR_ERASE_SECTOR_SIZE    4096U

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
} boot_rbl_header_t;

typedef enum
{
    BOOT_RBL_OK = 0,
    BOOT_RBL_ERR_SIZE,
    BOOT_RBL_ERR_MAGIC,
    BOOT_RBL_ERR_HDR_CRC,
    BOOT_RBL_ERR_ALGO,
    BOOT_RBL_ERR_PART_NAME,
    BOOT_RBL_ERR_PROD_CODE,
    BOOT_RBL_ERR_RAW_SIZE,
    BOOT_RBL_ERR_DL_SPACE,
    BOOT_RBL_ERR_PKG_CRC
} boot_rbl_status_t;

typedef enum
{
    BOOT_DL_AUDIT_EMPTY_OR_NO_RBL = 0,
    BOOT_DL_AUDIT_VALID_APP,
    BOOT_DL_AUDIT_REJECT_ERASE
} boot_dl_audit_t;

uint32_t boot_ota_crc32_init(void);
uint32_t boot_ota_crc32_update(uint32_t state, const uint8_t *data, size_t len);
uint32_t boot_ota_crc32_final(uint32_t state);
uint32_t boot_ota_crc32(const uint8_t *data, size_t len);

const char *boot_ota_status_str(boot_rbl_status_t status);

/*
 * Computes align8(image_size) + 4 so the download-partition erase covers
 * QBoot's trailing QBOOT_RELEASE_SIGN_WORD. Returns false if the erase length
 * overflows or exceeds dl_part_len.
 */
bool boot_ota_rbl_erase_length(size_t image_size, size_t dl_part_len, size_t *out_erase_len);

/*
 * Validates an RBL header against QBoot's wire contract and partition bounds.
 * When image_size == 0U, acts as a header-only audit sentinel (skips the strict
 * total_size == image_size equality check); used by
 * boot_ota_audit_download_header(). File-backed USB OTA must pass the real file
 * size to enforce len(rbl) == 96 + pkg_size.
 */
boot_rbl_status_t boot_ota_validate_rbl_header(const uint8_t hdr_bytes[BOOT_RBL_HEADER_SIZE],
                                               size_t image_size,
                                               size_t app_part_len,
                                               size_t dl_part_len,
                                               const char *expected_prod_code,
                                               boot_rbl_header_t *out_hdr,
                                               size_t *out_erase_len);

boot_dl_audit_t boot_ota_audit_download_header(const uint8_t hdr_bytes[BOOT_RBL_HEADER_SIZE],
                                                 size_t app_part_len,
                                                 size_t dl_part_len,
                                                 const char *expected_prod_code,
                                                 boot_rbl_status_t *out_reason);

bool boot_ota_is_rbl_filename(const char *name);
bool boot_ota_is_better_rbl_candidate(const char *candidate, const char *current_best);
bool boot_ota_format_done_path(const char *fw_path, char *out_path, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* BOOT_OTA_POLICY_H */
