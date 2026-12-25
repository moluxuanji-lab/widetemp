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
} boot_image_info_t;

typedef bool (*boot_image_read_fn)(void *context, size_t offset,
                                   uint8_t *buf, size_t size);

const char *boot_image_status_str(boot_image_status_t status);

/*
 * Fully validates an RBL through a supplied reader. image_size is the exact
 * file size, or 0 for a partition that may have erased bytes after the image.
 * image_capacity is the target download partition length.
 */
boot_image_status_t boot_image_validate_reader(size_t image_size,
                                                size_t image_capacity,
                                                size_t app_part_len,
                                                const char *expected_prod_code,
                                                boot_image_read_fn read,
                                                void *context,
                                                boot_image_info_t *out);

/*
 * Fully validates a QuickLZ-compressed RBL image stored at offset 0 of a
 * partition: header, package CRC, per-block decompression, raw size/CRC.
 * IO errors are reported separately so callers can preserve restore requests.
 */
boot_image_status_t boot_image_validate_partition(const struct fal_partition *part,
                                                   size_t app_part_len,
                                                   const char *expected_prod_code,
                                                   boot_image_info_t *out);

#endif /* WIDETEMP_BOOTLOADER_BOOT_IMAGE_CHECK_H */
