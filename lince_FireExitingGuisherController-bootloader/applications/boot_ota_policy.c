#include "boot_ota_policy.h"

#include <string.h>

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_le32(const uint8_t *p)
{
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static bool add_size_overflow(size_t a, size_t b, size_t *out)
{
    if (a > SIZE_MAX - b)
    {
        return true;
    }
    *out = a + b;
    return false;
}

static bool has_nul_terminator(const char *buf, size_t len)
{
    return memchr(buf, '\0', len) != NULL;
}

static char ascii_tolower(char ch)
{
    if (ch >= 'A' && ch <= 'Z')
    {
        return (char)(ch + ('a' - 'A'));
    }
    return ch;
}

uint32_t boot_ota_crc32_init(void)
{
    return 0xFFFFFFFFU;
}

uint32_t boot_ota_crc32_update(uint32_t state, const uint8_t *data, size_t len)
{
    size_t i;

    if (data == NULL)
    {
        return state;
    }

    for (i = 0; i < len; ++i)
    {
        uint32_t bit;
        state ^= (uint32_t)data[i];
        for (bit = 0; bit < 8U; ++bit)
        {
            if ((state & 1U) != 0U)
            {
                state = (state >> 1) ^ 0xEDB88320U;
            }
            else
            {
                state >>= 1;
            }
        }
    }
    return state;
}

uint32_t boot_ota_crc32_final(uint32_t state)
{
    return state ^ 0xFFFFFFFFU;
}

uint32_t boot_ota_crc32(const uint8_t *data, size_t len)
{
    return boot_ota_crc32_final(boot_ota_crc32_update(boot_ota_crc32_init(), data, len));
}

const char *boot_ota_status_str(boot_rbl_status_t status)
{
    switch (status)
    {
    case BOOT_RBL_OK:
        return "ok";
    case BOOT_RBL_ERR_SIZE:
        return "invalid RBL size";
    case BOOT_RBL_ERR_MAGIC:
        return "invalid RBL magic";
    case BOOT_RBL_ERR_HDR_CRC:
        return "invalid RBL header CRC-32";
    case BOOT_RBL_ERR_ALGO:
        return "unsupported RBL algorithm flags";
    case BOOT_RBL_ERR_PART_NAME:
        return "RBL target partition is not app";
    case BOOT_RBL_ERR_PROD_CODE:
        return "RBL product code mismatch";
    case BOOT_RBL_ERR_RAW_SIZE:
        return "RBL raw firmware size out of bounds";
    case BOOT_RBL_ERR_DL_SPACE:
        return "RBL exceeds download partition with release sign";
    case BOOT_RBL_ERR_PKG_CRC:
        return "invalid RBL payload CRC-32";
    default:
        return "unknown RBL error";
    }
}

bool boot_ota_rbl_erase_length(size_t image_size, size_t dl_part_len, size_t *out_erase_len)
{
    size_t align_mask = BOOT_RBL_RELEASE_SIGN_ALIGN - 1U;
    size_t aligned;
    size_t erase_len;

    if (out_erase_len == NULL || image_size <= BOOT_RBL_HEADER_SIZE)
    {
        return false;
    }

    if (image_size > (SIZE_MAX - align_mask - BOOT_RBL_RELEASE_SIGN_SIZE))
    {
        return false;
    }

    aligned = ((image_size + align_mask) / BOOT_RBL_RELEASE_SIGN_ALIGN) * BOOT_RBL_RELEASE_SIGN_ALIGN;
    erase_len = aligned + BOOT_RBL_RELEASE_SIGN_SIZE;
    if (erase_len > dl_part_len)
    {
        return false;
    }

    *out_erase_len = erase_len;
    return true;
}

boot_rbl_status_t boot_ota_validate_rbl_header(const uint8_t hdr_bytes[BOOT_RBL_HEADER_SIZE],
                                               size_t image_size,
                                               size_t app_part_len,
                                               size_t dl_part_len,
                                               const char *expected_prod_code,
                                               boot_rbl_header_t *out_hdr,
                                               size_t *out_erase_len)
{
    boot_rbl_header_t hdr;
    size_t total_size;
    size_t erase_len;

    if (hdr_bytes == NULL)
    {
        return BOOT_RBL_ERR_SIZE;
    }

    if (hdr_bytes[0] != 'R' || hdr_bytes[1] != 'B' ||
        hdr_bytes[2] != 'L' || hdr_bytes[3] != '\0')
    {
        return BOOT_RBL_ERR_MAGIC;
    }

    memset(&hdr, 0, sizeof(hdr));
    hdr.algo = read_le16(&hdr_bytes[4]);
    hdr.algo2 = read_le16(&hdr_bytes[6]);
    hdr.time_stamp = read_le32(&hdr_bytes[8]);
    memcpy(hdr.part_name, &hdr_bytes[12], sizeof(hdr.part_name));
    memcpy(hdr.fw_ver, &hdr_bytes[28], sizeof(hdr.fw_ver));
    memcpy(hdr.prod_code, &hdr_bytes[52], sizeof(hdr.prod_code));
    hdr.pkg_crc = read_le32(&hdr_bytes[76]);
    hdr.raw_crc = read_le32(&hdr_bytes[80]);
    hdr.raw_size = read_le32(&hdr_bytes[84]);
    hdr.pkg_size = read_le32(&hdr_bytes[88]);
    hdr.hdr_crc = read_le32(&hdr_bytes[92]);

    if (boot_ota_crc32(hdr_bytes, BOOT_RBL_CRC_OFFSET) != hdr.hdr_crc)
    {
        return BOOT_RBL_ERR_HDR_CRC;
    }

    if (hdr.algo != BOOT_RBL_ALGO_QUICKLZ || hdr.algo2 != BOOT_RBL_ALGO2_CRC)
    {
        return BOOT_RBL_ERR_ALGO;
    }

    if (!has_nul_terminator(hdr.part_name, sizeof(hdr.part_name)) ||
        strcmp(hdr.part_name, "app") != 0)
    {
        return BOOT_RBL_ERR_PART_NAME;
    }

    if (expected_prod_code != NULL)
    {
        if (!has_nul_terminator(hdr.prod_code, sizeof(hdr.prod_code)) ||
            strcmp(hdr.prod_code, expected_prod_code) != 0)
        {
            return BOOT_RBL_ERR_PROD_CODE;
        }
    }

    if (app_part_len <= BOOT_RBL_HEADER_SIZE ||
        hdr.raw_size == 0U ||
        (size_t)hdr.raw_size > (app_part_len - BOOT_RBL_HEADER_SIZE))
    {
        return BOOT_RBL_ERR_RAW_SIZE;
    }

    if (hdr.pkg_size == 0U || add_size_overflow(BOOT_RBL_HEADER_SIZE, (size_t)hdr.pkg_size, &total_size))
    {
        return BOOT_RBL_ERR_SIZE;
    }
    if (image_size != 0U && image_size != total_size)
    {
        return BOOT_RBL_ERR_SIZE;
    }

    if (!boot_ota_rbl_erase_length(total_size, dl_part_len, &erase_len))
    {
        return BOOT_RBL_ERR_DL_SPACE;
    }

    if (out_hdr != NULL)
    {
        *out_hdr = hdr;
    }
    if (out_erase_len != NULL)
    {
        *out_erase_len = erase_len;
    }
    return BOOT_RBL_OK;
}

boot_dl_audit_t boot_ota_audit_download_header(const uint8_t hdr_bytes[BOOT_RBL_HEADER_SIZE],
                                                 size_t app_part_len,
                                                 size_t dl_part_len,
                                                 const char *expected_prod_code,
                                                 boot_rbl_status_t *out_reason)
{
    boot_rbl_status_t st;

    if (hdr_bytes == NULL)
    {
        if (out_reason != NULL)
        {
            *out_reason = BOOT_RBL_ERR_SIZE;
        }
        return BOOT_DL_AUDIT_EMPTY_OR_NO_RBL;
    }

    if (hdr_bytes[0] != 'R' || hdr_bytes[1] != 'B' ||
        hdr_bytes[2] != 'L' || hdr_bytes[3] != '\0')
    {
        if (out_reason != NULL)
        {
            *out_reason = BOOT_RBL_ERR_MAGIC;
        }
        return BOOT_DL_AUDIT_EMPTY_OR_NO_RBL;
    }

    st = boot_ota_validate_rbl_header(hdr_bytes, 0U, app_part_len, dl_part_len,
                                      expected_prod_code, NULL, NULL);
    if (out_reason != NULL)
    {
        *out_reason = st;
    }
    return (st == BOOT_RBL_OK) ? BOOT_DL_AUDIT_VALID_APP : BOOT_DL_AUDIT_REJECT_ERASE;
}

bool boot_ota_is_rbl_filename(const char *name)
{
    size_t len;
    const char *ext;

    if (name == NULL)
    {
        return false;
    }

    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
    {
        return false;
    }

    len = strlen(name);
    if (len < 5U)
    {
        return false;
    }

    if (strchr(name, '/') != NULL || strchr(name, '\\') != NULL)
    {
        return false;
    }

    ext = name + len - 4U;
    return ext[0] == '.' &&
           ascii_tolower(ext[1]) == 'r' &&
           ascii_tolower(ext[2]) == 'b' &&
           ascii_tolower(ext[3]) == 'l';
}

bool boot_ota_is_better_rbl_candidate(const char *candidate, const char *current_best)
{
    if (!boot_ota_is_rbl_filename(candidate))
    {
        return false;
    }

    if (current_best == NULL || current_best[0] == '\0')
    {
        return true;
    }

    return strcmp(candidate, current_best) < 0;
}

bool boot_ota_format_done_path(const char *fw_path, char *out_path, size_t out_size)
{
    static const char suffix[] = ".done";
    size_t suffix_len = sizeof(suffix) - 1U;
    size_t path_len;

    if (fw_path == NULL || out_path == NULL || out_size == 0U)
    {
        return false;
    }

    if (out_size <= suffix_len)
    {
        return false;
    }

    path_len = strlen(fw_path);
    if (path_len == 0U || path_len > (out_size - 1U - suffix_len))
    {
        return false;
    }

    memcpy(out_path, fw_path, path_len);
    memcpy(out_path + path_len, suffix, suffix_len + 1U);
    return true;
}
