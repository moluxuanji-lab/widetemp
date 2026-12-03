/*
 * Copyright (c) 2006-2021, RT-Thread Development Team
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Change Logs:
 * Date           Author       Notes
 * 2018-12-13     balanceTWK   add sdcard port file
 * 2021-05-10     Meco Man     fix a bug that cannot use fatfs in the main thread at starting up
 * 2021-07-28     Meco Man     implement romfs as the root filesystem
 */

#include <rtthread.h>
#include <dfs_fs.h>
#include <dfs_file.h>

#if DFS_FILESYSTEMS_MAX < 4
#error "Please define DFS_FILESYSTEMS_MAX more than 4"
#endif
#if DFS_FILESYSTEM_TYPES_MAX < 4
#error "Please define DFS_FILESYSTEM_TYPES_MAX more than 4"
#endif

#define DBG_TAG "drv_filesystem"
#define DBG_LVL DBG_INFO
#include <rtdbg.h>

#ifdef BSP_USING_SPI_FLASH_LITTLEFS
#include <fal.h>

static int check_and_create_directory(const char *dir_path)
{
    struct stat st;
    int ret;
    int err; // 用于存储 RT-Thread 的错误码

    // 1. 尝试获取目录状态
    ret = stat(dir_path, &st);

    if (ret == 0) // stat 成功，文件或目录存在
    {
        // 检查是否是目录
        if (S_ISDIR(st.st_mode))
        {
            // rt_kprintf("Directory '%s' already exists.\r\n", dir_path); // 目录已存在，可以根据需要选择是否打印
            return 0; // 目录已存在且是目录，成功
        }
        else
        {
            // 存在同名文件或其他类型，但不是目录
            rt_kprintf("Error: '%s' exists but is not a directory.\r\n", dir_path);
            return -1; // 失败
        }
    }
    else // stat 失败，文件或目录不存在，或者发生其他错误
    {
        err = rt_get_errno(); // 获取 RT-Thread 的错误码

        // 检查错误码是否表示文件或目录不存在 (RT-Thread VFS 中的 ENOENT 通常是负值)
        if (err == -ENOENT)
        {
            rt_kprintf("Directory '%s' does not exist. Creating...\r\n", dir_path);

            // 2. 创建目录
            // 0777 表示所有者、组、其他人都有读、写、执行权限
            ret = mkdir(dir_path, 0x777);
            if (ret == 0) // 创建成功
            {
                rt_kprintf("Directory '%s' created successfully.\r\n", dir_path);
                return 0; // 创建成功
            }
            else // 创建失败
            {
                // 获取 mkdir 失败后的错误码
                err = rt_get_errno();
                rt_kprintf("Error creating directory '%s', errno %d\r\n", dir_path, err);
                // 注意：strerror(errno) 可能在 RT-Thread 中不可用或映射不正确
                return -1; // 创建失败
            }
        }
        else
        {
            // 其他 stat 错误 (例如权限问题等)
            rt_kprintf("Error checking directory '%s', errno %d\r\n", dir_path, err);
            return -1; // 检查失败
        }
    }
}

static int filesystem_mount(void)
{
    struct rt_device *mtd_dev = RT_NULL;
    
    mtd_dev = fal_mtd_nor_device_create(FILE_PART_NAME);
    if (!mtd_dev)
    {
        LOG_E("Can't create a mtd device on '%s' partition.", FILE_PART_NAME);
        return -RT_ERROR;
    }

    if(RT_EOK==dfs_mount(FILE_PART_NAME, "/", "lfs", 0, 0))
    {
        LOG_I("spi flash mount to '/'success");
    }
    else
    {
        dfs_mkfs("lfs", FILE_PART_NAME);
        if(RT_EOK==dfs_mount(FILE_PART_NAME, "/", "lfs", 0, 0))
        {
            LOG_I("spi flash mount to '/' success.");
        }
        else
        {
            LOG_E("spi flash to mount to '/' failed.");
            return -RT_ERROR;
        }
    }
    
    if(check_and_create_directory("/usb") == -1){
        return -RT_ERROR;
    }
    
    if(check_and_create_directory("/log") == -1){
        return -RT_ERROR;
    }
    
    if(check_and_create_directory("/download") == -1){
        return -RT_ERROR;
    }
    
    if(check_and_create_directory("/factory") == -1){
        return -RT_ERROR;
    }
    
    if(check_and_create_directory("/config") == -1){
        return -RT_ERROR;
    }
    return RT_EOK;
}
INIT_ENV_EXPORT(filesystem_mount);
#endif /* BSP_USING_SPI_FLASH_LITTLEFS */

