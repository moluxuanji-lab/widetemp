/*
 * Copyright (c) 2025 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2025-04-17     moluxuanji   	1.0.0		first version
 */

#include <rtthread.h>
#include <rtdevice.h>
#include <dfs.h>

#include <fal.h>
#include <dirent.h>
#include <string.h>
#if defined(RT_KSERVICE_USING_STDLIB) && defined(RT_USING_NEWLIBC)
#include <strings.h>
#endif
#include <qboot.h>
#include "dev_led.h"

#ifndef DBG_ENABLE
#define DBG_ENABLE
#endif
#ifndef DBG_COLOR
#define DBG_COLOR
#endif

#define DBG_TAG "app_ota"
#define DBG_LVL DBG_LOG
#include <rtdbg.h>

#define DOWNLOAD_PART       QBOOT_DOWNLOAD_PART_NAME
#define FILE_BUFF_SIZE      (4*1024)
#define CPU_ID_BASE_ADDR    (u32*)(0x1FFF7A10)
#define FW_SCAN_DIR         UDISK_MOUNTPOINT"/app"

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

int __cpu_id_init()
{
    rt_memcpy(&cpu_id, CPU_ID_BASE_ADDR, sizeof(cpu_t));
    return 0;
}
INIT_BOARD_EXPORT(__cpu_id_init);

u32 GET_CPU_ID(u8 index)
{
    return index < 3 ? cpu_id.v.id[index] : 0;
}

u32 get_id_code(){
    return GET_CPU_ID(0)^GET_CPU_ID(1)^GET_CPU_ID(2);
}

static rt_err_t check_mount(){
    rt_device_t ret;
    
    ret = rt_device_find("ud0-0");
    if(ret != RT_NULL){
        return RT_EOK;
    }
    
    return RT_ERROR;
}

static rt_bool_t is_rbl_file(const char *filename)
{
    if(filename == RT_NULL) return RT_FALSE;
    
    size_t len = strlen(filename);
    if(len < 5) return RT_FALSE;
    
    const char *ext = filename + len - 4;
    return (rt_strcasecmp(ext, ".rbl") == 0);
}

static rt_err_t find_rbl_file(const char *dir_path, char *out_path, size_t out_size)
{
    DIR *dir;
    struct dirent *entry;
    rt_err_t ret = RT_ERROR;
    
    dir = opendir(dir_path);
    if(dir == RT_NULL){
        LOG_W("Cannot open dir: %s", dir_path);
        return RT_ERROR;
    }
    
    while((entry = readdir(dir)) != RT_NULL){
        if(entry->d_type != DT_REG) continue;
        
        if(is_rbl_file(entry->d_name)){
            rt_snprintf(out_path, out_size, "%s/%s", dir_path, entry->d_name);
            LOG_I("Found: %s", out_path);
            ret = RT_EOK;
            break;
        }
    }
    
    closedir(dir);
    return ret;
}

static rt_err_t fw_load(const char *fw_path)
{
    rt_err_t ret = RT_ERROR;
    const struct fal_partition *dl_part;
    long file_size;
    size_t offset = 0;
    size_t total_blocks;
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
    if (file_size <= 0 || fseek(f, 0, SEEK_SET) != 0)
    {
        LOG_E("Invalid firmware size or cannot rewind file");
        goto _exit;
    }

    dl_part = fal_partition_find(DOWNLOAD_PART);
    if (dl_part == RT_NULL)
    {
        LOG_E("Partition (%s) find error!", DOWNLOAD_PART);
        goto _exit;
    }
    if ((size_t)file_size > dl_part->len)
    {
        LOG_E("Firmware too large! File(%ld) > Partition(%lu)", file_size, (unsigned long)dl_part->len);
        goto _exit;
    }

    LOG_I("Firmware size: %ld bytes", file_size);
    total_blocks = ((size_t)file_size - 1) / FILE_BUFF_SIZE + 1;
    while (offset < (size_t)file_size)
    {
        size_t remaining = (size_t)file_size - offset;
        size_t requested = remaining > FILE_BUFF_SIZE ? FILE_BUFF_SIZE : remaining;
        size_t received = fread(file_buf, 1, requested, f);
        if (received != requested)
        {
            LOG_E("Firmware read failed at %lu: got %lu of %lu bytes",
                  (unsigned long)offset, (unsigned long)received, (unsigned long)requested);
            goto _exit;
        }

        /* Preserve the previous download if the first block cannot be read. */
        if (offset == 0 && fal_partition_erase(dl_part, 0, (size_t)file_size) < 0)
        {
            LOG_E("Partition (%s) erase error!", dl_part->name);
            goto _exit;
        }
        if (fal_partition_write(dl_part, offset, (uint8_t *)file_buf, requested) != (int)requested)
        {
            LOG_E("Partition (%s) write error at %lu!", dl_part->name, (unsigned long)offset);
            goto _exit;
        }
        rt_kprintf("\r[%lu/%lu] downloading...", (unsigned long)(offset / FILE_BUFF_SIZE + 1),
                   (unsigned long)total_blocks);
        offset += requested;
    }
    rt_kprintf("\n");
    ret = RT_EOK;

_exit:
    fclose(f);
    dev_led_close(LOAD_LED);
    return ret;
}

int fw_from_udisk(){
    char fw_path[64];
    
    if(check_mount() != RT_EOK){
        return 0;
    }
    
    LOG_I("Scanning %s for .rbl ...", FW_SCAN_DIR);
    
    if(find_rbl_file(FW_SCAN_DIR, fw_path, sizeof(fw_path)) != RT_EOK){
        LOG_W("No .rbl found in %s", FW_SCAN_DIR);
        return 0;
    }
    
    if(fw_load(fw_path) == RT_EOK){
        LOG_I("Firmware load OK: %s", fw_path);
    }
    else{
        LOG_E("Firmware load FAILED: %s", fw_path);
    }
    
    return 0;
}

int fw_copy_init(){
    qbt_hook_register(fw_from_udisk);
    return 0;
}
INIT_ENV_EXPORT(fw_copy_init);
