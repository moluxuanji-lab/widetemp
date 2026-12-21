/*
 * Copyright (c) 2025 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author           Version      Notes
 * 2025-04-17     moluxuanji       1.0.0        first version
 */

#include <rtthread.h>
#include <rtdevice.h>
#include <dfs.h>
#include <dfs_fs.h>

#include <fal.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#ifdef RT_USING_SFUD
#include <spi_flash_sfud.h>
#endif
#include <qboot.h>
#include "dev_led.h"
#include "boot_ota_policy.h"

#ifndef DBG_ENABLE
#define DBG_ENABLE
#endif
#ifndef DBG_COLOR
#define DBG_COLOR
#endif

#ifdef DBG_TAG
#undef DBG_TAG
#endif
#ifdef DBG_LVL
#undef DBG_LVL
#endif
#define DBG_TAG "app_ota"
#define DBG_LVL DBG_LOG
#include <rtdbg.h>

#define DOWNLOAD_PART               QBOOT_DOWNLOAD_PART_NAME
#define APP_PART                    QBOOT_APP_PART_NAME
#define FILE_BUFF_SIZE              (4*1024)
#define CPU_ID_BASE_ADDR            (u32*)(0x1FFF7A10)
#define UDISK_MOUNT_RETRY_MAX       8U
#define UDISK_MOUNT_RETRY_DELAY_MS  250U

#ifdef QBOOT_USING_PRODUCT_CODE
#define EXPECTED_PROD_CODE          QBOOT_PRODUCT_CODE
#else
#define EXPECTED_PROD_CODE          NULL
#endif

extern void qbt_jump_to_app(void);

typedef struct cpu_info
{
    union
    {
        u8 byte[12];
        u32 id[3];
    } v;
}cpu_t;

static char file_buf[FILE_BUFF_SIZE] = {0};
static cpu_t cpu_id;

int __cpu_id_init(void)
{
    rt_memcpy(&cpu_id, CPU_ID_BASE_ADDR, sizeof(cpu_t));
    return 0;
}
INIT_BOARD_EXPORT(__cpu_id_init);

u32 GET_CPU_ID(u8 index)
{
    return index < 3 ? cpu_id.v.id[index] : 0;
}

u32 get_id_code(void)
{
    return GET_CPU_ID(0)^GET_CPU_ID(1)^GET_CPU_ID(2);
}

static const char *fw_scan_dir(void)
{
    return (strcmp(UDISK_MOUNTPOINT, "/") == 0) ? "/app" : UDISK_MOUNTPOINT "/app";
}

static rt_err_t check_mount(void)
{
    rt_device_t disk;
    struct dfs_filesystem *fs;

    disk = rt_device_find("ud0-0");
    if (disk == RT_NULL)
    {
        disk = rt_device_find("udisk0");
    }
    if (disk == RT_NULL)
    {
        return RT_ERROR;
    }

    fs = dfs_filesystem_lookup(UDISK_MOUNTPOINT);
    return (fs != RT_NULL && fs->dev_id == disk) ? RT_EOK : RT_ERROR;
}

static rt_err_t wait_for_udisk_mount(void)
{
    rt_uint32_t attempt;

    if (check_mount() == RT_EOK)
    {
        return RT_EOK;
    }

    for (attempt = 0; attempt < UDISK_MOUNT_RETRY_MAX; ++attempt)
    {
        rt_thread_mdelay(UDISK_MOUNT_RETRY_DELAY_MS);
        if (check_mount() == RT_EOK)
        {
            return RT_EOK;
        }
    }

    return RT_ERROR;
}

static rt_err_t find_rbl_file(const char *dir_path, char *out_path, size_t out_size)
{
    DIR *dir;
    struct dirent *entry;
    static char best_name[128];
    size_t match_count = 0;
    size_t dir_len;

    if (dir_path == RT_NULL || out_path == RT_NULL || out_size == 0U)
    {
        return RT_ERROR;
    }

    best_name[0] = '\0';
    dir_len = strlen(dir_path);

    dir = opendir(dir_path);
    if (dir == RT_NULL)
    {
        LOG_W("Cannot open dir: %s", dir_path);
        return RT_ERROR;
    }

    while ((entry = readdir(dir)) != RT_NULL)
    {
        size_t name_len;
        size_t needed;

        if (entry->d_type != DT_REG)
        {
            continue;
        }
        if (!boot_ota_is_rbl_filename(entry->d_name))
        {
            continue;
        }

        name_len = strlen(entry->d_name);
        if (name_len >= sizeof(best_name))
        {
            LOG_W("Skipping overly long RBL filename: %s", entry->d_name);
            continue;
        }

        /* Reserve space for "<dir>/<name>.done\0". */
        needed = dir_len + 1U + name_len + 5U + 1U;
        if (needed > out_size)
        {
            LOG_W("Skipping RBL path exceeding buffer: %s/%s", dir_path, entry->d_name);
            continue;
        }

        ++match_count;
        if (boot_ota_is_better_rbl_candidate(entry->d_name, best_name))
        {
            rt_strncpy(best_name, entry->d_name, sizeof(best_name) - 1U);
            best_name[sizeof(best_name) - 1U] = '\0';
        }
    }

    closedir(dir);

    if (best_name[0] == '\0')
    {
        return RT_ERROR;
    }

    rt_snprintf(out_path, out_size, "%s/%s", dir_path, best_name);
    if (match_count > 1U)
    {
        LOG_W("Found %lu .rbl files in %s; selecting first lexicographically: %s",
              (unsigned long)match_count, dir_path, out_path);
    }
    else
    {
        LOG_I("Found: %s", out_path);
    }
    return RT_EOK;
}

static rt_bool_t is_nor_flash_ready(void)
{
    const struct fal_partition *dl_part;
    const struct fal_partition *app_part;
    uint8_t probe[4];

#ifdef RT_USING_SFUD
    {
        sfud_flash_t sfud = rt_sfud_flash_find_by_dev_name(FAL_USING_NOR_FLASH_DEV_NAME);
        if (sfud == RT_NULL || !sfud->init_ok)
        {
            return RT_FALSE;
        }
    }
#endif

    dl_part = fal_partition_find(DOWNLOAD_PART);
    app_part = fal_partition_find(APP_PART);
    if (dl_part == RT_NULL || app_part == RT_NULL)
    {
        return RT_FALSE;
    }

    if (fal_partition_read(dl_part, 0, probe, sizeof(probe)) != (int)sizeof(probe))
    {
        return RT_FALSE;
    }

    return RT_TRUE;
}

static void mark_rbl_file_done(const char *fw_path, char *done_path, size_t done_size)
{
    if (!boot_ota_format_done_path(fw_path, done_path, done_size))
    {
        LOG_W("Cannot format .done path for %s; remove USB disk to prevent re-flashing", fw_path);
        return;
    }

    (void)unlink(done_path);
    if (rename(fw_path, done_path) == 0)
    {
        LOG_I("Marked firmware consumed: %s", done_path);
    }
    else
    {
        LOG_W("Failed to rename %s -> %s; remove USB disk to prevent re-flashing",
              fw_path, done_path);
    }
}

static void audit_download_partition(void)
{
    const struct fal_partition *dl_part;
    const struct fal_partition *app_part;
    uint8_t hdr_buf[BOOT_RBL_HEADER_SIZE];
    boot_rbl_status_t reason = BOOT_RBL_OK;
    boot_dl_audit_t verdict;

    dl_part = fal_partition_find(DOWNLOAD_PART);
    app_part = fal_partition_find(APP_PART);
    if (dl_part == RT_NULL || app_part == RT_NULL)
    {
        LOG_E("Audit skipped: partition lookup failed");
        return;
    }

    if (fal_partition_read(dl_part, 0, hdr_buf, sizeof(hdr_buf)) != (int)sizeof(hdr_buf))
    {
        LOG_E("Audit failed: cannot read %s header", DOWNLOAD_PART);
        return;
    }

    verdict = boot_ota_audit_download_header(hdr_buf, app_part->len, dl_part->len,
                                             EXPECTED_PROD_CODE, &reason);
    if (verdict == BOOT_DL_AUDIT_REJECT_ERASE)
    {
        size_t clear_len = dl_part->len < BOOT_NOR_ERASE_SECTOR_SIZE
                         ? dl_part->len : BOOT_NOR_ERASE_SECTOR_SIZE;
        LOG_E("Rejecting %s partition image (%s); clearing first %lu bytes",
              DOWNLOAD_PART, boot_ota_status_str(reason), (unsigned long)clear_len);
        if (fal_partition_erase(dl_part, 0, clear_len) < 0)
        {
            LOG_E("Failed to clear rejected %s header!", DOWNLOAD_PART);
        }
    }
}

static rt_err_t fw_load(const char *fw_path)
{
    rt_err_t ret = RT_ERROR;
    const struct fal_partition *dl_part = RT_NULL;
    const struct fal_partition *app_part;
    uint8_t hdr_buf[BOOT_RBL_HEADER_SIZE];
    boot_rbl_header_t hdr;
    boot_rbl_status_t status;
    size_t erase_len = 0;
    uint32_t crc_state;
    long file_size;
    size_t offset = 0;
    size_t remaining;
    size_t total_blocks;
    rt_bool_t erased = RT_FALSE;
    FILE *f = fopen(fw_path, "rb");

    if (f == NULL)
    {
        LOG_E("Open file error!");
        return RT_ERROR;
    }
    dev_led_open(LOAD_LED);

    if (fseek(f, 0, SEEK_END) != 0)
    {
        LOG_E("Cannot seek to end of firmware file");
        goto _exit;
    }
    file_size = ftell(f);
    if (file_size <= (long)BOOT_RBL_HEADER_SIZE || fseek(f, 0, SEEK_SET) != 0)
    {
        LOG_E("Invalid firmware size or cannot rewind file");
        goto _exit;
    }

    dl_part = fal_partition_find(DOWNLOAD_PART);
    app_part = fal_partition_find(APP_PART);
    if (dl_part == RT_NULL || app_part == RT_NULL)
    {
        LOG_E("Partition find error (%s/%s)!", DOWNLOAD_PART, APP_PART);
        goto _exit;
    }

    /* Pass 1: validate RBL header and full payload CRC-32 before erasing flash. */
    if (fread(hdr_buf, 1, sizeof(hdr_buf), f) != sizeof(hdr_buf))
    {
        LOG_E("Cannot read RBL header");
        goto _exit;
    }
    status = boot_ota_validate_rbl_header(hdr_buf, (size_t)file_size,
                                          app_part->len, dl_part->len,
                                          EXPECTED_PROD_CODE, &hdr, &erase_len);
    if (status != BOOT_RBL_OK)
    {
        LOG_E("Rejected firmware (%s)", boot_ota_status_str(status));
        goto _exit;
    }

    crc_state = boot_ota_crc32_init();
    remaining = (size_t)hdr.pkg_size;
    while (remaining > 0U)
    {
        size_t requested = remaining > FILE_BUFF_SIZE ? FILE_BUFF_SIZE : remaining;
        size_t received = fread(file_buf, 1, requested, f);
        if (received != requested)
        {
            LOG_E("Firmware verify read failed: got %lu of %lu bytes",
                  (unsigned long)received, (unsigned long)requested);
            goto _exit;
        }
        crc_state = boot_ota_crc32_update(crc_state, (const uint8_t *)file_buf, requested);
        remaining -= requested;
    }
    if (boot_ota_crc32_final(crc_state) != hdr.pkg_crc)
    {
        LOG_E("Rejected firmware (%s)", boot_ota_status_str(BOOT_RBL_ERR_PKG_CRC));
        goto _exit;
    }
    if (fseek(f, 0, SEEK_SET) != 0)
    {
        LOG_E("Cannot rewind firmware file after verify");
        goto _exit;
    }

    /* Pass 2: erase covering QBoot release sign word and write verified image. */
    LOG_I("Firmware size: %ld bytes (erase: %lu bytes)", file_size, (unsigned long)erase_len);
    total_blocks = ((size_t)file_size - 1U) / FILE_BUFF_SIZE + 1U;
    while (offset < (size_t)file_size)
    {
        size_t left = (size_t)file_size - offset;
        size_t requested = left > FILE_BUFF_SIZE ? FILE_BUFF_SIZE : left;
        size_t received = fread(file_buf, 1, requested, f);
        if (received != requested)
        {
            LOG_E("Firmware read failed at %lu: got %lu of %lu bytes",
                  (unsigned long)offset, (unsigned long)received, (unsigned long)requested);
            goto _exit;
        }

        /* Preserve the previous download if the first block cannot be read. */
        if (offset == 0U)
        {
            if (fal_partition_erase(dl_part, 0, erase_len) < 0)
            {
                LOG_E("Partition (%s) erase error!", dl_part->name);
                goto _exit;
            }
            erased = RT_TRUE;
        }
        if (fal_partition_write(dl_part, offset, (uint8_t *)file_buf, requested) != (int)requested)
        {
            LOG_E("Partition (%s) write error at %lu!", dl_part->name, (unsigned long)offset);
            goto _exit;
        }
        rt_kprintf("\r[%lu/%lu] downloading...", (unsigned long)(offset / FILE_BUFF_SIZE + 1U),
                   (unsigned long)total_blocks);
        offset += requested;
    }
    rt_kprintf("\n");
    ret = RT_EOK;

_exit:
    if (ret != RT_EOK && erased && dl_part != RT_NULL)
    {
        size_t clear_len = dl_part->len < BOOT_NOR_ERASE_SECTOR_SIZE
                         ? dl_part->len : BOOT_NOR_ERASE_SECTOR_SIZE;
        (void)fal_partition_erase(dl_part, 0, clear_len);
    }
    fclose(f);
    dev_led_close(LOAD_LED);
    return ret;
}

int fw_from_udisk(void)
{
    static char fw_path[128];
    static char done_path[136];
    const char *scan_dir;

    if (!is_nor_flash_ready())
    {
        LOG_W("External NOR flash (%s) unavailable; jumping directly to app",
              FAL_USING_NOR_FLASH_DEV_NAME);
        qbt_jump_to_app();
        return 0;
    }

    if (wait_for_udisk_mount() == RT_EOK)
    {
        scan_dir = fw_scan_dir();
        LOG_I("Scanning %s for .rbl ...", scan_dir);

        if (find_rbl_file(scan_dir, fw_path, sizeof(fw_path)) != RT_EOK)
        {
            LOG_W("No .rbl found in %s", scan_dir);
        }
        else if (fw_load(fw_path) == RT_EOK)
        {
            LOG_I("Firmware load OK: %s", fw_path);
            mark_rbl_file_done(fw_path, done_path, sizeof(done_path));
        }
        else
        {
            LOG_E("Firmware load FAILED: %s", fw_path);
        }
    }

    audit_download_partition();
    return 0;
}

int fw_copy_init(void)
{
    qbt_hook_register(fw_from_udisk);
    return 0;
}
INIT_ENV_EXPORT(fw_copy_init);
