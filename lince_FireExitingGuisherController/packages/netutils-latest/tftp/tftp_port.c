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
#else
#include <dfs_posix.h>
#endif /* RT_VER_NUM >= 0x40100 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tftp.h"

RT_WEAK void *tftp_file_open(const char *fname, const char *mode, int is_write)
{
    int fd = -1;

    if (fname == RT_NULL || mode == RT_NULL)
    {
        return RT_NULL;
    }

    if (!rt_strcmp(mode, "octet"))
    {
        if (is_write)
        {
            fd = open(fname, O_WRONLY | O_CREAT | O_TRUNC, 0);
        }
        else
        {
            fd = open(fname, O_RDONLY, 0);
        }
    }
    else
    {
        rt_kprintf("tftp: No support this mode(%s).\n", mode);
    }

    if (fd < 0)
    {
        return RT_NULL;
    }

    return (void *)(intptr_t)(fd + 1);
}

RT_WEAK int tftp_file_write(void *handle, int pos, void *buff, int len)
{
    int fd;

    (void)pos;
    if (handle == RT_NULL)
    {
        return -1;
    }

    fd = (int)((intptr_t)handle - 1);
    return write(fd, buff, (size_t)len);
}

RT_WEAK int tftp_file_read(void *handle, int pos, void *buff, int len)
{
    int fd;

    if (handle == RT_NULL)
    {
        return -1;
    }

    fd = (int)((intptr_t)handle - 1);
    if (lseek(fd, (off_t)pos, SEEK_SET) != (off_t)pos)
    {
        return -1;
    }

    return read(fd, buff, (size_t)len);
}

RT_WEAK void tftp_file_close(void *handle)
{
    int fd;

    if (handle == RT_NULL)
    {
        return;
    }

    fd = (int)((intptr_t)handle - 1);
    close(fd);
}
