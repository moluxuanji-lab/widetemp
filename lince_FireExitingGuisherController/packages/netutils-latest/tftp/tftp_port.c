/*
 * Copyright (c) 2006-2022, RT-Thread Development Team
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Change Logs:
 * Date           Author       Notes
 * 2019-02-26     tyx          first implementation
 */

#include <rtthread.h>
#if RT_VER_NUM >= 0x40100
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#else
#include <dfs_posix.h>
#endif /* RT_VER_NUM >= 0x40100 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef RT_USING_NEWLIBC
#include <strings.h>
#endif
#include <dirent.h>
#include <fal.h>
#include <dfs.h>
#include "tftp.h"
#include "config.h"

#define DBG_TAG    "tftp"
#define DBG_LVL    DBG_INFO
#include <rtdbg.h>

#define FW_COPY_BUF_SIZE     4096            /* 搬运缓冲区大小 */
#define AUTO_REBOOT_DELAY    1000            /* 自动重启延时(ms) */

/*==========================================================================*/
/* 日志目录文件功能 */
/*==========================================================================*/
#define LOG_DIR_PATH         "/log"
#define LOG_INDEX_FILE       "/log/index.txt"
#define LOG_INDEX_BUF_SIZE   4096            /* 目录文件缓冲区大小 */

/* 虚拟文件句柄 */
typedef struct {
    char *buf;              /* 内容缓冲区 */
    rt_size_t size;         /* 内容大小 */
} vfile_handle_t;

static vfile_handle_t *g_vfile = RT_NULL;

/**
 * @brief 生成日志目录文件内容
 * @return 成功返回 RT_EOK
 */
static rt_err_t log_index_generate(void) {
    DIR *dir;
    struct dirent *entry;
    struct stat st;
    char filepath[128];
    char *buf;
    rt_size_t offset = 0;
    rt_size_t buf_size = LOG_INDEX_BUF_SIZE;
    
    /* 分配缓冲区 */
    buf = rt_malloc(buf_size);
    if (buf == RT_NULL) {
        LOG_E("Malloc index buffer failed!");
        return -RT_ENOMEM;
    }
    
    /* 打开目录 */
    dir = opendir(LOG_DIR_PATH);
    if (dir == RT_NULL) {
        LOG_E("Open log dir failed!");
        rt_free(buf);
        return -RT_ERROR;
    }
    
    /* 遍历目录 */
    while ((entry = readdir(dir)) != RT_NULL) {
        /* 跳过 . 和 .. */
        if (rt_strcmp(entry->d_name, ".") == 0 || 
            rt_strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        
        /* 跳过目录文件本身 */
        if (rt_strcmp(entry->d_name, "index.txt") == 0) {
            continue;
        }
        
        /* 获取文件信息 */
        rt_snprintf(filepath, sizeof(filepath), "%s/%s", LOG_DIR_PATH, entry->d_name);
        
        if (stat(filepath, &st) == 0) {
            /* 只列出普通文件 */
            if (S_ISREG(st.st_mode)) {
                /* 检查缓冲区剩余空间 */
                if (offset + 64 >= buf_size) {
                    LOG_W("Index buffer full, truncated");
                    break;
                }
                
                /* 只输出文件名 */
                offset += rt_snprintf(buf + offset, buf_size - offset,
                                      "%s\n", entry->d_name);
            }
        }
    }
    
    closedir(dir);
    
    /* 创建虚拟文件句柄 */
    if (g_vfile != RT_NULL) {
        if (g_vfile->buf) rt_free(g_vfile->buf);
        rt_free(g_vfile);
    }
    
    g_vfile = rt_malloc(sizeof(vfile_handle_t));
    if (g_vfile == RT_NULL) {
        rt_free(buf);
        return -RT_ENOMEM;
    }
    
    g_vfile->buf = buf;
    g_vfile->size = offset;
    
    LOG_I("Log index generated: %d bytes", (int)offset);
    
    return RT_EOK;
}

/**
 * @brief 检查是否为日志目录文件
 */
static rt_bool_t is_log_index_file(const char *fname) {
    const char *path = fname;
    
    /* 跳过开头斜杠 */
    while (*path == '/') path++;
    
    /* 检查路径 */
    if (rt_strcmp(path, "log/index.txt") == 0 ||
        rt_strcmp(fname, LOG_INDEX_FILE) == 0) {
        return RT_TRUE;
    }
    
    return RT_FALSE;
}

/*==========================================================================*/
/* 升级类型 */
/*==========================================================================*/
typedef enum {
    UPGRADE_TYPE_NONE = 0,
    UPGRADE_TYPE_APP,       /* /download -> UPGRADE_PART_NAME, 重启 */
    UPGRADE_TYPE_FACTORY,   /* /factory  -> FACTORY_PART_NAME, 不重启 */
} upgrade_type_t;

/* 升级任务参数 */
typedef struct {
    char filename[256];
    upgrade_type_t type;
} upgrade_param_t;

/* 记录当前传输的文件信息 */
static char g_current_filename[256] = {0};
static int  g_current_is_write = 0;
static int  g_current_is_vfile = 0;  /* 是否为虚拟文件 */

/*---------------- 判断升级类型 ----------------*/
static upgrade_type_t get_upgrade_type(const char *filename) {
    const char *ext;
    const char *path = filename;
    
    if (filename == RT_NULL)
        return UPGRADE_TYPE_NONE;
    
    /* 跳过开头的多余斜杠 */
    while (*path == '/')
        path++;
    
    /* 检查后缀 */
    ext = strrchr(filename, '.');
    if (ext == RT_NULL || strcasecmp(ext, ".rbl") != 0)
        return UPGRADE_TYPE_NONE;
    
    /* 检查路径（跳过开头斜杠后比较） */
    if (strncmp(path, "download/", 9) == 0)
        return UPGRADE_TYPE_APP;
    
    if (strncmp(path, "factory/", 8) == 0)
        return UPGRADE_TYPE_FACTORY;
    
    return UPGRADE_TYPE_NONE;
}

/*---------------- 固件搬运线程 ----------------*/
static void do_firmware_copy(void *param) {
    upgrade_param_t *upgrade = (upgrade_param_t *)param;
    const char *file_path = upgrade->filename;
    const char *part_name;
    rt_bool_t need_reboot;
    const struct fal_partition *part;
    int fd = -1;
    int offset = 0, len;
    uint8_t *buf = RT_NULL;
    uint8_t *verify_buf = RT_NULL;
    struct stat st;
    int ret = -1;

    rt_thread_mdelay(200);  /* 等待文件系统同步 */
    
    /* 根据类型选择分区 */
    if (upgrade->type == UPGRADE_TYPE_APP) {
        part_name = UPGRADE_PART_NAME;
        need_reboot = RT_TRUE;
        LOG_I("Mode: APP upgrade (will reboot)");
    } else if (upgrade->type == UPGRADE_TYPE_FACTORY) {
        part_name = FACTORY_PART_NAME;
        need_reboot = RT_FALSE;
        LOG_I("Mode: FACTORY upgrade (no reboot)");
    } else {
        LOG_E("Unknown upgrade type!");
        rt_free(upgrade);
        return;
    }
    
    /* 检查文件 */
    if (stat(file_path, &st) < 0) {
        LOG_E("File '%s' not found!", file_path);
        goto _exit;
    }

    LOG_I("File: %s (%d bytes)", file_path, (int)st.st_size);

    /* 查找分区 */
    part = fal_partition_find(part_name);
    if (part == RT_NULL) {
        LOG_E("Partition '%s' not found!", part_name);
        goto _exit;
    }

    LOG_I("Target partition: %s (%d bytes)", part->name, part->len);

    /* 检查大小 */
    if (st.st_size > part->len) {
        LOG_E("File too large! (%d > %d)", (int)st.st_size, part->len);
        goto _exit;
    }

    /* 分配缓冲区 */
    buf = rt_malloc(FW_COPY_BUF_SIZE);
    if (buf == RT_NULL) {
        LOG_E("Malloc buffer failed!");
        goto _exit;
    }

    /* 打开文件 */
    fd = open(file_path, O_RDONLY);
    if (fd < 0) {
        LOG_E("Open file failed!");
        goto _exit;
    }

    /* 擦除分区 */
    LOG_I("Erasing partition '%s'...", part_name);
    if (fal_partition_erase(part, 0, st.st_size) < 0) {
        LOG_E("Erase partition failed!");
        goto _exit;
    }
    LOG_I("Erase done.");

    /* 写入分区 */
    LOG_I("Writing to partition...");
    offset = 0;
    while ((len = read(fd, buf, FW_COPY_BUF_SIZE)) > 0) {
        if (fal_partition_write(part, offset, buf, len) < 0) {
            LOG_E("Write failed at offset %d!", offset);
            goto _exit;
        }
        offset += len;
        rt_kprintf("\r[%s] Progress: %d / %d (%d%%)", DBG_TAG, offset, (int)st.st_size,
                   offset * 100 / (int)st.st_size);
    }
    rt_kprintf("\n");
    
    /* 校验 */
    LOG_I("Verifying...");
    lseek(fd, 0, SEEK_SET);
    offset = 0;

    verify_buf = rt_malloc(FW_COPY_BUF_SIZE);
    if (verify_buf == RT_NULL) {
        LOG_W("Malloc verify buffer failed, skip verify.");
    } else {
        while ((len = read(fd, buf, FW_COPY_BUF_SIZE)) > 0) {
            fal_partition_read(part, offset, verify_buf, len);
            if (rt_memcmp(buf, verify_buf, len) != 0) {
                LOG_E("Verify failed at offset %d!", offset);
                goto _exit;
            }
            offset += len;
        }
        LOG_I("Verify passed.");
    }

    ret = 0;
    LOG_I("Success! Written %d bytes to '%s'", (int)st.st_size, part_name);

_exit:
    if (fd >= 0) close(fd);
    if (buf) rt_free(buf);
    if (verify_buf) rt_free(verify_buf);

    /* 删除临时文件 */
    if (ret == 0) {
        unlink(file_path);
        
        if (need_reboot) {
            LOG_I("========================================");
            LOG_I("APP firmware ready! System will reboot in %d seconds...", AUTO_REBOOT_DELAY / 1000);
            LOG_I("========================================");
            
            rt_thread_mdelay(AUTO_REBOOT_DELAY);
            
            rt_hw_cpu_reset();
        } else {
            LOG_I("========================================");
            LOG_I("FACTORY firmware updated successfully!");
            LOG_I("========================================");
        }
    }
    
    rt_free(upgrade);
}

/*---------------- 检查并触发自动处理 ----------------*/
static void check_auto_upgrade(const char *filename, int is_write) {
    upgrade_type_t type;
    upgrade_param_t *param;
    void (*thread_func)(void *);
    const char *thread_name;

    if (!is_write || filename == RT_NULL)
        return;

    type = get_upgrade_type(filename);
    if (type == UPGRADE_TYPE_NONE)
        return;

    LOG_I("============================================");
    if (type == UPGRADE_TYPE_APP) {
        LOG_I("APP firmware detected: %s", filename);
        LOG_I("Target partition: %s (will reboot)", UPGRADE_PART_NAME);
        thread_func = do_firmware_copy;
        thread_name = "fw_copy";
    } else if (type == UPGRADE_TYPE_FACTORY) {
        LOG_I("FACTORY firmware detected: %s", filename);
        LOG_I("Target partition: %s (no reboot)", FACTORY_PART_NAME);
        thread_func = do_firmware_copy;
        thread_name = "fw_copy";
    } else {
        return;
    }
    LOG_I("============================================");

    /* 分配参数结构 */
    param = rt_malloc(sizeof(upgrade_param_t));
    if (param == RT_NULL) {
        LOG_E("Malloc param failed!");
        return;
    }
    
    rt_strncpy(param->filename, filename, sizeof(param->filename) - 1);
    param->filename[sizeof(param->filename) - 1] = '\0';
    param->type = type;

    /* 启动处理线程 */
    rt_thread_t tid = rt_thread_create(thread_name, thread_func,
                                       (void *)param, 4096, 26, 10);
    if (tid) {
        rt_thread_startup(tid);
    } else {
        LOG_E("Create thread failed!");
        rt_free(param);
    }
}

/*==========================================================================*/
/* TFTP 文件操作接口 */
/*==========================================================================*/

/* Preserve existing legacy files without exposing the retired upload entry.
 * Use the same path normalization as DFS before checking the namespace. */
static rt_bool_t tftp_can_write(const char *filename)
{
    char *path = dfs_normalize_path(RT_NULL, filename);
    if (path == RT_NULL)
        return RT_FALSE;
    const rt_bool_t allowed = rt_strcmp(path, "/config") != 0 &&
                              rt_strncmp(path, "/config/", 8) != 0;
    rt_free(path);
    return allowed;
}

RT_WEAK void *tftp_file_open(const char *fname, const char *mode, int is_write)
{
    int fd = -1;

    if (!rt_strcmp(mode, "octet")) {
        if (is_write) {
            /* 写入操作 - 正常打开文件 */
            if (!tftp_can_write(fname))
                return RT_NULL;
            fd = open(fname, O_WRONLY | O_CREAT | O_TRUNC, 0);
            g_current_is_vfile = 0;
        } else {
            /* 读取操作 - 检查是否为日志目录文件 */
            if (is_log_index_file(fname)) {
                /* 动态生成目录文件 */
                if (log_index_generate() == RT_EOK) {
                    LOG_I("Serving virtual log index file");
                    g_current_is_vfile = 1;
                    
                    /* 记录文件信息 */
                    rt_strncpy(g_current_filename, fname, sizeof(g_current_filename) - 1);
                    g_current_filename[sizeof(g_current_filename) - 1] = '\0';
                    g_current_is_write = is_write;
                    
                    /* 返回虚拟文件句柄（使用特殊标记） */
                    return (void *)(-2);  /* 特殊句柄值 */
                } else {
                    LOG_E("Generate log index failed!");
                    return (void *)(-1);
                }
            } else {
                /* 普通文件 */
                fd = open(fname, O_RDONLY, 0);
                g_current_is_vfile = 0;
            }
        }
    } else {
        rt_kprintf("tftp: No support this mode(%s).", mode);
    }
    
    if (fd >= 0 || g_current_is_vfile) {
        /* 记录文件信息 */
        rt_strncpy(g_current_filename, fname, sizeof(g_current_filename) - 1);
        g_current_filename[sizeof(g_current_filename) - 1] = '\0';
        g_current_is_write = is_write;

        LOG_I("%s file: %s%s", 
              is_write ? "Receiving" : "Sending", 
              fname,
              g_current_is_vfile ? " (virtual)" : "");
    }

    return (void *)fd;
}

RT_WEAK int tftp_file_write(void *handle, int pos, void *buff, int len)
{
    int fd = (int)handle;

    /* 虚拟文件不支持写入 */
    if (fd == -2) {
        return -1;
    }

    return write(fd, buff, len);
}

RT_WEAK int tftp_file_read(void *handle, int pos, void *buff, int len)
{
    int fd = (int)handle;

    if (pos < 0 || len < 0)
        return -1;

    /* 重传会传入同一块的偏移量。 */
    if (fd == -2) {
        if (g_vfile == RT_NULL)
            return -1;
        if ((rt_size_t)pos >= g_vfile->size)
            return 0;

        rt_size_t remain = g_vfile->size - (rt_size_t)pos;
        rt_size_t copy_len = (rt_size_t)len < remain ? (rt_size_t)len : remain;
        if (copy_len > 0)
            rt_memcpy(buff, g_vfile->buf + pos, copy_len);
        return (int)copy_len;
    }

    if (lseek(fd, (off_t)pos, SEEK_SET) != (off_t)pos)
        return -1;
    return read(fd, buff, len);
}

RT_WEAK void tftp_file_close(void *handle)
{
    int fd = (int)handle;
    
    /* 虚拟文件关闭 */
    if (fd == -2) {
        if (g_vfile != RT_NULL) {
            if (g_vfile->buf) rt_free(g_vfile->buf);
            rt_free(g_vfile);
            g_vfile = RT_NULL;
        }
        LOG_I("Virtual file closed");
    }
    else if (fd >= 0) {
        close(fd);
    }
    
    /* 传输完成，检查是否需要自动处理 */
    if (g_current_filename[0] != '\0') {
        LOG_I("Transfer complete: %s", g_current_filename);
        
        /* 虚拟文件不触发升级处理 */
        if (!g_current_is_vfile) {
            check_auto_upgrade(g_current_filename, g_current_is_write);
        }

        /* 清空记录 */
        g_current_filename[0] = '\0';
        g_current_is_write = 0;
        g_current_is_vfile = 0;
    }
}

/*==========================================================================*/
/* TFTP 服务器初始化 */
/*==========================================================================*/

static struct tftp_server *server;

static void tftp_server_thread(void *param) {
    tftp_server_run((struct tftp_server *)param);
    server = RT_NULL;
}

int tftp_server_init(void) {
    char *path = "/";
    int port = 69;
    rt_thread_t tid;
    
    if (server != RT_NULL) {
        printf("tftp server is run");
        return 0;
    }
    server = tftp_server_create(path, port);
    tftp_server_write_set(server, 1);
    tid = rt_thread_create("tftps", tftp_server_thread, server, 2048, 12, 20);
    if (RT_NULL == tid) {
        return -1;
    }
    rt_thread_startup(tid);
    return 0;
}
INIT_APP_EXPORT(tftp_server_init);
