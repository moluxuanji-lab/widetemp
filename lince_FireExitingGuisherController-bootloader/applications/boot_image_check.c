// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot_image_check.h"

#include <string.h>

#ifdef BOOT_STATE_HOST_TEST
#include "boot_state_host.h"
#else
#include <fal.h>
#ifndef DBG_ENABLE
#define DBG_ENABLE
#endif
#ifndef DBG_COLOR
#define DBG_COLOR
#endif
#define DBG_TAG "bootimg"
#define DBG_LVL DBG_LOG
#include <rtdbg.h>
#endif

#include <qboot_quicklz.h>

#define BOOT_IMAGE_RAW_BLOCK_SIZE  4096U
#define BOOT_IMAGE_RAW_BUF_SIZE    (BOOT_IMAGE_RAW_BLOCK_SIZE + 512U)
#define BOOT_IMAGE_COMP_BUF_SIZE   (BOOT_IMAGE_RAW_BLOCK_SIZE + 512U)

static uint8_t boot_image_comp_buf[BOOT_IMAGE_COMP_BUF_SIZE];
static uint8_t boot_image_raw_buf[BOOT_IMAGE_RAW_BUF_SIZE];

static bool partition_read(void *context, size_t offset, uint8_t *buf, size_t size)
{
    const struct fal_partition *part = context;
    if (part == NULL || offset > UINT32_MAX || size > UINT32_MAX - offset ||
        offset > part->len || size > part->len - offset)
        return false;
    return fal_partition_read(part, (uint32_t)offset, buf, size) == (int)size;
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint32_t read_le_n(const uint8_t *p, size_t n)
{
    uint32_t value = 0U;
    size_t i;
    for (i = 0U; i < n; ++i)
        value |= (uint32_t)p[i] << (8U * i);
    return value;
}

/*
 * Parse the QuickLZ block header without touching the decompressor. Sizes are
 * little-endian (matching quicklz.c fast_write/fast_read on the target).
 */
static bool parse_quicklz_header(const uint8_t *block, size_t block_len,
                                 uint32_t *compressed_size, uint32_t *decoded_size)
{
    size_t n;
    if (block == NULL || block_len < 3U)
        return false;
    n = (block[0] & 2U) != 0U ? 4U : 1U;
    if (block_len < 1U + 2U * n)
        return false;
    if (compressed_size != NULL)
        *compressed_size = read_le_n(block + 1U, n);
    if (decoded_size != NULL)
        *decoded_size = read_le_n(block + 1U + n, n);
    return true;
}

const char *boot_image_status_str(boot_image_status_t status)
{
    switch (status) {
    case BOOT_IMAGE_OK:
        return "ok";
    case BOOT_IMAGE_ERR_IO:
        return "flash read failed";
    case BOOT_IMAGE_ERR_BOUNDS:
        return "image exceeds partition bounds";
    case BOOT_IMAGE_ERR_HEADER:
        return "invalid RBL header";
    case BOOT_IMAGE_ERR_PKG_CRC:
        return "invalid RBL payload CRC-32";
    case BOOT_IMAGE_ERR_BLOCK:
        return "invalid compressed block layout";
    case BOOT_IMAGE_ERR_DECOMPRESS:
        return "QuickLZ decompression failed";
    case BOOT_IMAGE_ERR_RAW_SIZE:
        return "decompressed size mismatch";
    case BOOT_IMAGE_ERR_RAW_CRC:
        return "decompressed raw CRC-32 mismatch";
    default:
        return "unknown image error";
    }
}

boot_image_status_t boot_image_validate_partition(const struct fal_partition *part,
                                                   size_t app_part_len,
                                                   const char *expected_prod_code,
                                                   boot_image_info_t *out)
{
    if (part == NULL)
        return BOOT_IMAGE_ERR_BOUNDS;
    return boot_image_validate_reader(0U, part->len, app_part_len,
                                      expected_prod_code,
                                      partition_read, (void *)part, out);
}

boot_image_status_t boot_image_validate_reader(size_t image_size,
                                                size_t image_capacity,
                                                size_t app_part_len,
                                                const char *expected_prod_code,
                                                boot_image_read_fn read,
                                                void *context,
                                                boot_image_info_t *out)
{
    boot_image_info_t info;
    boot_image_status_t result = BOOT_IMAGE_OK;
    boot_rbl_status_t hdr_status;
    uint8_t hdr_bytes[BOOT_RBL_HEADER_SIZE];
    uint32_t pkg_crc;
    uint32_t raw_crc;
    uint32_t total_raw = 0U;
    size_t erase_len = 0U;
    size_t pos = 0U;

    if (out != NULL)
        memset(out, 0, sizeof(*out));
    if (read == NULL || image_capacity < BOOT_RBL_HEADER_SIZE ||
        (image_size != 0U && image_size < BOOT_RBL_HEADER_SIZE))
        return BOOT_IMAGE_ERR_BOUNDS;
    memset(&info, 0, sizeof(info));
    if (!read(context, 0U, hdr_bytes, sizeof(hdr_bytes))) {
        LOG_E("image check: cannot read header");
        return BOOT_IMAGE_ERR_IO;
    }
    hdr_status = boot_ota_validate_rbl_header(hdr_bytes, image_size,
                                              app_part_len, image_capacity,
                                              expected_prod_code, &info.hdr,
                                              &erase_len);
    if (hdr_status != BOOT_RBL_OK) {
        LOG_E("image check: invalid header (%s)", boot_ota_status_str(hdr_status));
        return BOOT_IMAGE_ERR_HEADER;
    }
    info.total_size = (size_t)BOOT_RBL_HEADER_SIZE + (size_t)info.hdr.pkg_size;
    if (info.total_size > image_capacity ||
        info.total_size < (size_t)BOOT_RBL_HEADER_SIZE) {
        LOG_E("image check: image size %u exceeds capacity (%u)",
              (unsigned)info.total_size, (unsigned)image_capacity);
        return BOOT_IMAGE_ERR_BOUNDS;
    }

    pkg_crc = boot_ota_crc32_init();
    raw_crc = boot_ota_crc32_init();
    qbt_quicklz_state_init();

    while (pos < (size_t)info.hdr.pkg_size) {
        uint8_t block_hdr[4];
        uint32_t block_size;
        uint32_t declared_compressed;
        uint32_t decoded_size;
        uint32_t raw_len;
        size_t remaining = (size_t)info.hdr.pkg_size - pos;

        if (remaining < sizeof(block_hdr)) {
            LOG_E("image check: truncated block header at %u", (unsigned)pos);
            result = BOOT_IMAGE_ERR_BLOCK;
            goto done;
        }
        if (!read(context, BOOT_RBL_HEADER_SIZE + pos,
                  block_hdr, sizeof(block_hdr))) {
            LOG_E("image check: block header read failed at %u", (unsigned)pos);
            result = BOOT_IMAGE_ERR_IO;
            goto done;
        }
        pkg_crc = boot_ota_crc32_update(pkg_crc, block_hdr, sizeof(block_hdr));
        block_size = read_be32(block_hdr);
        pos += sizeof(block_hdr);
        remaining -= sizeof(block_hdr);

        if (block_size == 0U || block_size > BOOT_IMAGE_COMP_BUF_SIZE ||
            block_size > remaining) {
            LOG_E("image check: invalid compressed block size %u at %u",
                  (unsigned)block_size, (unsigned)pos);
            result = BOOT_IMAGE_ERR_BLOCK;
            goto done;
        }
        if (!read(context, BOOT_RBL_HEADER_SIZE + pos,
                  boot_image_comp_buf, block_size)) {
            LOG_E("image check: compressed block read failed at %u", (unsigned)pos);
            result = BOOT_IMAGE_ERR_IO;
            goto done;
        }
        pkg_crc = boot_ota_crc32_update(pkg_crc, boot_image_comp_buf, block_size);
        pos += block_size;

        if (!parse_quicklz_header(boot_image_comp_buf, block_size,
                                  &declared_compressed, &decoded_size) ||
            declared_compressed != block_size ||
            decoded_size == 0U || decoded_size > BOOT_IMAGE_RAW_BLOCK_SIZE) {
            LOG_E("image check: invalid QuickLZ block at %u (size=%u)",
                  (unsigned)(pos - block_size), (unsigned)block_size);
            result = BOOT_IMAGE_ERR_DECOMPRESS;
            goto done;
        }
        raw_len = qbt_quicklz_decompress(boot_image_raw_buf, boot_image_comp_buf);
        if (raw_len == 0U || raw_len != decoded_size ||
            raw_len > BOOT_IMAGE_RAW_BLOCK_SIZE) {
            LOG_E("image check: decompression failed at %u", (unsigned)(pos - block_size));
            result = BOOT_IMAGE_ERR_DECOMPRESS;
            goto done;
        }
        if (raw_len > info.hdr.raw_size ||
            total_raw > info.hdr.raw_size - raw_len) {
            result = BOOT_IMAGE_ERR_RAW_SIZE;
            goto done;
        }
        total_raw += raw_len;
        raw_crc = boot_ota_crc32_update(raw_crc, boot_image_raw_buf, raw_len);
    }

    if (boot_ota_crc32_final(pkg_crc) != info.hdr.pkg_crc) {
        LOG_E("image check: package CRC mismatch");
        result = BOOT_IMAGE_ERR_PKG_CRC;
        goto done;
    }
    if (total_raw != info.hdr.raw_size) {
        LOG_E("image check: raw size %u != header %u",
              (unsigned)total_raw, (unsigned)info.hdr.raw_size);
        result = BOOT_IMAGE_ERR_RAW_SIZE;
        goto done;
    }
    if (boot_ota_crc32_final(raw_crc) != info.hdr.raw_crc) {
        LOG_E("image check: raw CRC mismatch");
        result = BOOT_IMAGE_ERR_RAW_CRC;
        goto done;
    }

done:
    if (result == BOOT_IMAGE_OK && out != NULL)
        *out = info;
    return result;
}
