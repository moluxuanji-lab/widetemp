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
static const struct fal_partition * dl_part = RT_NULL;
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

static size_t get_file_size(FILE *f){
    fseek(f, 0, SEEK_END);
    size_t ret = ftell(f);
    rewind(f);
    return ret;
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

static rt_err_t fw_load(const char* fw_path){
    rt_err_t ret = RT_EOK;
    char* recv_partition = DOWNLOAD_PART;
    FILE *f = fopen(fw_path, "rd");
    if(f == NULL){
        LOG_E("Open file error!");
        ret = RT_ERROR;
        goto _exit;
    }
    dev_led_open(LOAD_LED);
    size_t fw_file_size = get_file_size(f);
    LOG_I("Firmware size: %d bytes", fw_file_size);
    if ((dl_part = fal_partition_find(recv_partition)) == RT_NULL)
    {
        LOG_E("Partition (%s) find error!", recv_partition);
        ret = RT_ERROR;
        goto _exit;
    }
    if(fw_file_size > dl_part->len){
        LOG_E("Firmware too large! File(%d) > Partition(%d)", fw_file_size, dl_part->len);
        ret = RT_ERROR;
        goto _exit;
    }
    if (fal_partition_erase(dl_part, 0, fw_file_size) < 0)
    {
        LOG_E("Partition (%s) erase error!", dl_part->name);
        ret = RT_ERROR;
        goto _exit;
    }
    int buff_block_len = fw_file_size / FILE_BUFF_SIZE;
    int buff_block_count = 0;
    size_t update_file_cur_size = 0;
    do{
        int read_size = fw_file_size > FILE_BUFF_SIZE ? FILE_BUFF_SIZE : fw_file_size;
        fread(file_buf, 1, read_size, f);
        if (fal_partition_write(dl_part, update_file_cur_size, (uint8_t*)file_buf, read_size) < 0)
        {
            LOG_E("Partition (%s) write error!", dl_part->name);
            ret = RT_ERROR;
            goto _exit;
        }
        update_file_cur_size += read_size;
        fw_file_size -= read_size;
        rt_kprintf("\r[%d/%d] downloading...", buff_block_count, buff_block_len);
        buff_block_count++;
    }while(fw_file_size != 0);
    rt_kprintf("\n");
    
_exit:
    if(f != NULL)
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
