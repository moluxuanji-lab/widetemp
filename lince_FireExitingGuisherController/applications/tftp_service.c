// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Application TFTP service integration:
 *  - Overrides weak netutils tftp_file_* callbacks with per-session handles
 *  - Scopes write whitelist, virtual /log/index.txt, and OTA policy to tftps server thread
 *  - Enforces strict write whitelist (/download/<name>.rbl, /factory/<name>.rbl)
 *  - Discards incomplete uploads and validates QuickLZ QBoot RBL header/CRC/product code before Flash erase
 *  - Runs TFTP server at low priority (config.h) so maintenance I/O never preempts control AOs
 */

#include <rtthread.h>
#include <rthw.h>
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
#include <dirent.h>
#include <fal.h>
#include <dfs.h>
#include "app.h"
#include "config.h"
#include "tftp.h"
#include "tftp_policy.h"
#include "paras_internal.h"

#define DBG_TAG    "tftp"
#define DBG_LVL    DBG_INFO
#include <rtdbg.h>

#define LOG_DIR_PATH                     "/log"
#define LOG_INDEX_BUF_SIZE               4096U
#define TFTP_SESSION_PATH_MAX            256U
#define TFTP_APP_PART_NAME               "app"

typedef struct
{
    rt_bool_t is_server_session;
    rt_bool_t is_write;
    rt_bool_t is_vfile;
    int fd;
    char *vbuf;
    rt_size_t vsize;
    char path[TFTP_SESSION_PATH_MAX];
    tftp_upgrade_target_t target;
    tftp_write_tracker_t tracker;
} tftp_session_t;

typedef struct
{
    const char *part_name;
    const char *label;
    rt_bool_t need_reboot;
} tftp_target_spec_t;

typedef struct
{
    char filename[TFTP_SESSION_PATH_MAX];
    tftp_upgrade_target_t target;
} upgrade_param_t;

typedef int (*chunk_handler_fn)(uint32_t offset, const uint8_t *chunk, rt_size_t len, void *ctx);

typedef struct
{
    const struct fal_partition *part;
    uint32_t total_size;
    uint8_t *verify_buf;
} flash_stage_ctx_t;

static struct tftp_server *g_tftp_server = RT_NULL;
static rt_thread_t g_tftp_server_thread = RT_NULL;
static rt_bool_t g_write_in_progress = RT_FALSE;
static rt_bool_t g_upgrade_in_progress = RT_FALSE;

static const tftp_target_spec_t *get_target_spec(tftp_upgrade_target_t target)
{
    static const tftp_target_spec_t app_spec = {
        UPGRADE_PART_NAME, "APP firmware (will reboot)", RT_TRUE
    };
    static const tftp_target_spec_t factory_spec = {
        FACTORY_PART_NAME, "FACTORY firmware (no reboot)", RT_FALSE
    };

    switch (target)
    {
    case TFTP_UPGRADE_APP:
        return &app_spec;
    case TFTP_UPGRADE_FACTORY:
        return &factory_spec;
    default:
        return RT_NULL;
    }
}

static rt_bool_t is_tftp_server_context(void)
{
    return (g_tftp_server_thread != RT_NULL && rt_thread_self() == g_tftp_server_thread)
           ? RT_TRUE
           : RT_FALSE;
}

bool tftp_storage_busy(void)
{
    return g_write_in_progress || g_upgrade_in_progress;
}

static rt_bool_t acquire_write_slot(void)
{
    rt_bool_t acquired = RT_FALSE;

    rt_enter_critical();
    if (!paras_reboot_pending() && !g_write_in_progress && !g_upgrade_in_progress)
    {
        g_write_in_progress = RT_TRUE;
        acquired = RT_TRUE;
    }
    rt_exit_critical();

    return acquired;
}

static void release_write_slot(void)
{
    rt_enter_critical();
    g_write_in_progress = RT_FALSE;
    rt_exit_critical();
}

static void promote_write_to_upgrade_slot(void)
{
    rt_enter_critical();
    g_write_in_progress = RT_FALSE;
    g_upgrade_in_progress = RT_TRUE;
    rt_exit_critical();
}

static void release_upgrade_slot(void)
{
    rt_enter_critical();
    g_upgrade_in_progress = RT_FALSE;
    rt_exit_critical();
}

/*==========================================================================*/
/* Virtual /log/index.txt generator (per-session buffer)                    */
/*==========================================================================*/

static rt_err_t log_index_generate(char **out_buf, rt_size_t *out_size)
{
    DIR *dir;
    struct dirent *entry;
    struct stat st;
    char filepath[128];
    char *buf;
    rt_size_t offset = 0U;
    rt_size_t buf_size = LOG_INDEX_BUF_SIZE;

    if (out_buf == RT_NULL || out_size == RT_NULL)
    {
        return -RT_EINVAL;
    }

    buf = (char *)rt_malloc(buf_size);
    if (buf == RT_NULL)
    {
        LOG_E("Malloc index buffer failed!");
        return -RT_ENOMEM;
    }

    dir = opendir(LOG_DIR_PATH);
    if (dir == RT_NULL)
    {
        LOG_E("Open log dir failed!");
        rt_free(buf);
        return -RT_ERROR;
    }

    while ((entry = readdir(dir)) != RT_NULL)
    {
        int path_len;
        int written;

        if (rt_strcmp(entry->d_name, ".") == 0 ||
            rt_strcmp(entry->d_name, "..") == 0 ||
            rt_strcmp(entry->d_name, "index.txt") == 0)
        {
            continue;
        }

        path_len = rt_snprintf(filepath, sizeof(filepath), "%s/%s", LOG_DIR_PATH, entry->d_name);
        if (path_len < 0 || (rt_size_t)path_len >= sizeof(filepath))
        {
            continue;
        }

        if (stat(filepath, &st) == 0 && S_ISREG(st.st_mode))
        {
            rt_size_t remain = buf_size - offset;
            /* Keep the plain name for legacy clients. The following
             * comment carries its snapshot length in decimal bytes.
             * Reserve space for a 32-bit length, both LFs and NUL. */
            if (remain < rt_strlen(entry->d_name) + sizeof("\n#size 4294967295\n"))
            {
                LOG_W("Index buffer full, truncated");
                break;
            }

            written = rt_snprintf(buf + offset, remain, "%s\n#size %lu\n",
                                  entry->d_name, (unsigned long)st.st_size);
            if (written < 0 || (rt_size_t)written >= remain)
            {
                buf[offset] = '\0';
                LOG_W("Index buffer full, truncated");
                break;
            }
            offset += (rt_size_t)written;
        }
    }

    closedir(dir);

    *out_buf = buf;
    *out_size = offset;
    LOG_I("Log index generated: %u bytes", (unsigned int)offset);
    return RT_EOK;
}

/*==========================================================================*/
/* RBL validation & firmware copy worker                                    */
/*==========================================================================*/

static tftp_rbl_status_t validate_rbl_file(int fd,
                                           const tftp_rbl_bounds_t *bounds,
                                           uint8_t *io_buf,
                                           rt_size_t io_buf_size,
                                           tftp_rbl_header_t *out_hdr)
{
    uint8_t header_bytes[TFTP_RBL_HEADER_SIZE];
    tftp_rbl_header_t hdr;
    tftp_rbl_status_t status;
    uint32_t crc;
    uint32_t remaining;
    int read_len;

    if (lseek(fd, 0, SEEK_SET) != 0)
    {
        return TFTP_RBL_ERR_SIZE;
    }

    read_len = read(fd, header_bytes, sizeof(header_bytes));
    if (read_len != (int)sizeof(header_bytes))
    {
        return TFTP_RBL_ERR_SIZE;
    }

    status = tftp_rbl_validate_header(header_bytes, bounds, &hdr);
    if (status != TFTP_RBL_OK)
    {
        return status;
    }

    crc = tftp_crc32_init();
    remaining = hdr.pkg_size;
    while (remaining > 0U)
    {
        rt_size_t chunk = (remaining < (uint32_t)io_buf_size) ? (rt_size_t)remaining : io_buf_size;
        read_len = read(fd, io_buf, chunk);
        if (read_len <= 0)
        {
            return TFTP_RBL_ERR_PKG_SIZE;
        }
        crc = tftp_crc32_update(crc, io_buf, (size_t)read_len);
        if ((uint32_t)read_len > remaining)
        {
            return TFTP_RBL_ERR_PKG_SIZE;
        }
        remaining -= (uint32_t)read_len;
    }

    /* Confirm there are no unexpected trailing bytes beyond pkg_size. */
    read_len = read(fd, io_buf, 1U);
    if (read_len != 0)
    {
        return TFTP_RBL_ERR_PKG_SIZE;
    }

    if (tftp_crc32_final(crc) != hdr.pkg_crc)
    {
        return TFTP_RBL_ERR_BODY_CRC;
    }

    if (out_hdr != RT_NULL)
    {
        *out_hdr = hdr;
    }

    return TFTP_RBL_OK;
}

static int stream_file_chunks(int fd,
                              uint32_t file_size,
                              uint8_t *buf,
                              rt_size_t buf_size,
                              chunk_handler_fn handler,
                              void *ctx,
                              const char *stage_name)
{
    uint32_t offset = 0U;
    int len;

    if (lseek(fd, 0, SEEK_SET) != 0)
    {
        LOG_E("Seek file before %s failed!", stage_name);
        return -1;
    }

    while ((len = read(fd, buf, buf_size)) > 0)
    {
        if (handler(offset, buf, (rt_size_t)len, ctx) < 0)
        {
            return -1;
        }
        offset += (uint32_t)len;
    }

    if (len < 0 || offset != file_size)
    {
        LOG_E("Short read during %s (%u / %u)!",
              stage_name, (unsigned int)offset, (unsigned int)file_size);
        return -1;
    }

    return 0;
}

static int write_partition_chunk(uint32_t offset, const uint8_t *chunk, rt_size_t len, void *ctx)
{
    flash_stage_ctx_t *stage = (flash_stage_ctx_t *)ctx;
    uint32_t written_end;

    if (fal_partition_write(stage->part, offset, chunk, len) < 0)
    {
        LOG_E("Write failed at offset %u!", (unsigned int)offset);
        return -1;
    }

    written_end = offset + (uint32_t)len;
    rt_kprintf("\r[%s] Progress: %u / %u (%u%%)",
               DBG_TAG,
               (unsigned int)written_end,
               (unsigned int)stage->total_size,
               (unsigned int)((uint64_t)written_end * 100U / stage->total_size));
    return 0;
}

static int verify_partition_chunk(uint32_t offset, const uint8_t *chunk, rt_size_t len, void *ctx)
{
    flash_stage_ctx_t *stage = (flash_stage_ctx_t *)ctx;

    if (fal_partition_read(stage->part, offset, stage->verify_buf, len) != (int)len)
    {
        LOG_E("Readback failed at offset %u!", (unsigned int)offset);
        return -1;
    }
    if (rt_memcmp(chunk, stage->verify_buf, len) != 0)
    {
        LOG_E("Verify failed at offset %u!", (unsigned int)offset);
        return -1;
    }

    return 0;
}

static void do_firmware_copy(void *param)
{
    upgrade_param_t *upgrade = (upgrade_param_t *)param;
    const tftp_target_spec_t *spec = get_target_spec(upgrade->target);
    const char *file_path = upgrade->filename;
    const struct fal_partition *target_part = RT_NULL;
    const struct fal_partition *app_part = RT_NULL;
    tftp_rbl_bounds_t bounds;
    tftp_rbl_header_t rbl_hdr;
    tftp_rbl_status_t rbl_status;
    uint32_t erase_len = 0U;
    int fd = -1;
    uint8_t *buf = RT_NULL;
    uint8_t *verify_buf = RT_NULL;
    struct stat st;
    flash_stage_ctx_t stage;
    rt_bool_t need_reboot = RT_FALSE;
    int ret = -1;

    rt_thread_mdelay(200);  /* Wait for filesystem metadata flush */

    if (spec == RT_NULL)
    {
        LOG_E("Invalid upgrade target: %d", (int)upgrade->target);
        goto _exit;
    }
    need_reboot = spec->need_reboot;
    LOG_I("Mode: %s", spec->label);

    if (stat(file_path, &st) < 0 || !S_ISREG(st.st_mode))
    {
        LOG_E("File '%s' not found!", file_path);
        goto _exit;
    }

    if (st.st_size <= 0 || (uint64_t)st.st_size > (uint64_t)UINT32_MAX)
    {
        LOG_E("Invalid file size for '%s'!", file_path);
        goto _exit;
    }
    LOG_I("File: %s (%u bytes)", file_path, (unsigned int)st.st_size);

    target_part = fal_partition_find(spec->part_name);
    app_part = fal_partition_find(TFTP_APP_PART_NAME);
    if (target_part == RT_NULL || app_part == RT_NULL)
    {
        LOG_E("Required partition missing (target=%s, app=%s)!",
              spec->part_name, TFTP_APP_PART_NAME);
        goto _exit;
    }

    bounds.file_size = (uint32_t)st.st_size;
    bounds.app_part_len = (uint32_t)app_part->len;
    bounds.target_part_len = (uint32_t)target_part->len;
    bounds.expected_prod_code = TFTP_RBL_PRODUCT_CODE;

    LOG_I("Target partition: %s (%u bytes), app partition: %s (%u bytes)",
          target_part->name, (unsigned int)bounds.target_part_len,
          app_part->name, (unsigned int)bounds.app_part_len);

    buf = (uint8_t *)rt_malloc(TFTP_FW_COPY_BUF_SIZE);
    if (buf == RT_NULL)
    {
        LOG_E("Malloc buffer failed!");
        goto _exit;
    }

    fd = open(file_path, O_RDONLY, 0);
    if (fd < 0)
    {
        LOG_E("Open file failed!");
        goto _exit;
    }

    /* Validate full RBL header, product code, algorithm, and body CRC BEFORE erasing Flash. */
    rbl_status = validate_rbl_file(fd, &bounds, buf, TFTP_FW_COPY_BUF_SIZE, &rbl_hdr);
    if (rbl_status != TFTP_RBL_OK)
    {
        LOG_E("RBL validation failed for '%s': %s (code %d); refusing erase/reboot",
              file_path, tftp_rbl_status_str(rbl_status), (int)rbl_status);
        goto _exit;
    }

    LOG_I("RBL valid: ver=%s part=%s prod=%s raw=%u pkg=%u crc=0x%08X",
          rbl_hdr.fw_ver, rbl_hdr.part_name, rbl_hdr.prod_code,
          (unsigned int)rbl_hdr.raw_size,
          (unsigned int)rbl_hdr.pkg_size,
          (unsigned int)rbl_hdr.pkg_crc);

    erase_len = tftp_rbl_erase_length(bounds.file_size, bounds.target_part_len);
    if (erase_len == 0U)
    {
        LOG_E("File too large for '%s' (%u > %u)!",
              target_part->name, (unsigned int)bounds.file_size, (unsigned int)bounds.target_part_len);
        goto _exit;
    }

    LOG_I("Erasing partition '%s' (%u bytes)...", spec->part_name, (unsigned int)erase_len);
    if (fal_partition_erase(target_part, 0, erase_len) < 0)
    {
        LOG_E("Erase partition failed!");
        goto _exit;
    }
    LOG_I("Erase done.");

    stage.part = target_part;
    stage.total_size = bounds.file_size;
    stage.verify_buf = RT_NULL;

    LOG_I("Writing to partition...");
    if (stream_file_chunks(fd, bounds.file_size, buf, TFTP_FW_COPY_BUF_SIZE,
                           write_partition_chunk, &stage, "partition write") < 0)
    {
        rt_kprintf("\n");
        goto _exit;
    }
    rt_kprintf("\n");

    verify_buf = (uint8_t *)rt_malloc(TFTP_FW_COPY_BUF_SIZE);
    if (verify_buf == RT_NULL)
    {
        LOG_E("Malloc verify buffer failed!");
        goto _exit;
    }
    stage.verify_buf = verify_buf;

    LOG_I("Verifying...");
    if (stream_file_chunks(fd, bounds.file_size, buf, TFTP_FW_COPY_BUF_SIZE,
                           verify_partition_chunk, &stage, "verify") < 0)
    {
        goto _exit;
    }

    LOG_I("Verify passed.");
    ret = 0;
    LOG_I("Success! Written %u bytes to '%s'", (unsigned int)bounds.file_size, spec->part_name);

_exit:
    if (fd >= 0)
    {
        close(fd);
    }
    if (buf != RT_NULL)
    {
        rt_free(buf);
    }
    if (verify_buf != RT_NULL)
    {
        rt_free(verify_buf);
    }

    /* Always remove the staged temporary file (both on success and on invalid/failed image). */
    if (ret != 0)
    {
        LOG_E("Firmware upgrade failed: %s", file_path);
    }
    unlink(file_path);
    rt_free(upgrade);

    if (ret == 0)
    {
        if (need_reboot)
        {
            LOG_I("========================================");
            LOG_I("APP firmware ready! Requesting storage sync and reboot in %u seconds...",
                  (unsigned int)(TFTP_AUTO_REBOOT_DELAY_MS / 1000U));
            LOG_I("========================================");
            rt_enter_critical();
            g_upgrade_in_progress = RT_FALSE;
            const bool reserved = paras_reserve_reboot();
            rt_exit_critical();
            if (reserved) {
                App_setRebootReason(APP_REBOOT_OTA);
                paras_start_reserved_reboot(TFTP_AUTO_REBOOT_DELAY_MS);
            }
            return;
        }
        else
        {
            LOG_I("========================================");
            LOG_I("FACTORY firmware updated successfully!");
            LOG_I("========================================");
        }
    }

    release_upgrade_slot();
}

static void start_auto_upgrade(const char *filename, tftp_upgrade_target_t target)
{
    const tftp_target_spec_t *spec = get_target_spec(target);
    upgrade_param_t *param;
    rt_thread_t tid;

    if (filename == RT_NULL || spec == RT_NULL)
    {
        release_write_slot();
        return;
    }

    LOG_I("============================================");
    LOG_I("Firmware detected: %s", filename);
    LOG_I("Target partition: %s (%s)", spec->part_name, spec->label);
    LOG_I("============================================");

    param = (upgrade_param_t *)rt_malloc(sizeof(upgrade_param_t));
    if (param == RT_NULL)
    {
        LOG_E("Malloc upgrade param failed!");
        unlink(filename);
        release_write_slot();
        return;
    }

    rt_strncpy(param->filename, filename, sizeof(param->filename) - 1U);
    param->filename[sizeof(param->filename) - 1U] = '\0';
    param->target = target;

    promote_write_to_upgrade_slot();

    tid = rt_thread_create("fw_copy",
                           do_firmware_copy,
                           (void *)param,
                           TFTP_FW_COPY_THREAD_STACK_SIZE,
                           TFTP_FW_COPY_THREAD_PRIORITY,
                           TFTP_FW_COPY_THREAD_TICK);
    if (tid != RT_NULL)
    {
        rt_thread_startup(tid);
    }
    else
    {
        LOG_E("Create fw_copy thread failed!");
        rt_free(param);
        unlink(filename);
        release_upgrade_slot();
    }
}

/*==========================================================================*/
/* Strong overrides for netutils TFTP file callbacks                        */
/*==========================================================================*/

void *tftp_file_open(const char *fname, const char *mode, int is_write)
{
    char *norm_path = RT_NULL;
    tftp_session_t *session = RT_NULL;
    rt_bool_t write_slot_acquired = RT_FALSE;

    if (fname == RT_NULL || mode == RT_NULL)
    {
        return RT_NULL;
    }

    if (rt_strcmp(mode, "octet") != 0)
    {
        LOG_W("Unsupported TFTP mode: %s", mode);
        return RT_NULL;
    }

    norm_path = dfs_normalize_path(RT_NULL, fname);
    if (norm_path == RT_NULL)
    {
        LOG_W("Normalize path failed: %s", fname);
        return RT_NULL;
    }

    if (rt_strlen(norm_path) >= TFTP_SESSION_PATH_MAX)
    {
        LOG_W("Path too long: %s", fname);
        rt_free(norm_path);
        return RT_NULL;
    }

    session = (tftp_session_t *)rt_calloc(1U, sizeof(tftp_session_t));
    if (session == RT_NULL)
    {
        LOG_E("Malloc TFTP session failed!");
        rt_free(norm_path);
        return RT_NULL;
    }

    session->fd = -1;
    session->is_server_session = is_tftp_server_context();
    session->is_write = is_write ? RT_TRUE : RT_FALSE;
    rt_strncpy(session->path, norm_path, sizeof(session->path) - 1U);
    session->path[sizeof(session->path) - 1U] = '\0';
    rt_free(norm_path);
    norm_path = RT_NULL;

    /* Refresh every canonical log read before stat/open or virtual index
     * generation. A failed barrier is a failed download, not a silently
     * stale snapshot. The path has already been normalized above. */
    if (tftp_policy_requires_log_flush(session->is_write != RT_FALSE, session->path) &&
        App_ulogFlush(1000) != RT_EOK)
    {
        LOG_W("Log flush failed before read: %s", session->path);
        goto _fail;
    }

    /* TFTP client calls outside tftps thread bypass server whitelist / OTA / virtual index. */
    if (!session->is_server_session)
    {
        if (session->is_write)
        {
            session->fd = open(session->path, O_WRONLY | O_CREAT | O_TRUNC, 0);
        }
        else
        {
            struct stat st;
            if (stat(session->path, &st) < 0 || !S_ISREG(st.st_mode))
            {
                goto _fail;
            }
            session->fd = open(session->path, O_RDONLY, 0);
        }
        if (session->fd < 0)
        {
            goto _fail;
        }
        return (void *)session;
    }

    if (session->is_write)
    {
        session->target = tftp_policy_classify_write(session->path);
        if (session->target == TFTP_UPGRADE_NONE)
        {
            LOG_W("Write denied by whitelist: %s", session->path);
            goto _fail;
        }

        if (!acquire_write_slot())
        {
            LOG_W("Write rejected (transfer or upgrade in progress): %s", session->path);
            goto _fail;
        }
        write_slot_acquired = RT_TRUE;

        session->fd = open(session->path, O_WRONLY | O_CREAT | O_TRUNC, 0);
        if (session->fd < 0)
        {
            LOG_E("Open for write failed: %s", session->path);
            goto _fail;
        }

        tftp_write_tracker_init(&session->tracker, TFTP_POLICY_MAX_UPLOAD_SIZE);
        LOG_I("Receiving file: %s", session->path);
        return (void *)session;
    }

    /* Server read path */
    if (tftp_policy_is_log_index(session->path))
    {
        if (log_index_generate(&session->vbuf, &session->vsize) != RT_EOK)
        {
            LOG_E("Generate log index failed!");
            goto _fail;
        }
        session->is_vfile = RT_TRUE;
        LOG_I("Sending file: %s (virtual, %u bytes)", session->path, (unsigned int)session->vsize);
        return (void *)session;
    }
    else
    {
        struct stat st;
        if (stat(session->path, &st) < 0 || !S_ISREG(st.st_mode))
        {
            LOG_W("Read file not found or not regular: %s", session->path);
            goto _fail;
        }

        session->fd = open(session->path, O_RDONLY, 0);
        if (session->fd < 0)
        {
            LOG_W("Open for read failed: %s", session->path);
            goto _fail;
        }

        LOG_I("Sending file: %s", session->path);
        return (void *)session;
    }

_fail:
    if (write_slot_acquired)
    {
        release_write_slot();
    }
    if (session->vbuf != RT_NULL)
    {
        rt_free(session->vbuf);
    }
    rt_free(session);
    return RT_NULL;
}

int tftp_file_write(void *handle, int pos, void *buff, int len)
{
    tftp_session_t *session = (tftp_session_t *)handle;
    int written = 0;

    if (session == RT_NULL || !session->is_write || session->is_vfile || session->fd < 0)
    {
        return -1;
    }

    if (len > 0 && buff == RT_NULL)
    {
        if (session->is_server_session)
        {
            tftp_write_tracker_mark_failed(&session->tracker);
        }
        return -1;
    }

    if (!session->is_server_session)
    {
        if (pos < 0 || len < 0)
        {
            return -1;
        }
        if (lseek(session->fd, (off_t)pos, SEEK_SET) != (off_t)pos)
        {
            return -1;
        }
        if (len == 0)
        {
            return 0;
        }
        return write(session->fd, buff, (size_t)len);
    }

    if (!tftp_write_tracker_can_accept(&session->tracker, pos, len))
    {
        LOG_W("Write rejected for %s (pos=%d, len=%d, written=%u)",
              session->path, pos, len, (unsigned int)session->tracker.bytes_written);
        tftp_write_tracker_mark_failed(&session->tracker);
        return -1;
    }

    if (len > 0)
    {
        written = write(session->fd, buff, (size_t)len);
        if (written != len)
        {
            LOG_E("Write failed for %s (pos=%d, len=%d, ret=%d)",
                  session->path, pos, len, written);
            tftp_write_tracker_mark_failed(&session->tracker);
            return -1;
        }
    }

    tftp_write_tracker_commit(&session->tracker, (uint32_t)len);
    return len;
}

int tftp_file_read(void *handle, int pos, void *buff, int len)
{
    tftp_session_t *session = (tftp_session_t *)handle;

    if (session == RT_NULL || session->is_write || buff == RT_NULL || pos < 0 || len < 0)
    {
        return -1;
    }

    if (len == 0)
    {
        return 0;
    }

    if (session->is_vfile)
    {
        rt_size_t u_pos = (rt_size_t)pos;
        rt_size_t remain;
        rt_size_t copy_len;

        if (session->vbuf == RT_NULL)
        {
            return -1;
        }
        if (u_pos >= session->vsize)
        {
            return 0;
        }

        remain = session->vsize - u_pos;
        copy_len = ((rt_size_t)len < remain) ? (rt_size_t)len : remain;
        if (copy_len > 0U)
        {
            rt_memcpy(buff, session->vbuf + u_pos, copy_len);
        }
        return (int)copy_len;
    }

    if (session->fd < 0)
    {
        return -1;
    }

    if (lseek(session->fd, (off_t)pos, SEEK_SET) != (off_t)pos)
    {
        LOG_W("Read err %s pos=%d (seek)", session->path, pos);
        return -1;
    }

    int rlen = read(session->fd, buff, (size_t)len);
    if (rlen < 0)
    {
        LOG_W("Read err %s pos=%d (io)", session->path, pos);
    }
    return rlen;
}

void tftp_file_close(void *handle)
{
    tftp_session_t *session = (tftp_session_t *)handle;

    if (session == RT_NULL)
    {
        return;
    }

    if (session->is_vfile)
    {
        if (session->vbuf != RT_NULL)
        {
            rt_free(session->vbuf);
            session->vbuf = RT_NULL;
        }
        LOG_I("Virtual file closed: %s", session->path);
        rt_free(session);
        return;
    }

    if (session->fd >= 0)
    {
        close(session->fd);
        session->fd = -1;
    }

    if (!session->is_server_session)
    {
        rt_free(session);
        return;
    }

    if (session->is_write)
    {
        if (tftp_write_tracker_is_complete(&session->tracker))
        {
            LOG_I("Upload complete: %s (%u bytes)",
                  session->path, (unsigned int)session->tracker.bytes_written);
            start_auto_upgrade(session->path, session->target);
        }
        else
        {
            LOG_W("Incomplete upload discarded: %s (%u bytes, final=%d, failed=%d)",
                  session->path,
                  (unsigned int)session->tracker.bytes_written,
                  session->tracker.received_final_block ? 1 : 0,
                  session->tracker.write_failed ? 1 : 0);
            unlink(session->path);
            release_write_slot();
        }
    }
    else
    {
        LOG_I("Transfer complete: %s", session->path);
    }

    rt_free(session);
}

/*==========================================================================*/
/* TFTP server initialization                                               */
/*==========================================================================*/

static void tftp_server_thread(void *param)
{
    for (int wait_i = 0; wait_i < 250 && !App_isLogReady(); ++wait_i)
    {
        rt_thread_mdelay(20);
    }
    LOG_I("TFTP server started (UDP 69)");
    tftp_server_run((struct tftp_server *)param);
    LOG_E("TFTP server thread exited unexpectedly");
    g_tftp_server = RT_NULL;
    g_tftp_server_thread = RT_NULL;
}

int tftp_server_init(void)
{
    rt_thread_t tid;

    if (g_tftp_server != RT_NULL)
    {
        LOG_W("TFTP server already running");
        return 0;
    }

    /* Upstream netutils tftp_server_create() ignores port and always binds UDP 69. */
    g_tftp_server = tftp_server_create("/", 69);
    if (g_tftp_server == RT_NULL)
    {
        LOG_E("Create TFTP server failed!");
        return -RT_ENOMEM;
    }

    tftp_server_write_set(g_tftp_server, 1);

    tid = rt_thread_create("tftps",
                           tftp_server_thread,
                           g_tftp_server,
                           TFTP_SERVER_THREAD_STACK_SIZE,
                           TFTP_SERVER_THREAD_PRIORITY,
                           TFTP_SERVER_THREAD_TICK);
    if (tid == RT_NULL)
    {
        LOG_E("Create TFTP server thread failed!");
        tftp_server_destroy(g_tftp_server);
        g_tftp_server = RT_NULL;
        return -RT_ENOMEM;
    }

    g_tftp_server_thread = tid;
    rt_thread_startup(tid);
    return 0;
}
INIT_APP_EXPORT(tftp_server_init);
