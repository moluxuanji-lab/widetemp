// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_BOOTLOADER_BOOT_IMAGE_CHECK_H
#define WIDETEMP_BOOTLOADER_BOOT_IMAGE_CHECK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "boot_ota_policy.h"

struct fal_partition;

typedef enum {
    BOOT_IMAGE_OK = 0,
    BOOT_IMAGE_ERR_IO,
    BOOT_IMAGE_ERR_BOUNDS,
    BOOT_IMAGE_ERR_HEADER,
    BOOT_IMAGE_ERR_PKG_CRC,
    BOOT_IMAGE_ERR_BLOCK,
    BOOT_IMAGE_ERR_DECOMPRESS,
    BOOT_IMAGE_ERR_RAW_SIZE,
    BOOT_IMAGE_ERR_RAW_CRC
} boot_image_status_t;

typedef struct {
    boot_rbl_header_t hdr;
    size_t total_size;
    bool has_confirm_marker;
} boot_image_info_t;

const char *boot_image_status_str(boot_image_status_t status);

/*
 * Fully validates a QuickLZ-compressed RBL image stored at offset 0 of a
 * partition: header, package CRC, per-block decompression, raw size/CRC, and
 * the presence of the boot-confirmation marker in the decompressed raw image.
 * IO errors are reported separately so callers can preserve restore requests.
 */
boot_image_status_t boot_image_validate_partition(const struct fal_partition *part,
                                                   size_t app_part_len,
                                                   const char *expected_prod_code,
                                                   boot_image_info_t *out);

#endif /* WIDETEMP_BOOTLOADER_BOOT_IMAGE_CHECK_H */
