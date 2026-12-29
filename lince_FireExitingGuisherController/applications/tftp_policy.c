// SPDX-License-Identifier: GPL-3.0-or-later

#include "tftp_policy.h"

#include <string.h>

typedef struct
{
    const char *prefix;
    size_t prefix_len;
    tftp_upgrade_target_t target;
} tftp_write_rule_t;

static char ascii_tolower(char c)
{
    if (c >= 'A' && c <= 'Z')
    {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static bool has_valid_rbl_filename(const char *leaf)
{
    size_t len;
    size_t i;

    if (leaf == NULL || leaf[0] == '\0' || leaf[0] == '.')
    {
        return false;
    }

    len = strlen(leaf);
    if (len <= 4U)
    {
        return false;
    }

    for (i = 0U; i < len; ++i)
    {
        unsigned char ch = (unsigned char)leaf[i];
        if (ch == '/' || ch == '\\' || ch < 0x20U || ch == 0x7FU)
        {
            return false;
        }
    }

    return leaf[len - 4U] == '.' &&
           ascii_tolower(leaf[len - 3U]) == 'r' &&
           ascii_tolower(leaf[len - 2U]) == 'b' &&
           ascii_tolower(leaf[len - 1U]) == 'l';
}

tftp_upgrade_target_t tftp_policy_classify_write(const char *norm_path)
{
    static const tftp_write_rule_t rules[] =
    {
        {"/download/", sizeof("/download/") - 1U, TFTP_UPGRADE_APP},
        {"/factory/",  sizeof("/factory/") - 1U,  TFTP_UPGRADE_FACTORY},
    };
    size_t i;

    if (norm_path == NULL)
    {
        return TFTP_UPGRADE_NONE;
    }

    for (i = 0U; i < sizeof(rules) / sizeof(rules[0]); ++i)
    {
        if (strncmp(norm_path, rules[i].prefix, rules[i].prefix_len) == 0)
        {
            if (has_valid_rbl_filename(norm_path + rules[i].prefix_len))
            {
                return rules[i].target;
            }
            return TFTP_UPGRADE_NONE;
        }
    }

    return TFTP_UPGRADE_NONE;
}

bool tftp_policy_is_log_index(const char *norm_path)
{
    if (norm_path == NULL)
    {
        return false;
    }
    return strcmp(norm_path, "/log/index.txt") == 0;
}

bool tftp_policy_requires_log_flush(bool is_write, const char *norm_path)
{
    return !is_write && norm_path != NULL && strncmp(norm_path, "/log/", 5U) == 0;
}

void tftp_write_tracker_init(tftp_write_tracker_t *tracker, uint32_t max_bytes)
{
    if (tracker == NULL)
    {
        return;
    }

    memset(tracker, 0, sizeof(*tracker));
    tracker->max_bytes = max_bytes;
}

bool tftp_write_tracker_can_accept(const tftp_write_tracker_t *tracker, int pos, int len)
{
    uint32_t u_pos;
    uint32_t u_len;

    if (tracker == NULL || tracker->write_failed || tracker->received_final_block)
    {
        return false;
    }

    if (pos < 0 || len < 0)
    {
        return false;
    }

    u_pos = (uint32_t)pos;
    u_len = (uint32_t)len;

    if (u_pos != tracker->bytes_written || u_len > TFTP_POLICY_DEFAULT_BLKSIZE)
    {
        return false;
    }

    if (u_len > tracker->max_bytes - tracker->bytes_written)
    {
        return false;
    }

    return true;
}

void tftp_write_tracker_commit(tftp_write_tracker_t *tracker, uint32_t len)
{
    if (tracker == NULL)
    {
        return;
    }

    tracker->bytes_written += len;
    tracker->received_final_block = (len < TFTP_POLICY_DEFAULT_BLKSIZE);
}

void tftp_write_tracker_mark_failed(tftp_write_tracker_t *tracker)
{
    if (tracker != NULL)
    {
        tracker->write_failed = true;
    }
}

bool tftp_write_tracker_is_complete(const tftp_write_tracker_t *tracker)
{
    if (tracker == NULL)
    {
        return false;
    }

    return !tracker->write_failed &&
           tracker->received_final_block &&
           tracker->bytes_written > 0U;
}

static uint16_t read_u16_le(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* Table matches RT-Thread crclib/src/crc32.c (0xEDB88320 reflected IEEE 802.3 CRC-32). */
static const uint32_t s_crc32_nibble_table[16] =
{
    0x00000000U, 0x1DB71064U, 0x3B6E20C8U, 0x26D930ACU,
    0x76DC4190U, 0x6B6B51F4U, 0x4DB26158U, 0x5005713CU,
    0xEDB88320U, 0xF00F9344U, 0xD6D6A3E8U, 0xCB61B38CU,
    0x9B64C2B0U, 0x86D3D2D4U, 0xA00AE278U, 0xBDBDF21CU,
};

uint32_t tftp_crc32_init(void)
{
    return 0xFFFFFFFFU;
}

uint32_t tftp_crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    size_t i;

    if (data == NULL)
    {
        return crc;
    }

    for (i = 0U; i < len; ++i)
    {
        crc ^= (uint32_t)data[i];
        crc = (crc >> 4) ^ s_crc32_nibble_table[crc & 0x0FU];
        crc = (crc >> 4) ^ s_crc32_nibble_table[crc & 0x0FU];
    }

    return crc;
}

uint32_t tftp_crc32_final(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFU;
}

uint32_t tftp_crc32_calc(const uint8_t *data, size_t len)
{
    return tftp_crc32_final(tftp_crc32_update(tftp_crc32_init(), data, len));
}

static bool has_nul_terminator(const uint8_t *buf, size_t len)
{
    size_t i;

    for (i = 0U; i < len; ++i)
    {
        if (buf[i] == 0U)
        {
            return true;
        }
    }
    return false;
}

static void parse_rbl_header(const uint8_t header_bytes[TFTP_RBL_HEADER_SIZE],
                             tftp_rbl_header_t *hdr)
{
    memset(hdr, 0, sizeof(*hdr));
    hdr->algo = read_u16_le(header_bytes + TFTP_RBL_OFF_ALGO);
    hdr->algo2 = read_u16_le(header_bytes + TFTP_RBL_OFF_ALGO2);
    hdr->time_stamp = read_u32_le(header_bytes + TFTP_RBL_OFF_TIME_STAMP);
    memcpy(hdr->part_name, header_bytes + TFTP_RBL_OFF_PART_NAME, sizeof(hdr->part_name));
    memcpy(hdr->fw_ver, header_bytes + TFTP_RBL_OFF_FW_VER, sizeof(hdr->fw_ver));
    memcpy(hdr->prod_code, header_bytes + TFTP_RBL_OFF_PROD_CODE, sizeof(hdr->prod_code));
    hdr->pkg_crc = read_u32_le(header_bytes + TFTP_RBL_OFF_PKG_CRC);
    hdr->raw_crc = read_u32_le(header_bytes + TFTP_RBL_OFF_RAW_CRC);
    hdr->raw_size = read_u32_le(header_bytes + TFTP_RBL_OFF_RAW_SIZE);
    hdr->pkg_size = read_u32_le(header_bytes + TFTP_RBL_OFF_PKG_SIZE);
    hdr->hdr_crc = read_u32_le(header_bytes + TFTP_RBL_OFF_HDR_CRC);
}

tftp_rbl_status_t tftp_rbl_validate_header(const uint8_t header_bytes[TFTP_RBL_HEADER_SIZE],
                                           const tftp_rbl_bounds_t *bounds,
                                           tftp_rbl_header_t *out_hdr)
{
    tftp_rbl_header_t hdr;
    uint32_t calc_hdr_crc;
    uint32_t erase_len;

    if (header_bytes == NULL || bounds == NULL ||
        bounds->expected_prod_code == NULL || bounds->expected_prod_code[0] == '\0')
    {
        return TFTP_RBL_ERR_ARG;
    }

    if (bounds->file_size < TFTP_RBL_HEADER_SIZE)
    {
        return TFTP_RBL_ERR_SIZE;
    }

    if (header_bytes[TFTP_RBL_OFF_TYPE + 0U] != (uint8_t)'R' ||
        header_bytes[TFTP_RBL_OFF_TYPE + 1U] != (uint8_t)'B' ||
        header_bytes[TFTP_RBL_OFF_TYPE + 2U] != (uint8_t)'L' ||
        header_bytes[TFTP_RBL_OFF_TYPE + 3U] != 0U)
    {
        return TFTP_RBL_ERR_MAGIC;
    }

    parse_rbl_header(header_bytes, &hdr);

    calc_hdr_crc = tftp_crc32_calc(header_bytes, TFTP_RBL_OFF_HDR_CRC);
    if (calc_hdr_crc != hdr.hdr_crc)
    {
        return TFTP_RBL_ERR_HDR_CRC;
    }

    /* Bootloader qboot.c enables QuickLZ compression without encryption. */
    if ((hdr.algo & TFTP_RBL_ALGO_CRYPT_MASK) != TFTP_RBL_ALGO_CRYPT_NONE ||
        (hdr.algo & TFTP_RBL_ALGO_CMPRS_MASK) != TFTP_RBL_ALGO_CMPRS_QUICKLZ)
    {
        return TFTP_RBL_ERR_ALGO;
    }

    if (!has_nul_terminator(header_bytes + TFTP_RBL_OFF_PART_NAME, sizeof(hdr.part_name)) ||
        strcmp(hdr.part_name, "app") != 0)
    {
        return TFTP_RBL_ERR_PART_NAME;
    }

    if (!has_nul_terminator(header_bytes + TFTP_RBL_OFF_PROD_CODE, sizeof(hdr.prod_code)) ||
        strcmp(hdr.prod_code, bounds->expected_prod_code) != 0)
    {
        return TFTP_RBL_ERR_PROD_CODE;
    }

    if (bounds->app_part_len <= TFTP_RBL_HEADER_SIZE ||
        hdr.raw_size == 0U ||
        hdr.raw_size > (bounds->app_part_len - TFTP_RBL_HEADER_SIZE))
    {
        return TFTP_RBL_ERR_RAW_SIZE;
    }

    if (hdr.pkg_size == 0U ||
        hdr.pkg_size != (bounds->file_size - TFTP_RBL_HEADER_SIZE))
    {
        return TFTP_RBL_ERR_PKG_SIZE;
    }

    erase_len = tftp_rbl_erase_length(bounds->file_size, bounds->target_part_len);
    if (erase_len == 0U)
    {
        return TFTP_RBL_ERR_PART_FIT;
    }

    hdr.fw_ver[sizeof(hdr.fw_ver) - 1U] = '\0';
    hdr.prod_code[sizeof(hdr.prod_code) - 1U] = '\0';

    if (out_hdr != NULL)
    {
        *out_hdr = hdr;
    }

    return TFTP_RBL_OK;
}

uint32_t tftp_rbl_erase_length(uint32_t file_size, uint32_t target_part_len)
{
    uint32_t aligned_end;
    uint32_t required;

    if (file_size < TFTP_RBL_HEADER_SIZE)
    {
        return 0U;
    }

    if (file_size > UINT32_MAX - (TFTP_RBL_RELEASE_SIGN_ALIGN - 1U) - TFTP_RBL_RELEASE_SIGN_SIZE)
    {
        return 0U;
    }

    aligned_end = (file_size + (TFTP_RBL_RELEASE_SIGN_ALIGN - 1U)) & ~(TFTP_RBL_RELEASE_SIGN_ALIGN - 1U);
    required = aligned_end + TFTP_RBL_RELEASE_SIGN_SIZE;
    if (required > target_part_len)
    {
        return 0U;
    }

    return required;
}

const char *tftp_rbl_status_str(tftp_rbl_status_t status)
{
    switch (status)
    {
    case TFTP_RBL_OK:
        return "ok";
    case TFTP_RBL_ERR_ARG:
        return "invalid argument";
    case TFTP_RBL_ERR_SIZE:
        return "file smaller than RBL header";
    case TFTP_RBL_ERR_MAGIC:
        return "invalid RBL magic";
    case TFTP_RBL_ERR_HDR_CRC:
        return "RBL header CRC mismatch";
    case TFTP_RBL_ERR_ALGO:
        return "unsupported RBL compression or encryption algorithm";
    case TFTP_RBL_ERR_PART_NAME:
        return "RBL part_name is not app";
    case TFTP_RBL_ERR_PROD_CODE:
        return "RBL product code mismatch";
    case TFTP_RBL_ERR_RAW_SIZE:
        return "RBL raw_size out of app partition bounds";
    case TFTP_RBL_ERR_PKG_SIZE:
        return "RBL pkg_size does not match file size";
    case TFTP_RBL_ERR_BODY_CRC:
        return "RBL body CRC mismatch";
    case TFTP_RBL_ERR_PART_FIT:
        return "RBL image exceeds target partition";
    default:
        return "unknown RBL error";
    }
}
