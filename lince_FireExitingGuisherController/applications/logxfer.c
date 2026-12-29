/*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */

#include <rtdevice.h>
#include <dfs.h>
#include <dfs_fs.h>
#ifdef DFS_USING_POSIX
#include <unistd.h>
#include <fcntl.h>
#endif
#include <board.h>
#include "qpc.h"
#include "app.h"
#include "led.h"
#include "input.h"
#include "logxfer.h"
#include "config.h"
#include "signals.h"
#include "events.h"

Q_DEFINE_THIS_FILE

#define DBG_TAG     "logxfer"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>

/* USB 设备名 */
#ifndef USB_DEV_NAME
#define USB_DEV_NAME    "ud0-0"
#endif

/* ======================== AO ======================== */
typedef struct {
    QActive super;
    QTimeEvt poll_tmr;

    rt_uint8_t connected : 1;
    rt_uint8_t copying   : 1;
    rt_uint8_t abort     : 1;
    rt_uint8_t reserved  : 5;

    char src[32];
    char dst[32];

    rt_uint16_t ok_cnt;
    rt_uint16_t fail_cnt;
    rt_uint32_t bytes_cnt;
} LogXfer;

static LogXfer LogXfer_inst;
QActive * const AO_LogXfer = &LogXfer_inst.super;

static QState logxfer_initial(LogXfer *me, QEvt const * const e);
static QState logxfer_active(LogXfer *me, QEvt const * const e);

/* ======================== LED 控制辅助函数 ======================== */
static void Status_led_ctr(uint8_t chx, uint16_t onT, uint16_t offT) {
    if (AO_Led == RT_NULL || AO_Led->prio == 0) {
        LOG_E("Error: AO_Led not ready");
        return;
    }
    LedCtrlEvt *evt = Q_NEW(LedCtrlEvt, LED_CTRL_SIG);
    evt->chx = chx;
    evt->onTime_ms = onT;
    evt->offTime_ms = offT;
    QACTIVE_POST(AO_Led, &evt->super, AO_LogXfer);
}

/* ======================== Worker helpers ======================== */
static ml_bool check_is_mounted(const char *mount_point) {
    rt_device_t disk = rt_device_find(USB_DEV_NAME);
    if (disk == RT_NULL) return RT_FALSE;

    /* A failed USB mount leaves a normal directory on the root filesystem. */
    struct dfs_filesystem *fs = dfs_filesystem_lookup(mount_point);
    return fs != RT_NULL && fs->dev_id == disk;
}

static int write_all(int fd, const void *buf, rt_size_t len) {
    const rt_uint8_t *p = (const rt_uint8_t *)buf;
    rt_size_t rem = len;

    while (rem > 0) {
        ssize_t w = write(fd, p, rem);
        if (w <= 0) return -RT_ERROR;
        rem -= (rt_size_t)w;
        p += w;
    }
    return RT_EOK;
}

static int write_csv_header(int fd) {
    char header[256];
    int off = 0;
    
    off += rt_snprintf(header + off, sizeof(header) - off, "timestamp");
    for (int i = 0; i < DETECTOR_DEF_NUM; i++) {
        off += rt_snprintf(header + off, sizeof(header) - off,
                           ",det%d_temp,det%d_smoke", i + 1, i + 1);
    }
    off += rt_snprintf(header + off, sizeof(header) - off, ",bms_temp\r\n");
    
    return write_all(fd, header, off);
}

static int file_copy_worker(LogXfer *me, const char *src, const char *dst, ml_bool add_header) {
    int sfd = -1, dfd = -1;
    char buf[LOG_COPY_BUF_SIZE];
    int rc = RT_EOK;

    sfd = open(src, O_RDONLY);
    if (sfd < 0) {
        LOG_W("copy fail %s (open src err=%d)", src, rt_get_errno());
        return -RT_ERROR;
    }

    if (!check_is_mounted(UDISK_MOUNTPOINT)) {
        close(sfd);
        me->abort = RT_TRUE;
        return -RT_EINTR;
    }
    dfd = open(dst, O_CREAT | O_WRONLY | O_TRUNC, 0666);
    if (dfd < 0) {
        LOG_W("copy fail %s (open dst err=%d)", src, rt_get_errno());
        close(sfd);
        return -RT_ERROR;
    }
    
    if (add_header) {
        if (write_csv_header(dfd) != RT_EOK) {
            LOG_W("copy fail %s (hdr err=%d)", src, rt_get_errno());
            close(sfd);
            close(dfd);
            unlink(dst);
            return -RT_ERROR;
        }
    }

    while(1) {
        if (me->abort) {
            rc = -RT_EINTR;
            break;
        }

        ssize_t r = read(sfd, buf, sizeof(buf));
        if (r > 0) {
            if (write_all(dfd, buf, (rt_size_t)r) != RT_EOK) {
                LOG_W("copy fail %s (wr err=%d)", src, rt_get_errno());
                rc = -RT_ERROR;
                break;
            }
            me->bytes_cnt += (rt_uint32_t)r;
            continue;
        }
        if (r == 0) break;
        LOG_W("copy fail %s (rd err=%d)", src, rt_get_errno());
        rc = -RT_ERROR;
        break;
    }

    fsync(dfd);
    close(sfd);
    close(dfd);

    if (rc != RT_EOK) {
        unlink(dst);
    }
    return rc;
}

static void copy_one_set(LogXfer *me, const char *prefix, rt_uint8_t count, ml_bool add_header) {
    for (rt_uint8_t i = 0; i < count; i++) {
        if (me->abort) break;

        if (i == 0) {
            rt_snprintf(me->src, sizeof(me->src), "/log/%s.log", prefix);
            rt_snprintf(me->dst, sizeof(me->dst), "/usb/%s.log", prefix);
        } else {
            rt_snprintf(me->src, sizeof(me->src), "/log/%s_%d.log", prefix, (int)(i - 1));
            rt_snprintf(me->dst, sizeof(me->dst), "/usb/%s_%d.log", prefix, (int)(i - 1));
        }

        if (access(me->src, F_OK) != 0) continue;

        int r = file_copy_worker(me, me->src, me->dst, add_header);
        if (r == RT_EOK) {
            me->ok_cnt++;
        } else {
            me->fail_cnt++;
            if (r == -RT_EINTR) break;
        }
    }
}

static void copy_logs_worker(LogXfer *me) {
    if (App_ulogFlush(1500) != RT_EOK) {
        me->abort = RT_TRUE;
        ++me->fail_cnt;
        LOG_E("Log flush failed; USB export aborted");
        return;
    }
    copy_one_set(me, "sys", 24, RT_FALSE);
    copy_one_set(me, "data", 96, RT_TRUE);
}

/* ======================== Worker thread (动态创建) ======================== */
static void logxfer_worker(void *p) {
    LogXfer *me = (LogXfer *)p;
    
    LOG_D("worker start");
    copy_logs_worker(me);
    
    /* 发送完成事件 */
    LogXferDoneEvt *e = Q_NEW(LogXferDoneEvt, LOG_XFER_DONE_SIG);
    e->ok = me->ok_cnt;
    e->fail = me->fail_cnt;
    e->bytes = me->bytes_cnt;
    e->aborted = me->abort ? 1u : 0u;
    QACTIVE_POST(AO_LogXfer, &e->super, RT_NULL);
    
    LOG_D("worker exit");
    /* 线程执行完自动销毁 */
}

static ml_bool start_copy_worker(LogXfer *me) {
    me->ok_cnt = 0;
    me->fail_cnt = 0;
    me->bytes_cnt = 0;
    me->abort = RT_FALSE;
    me->copying = RT_TRUE;
    
    rt_thread_t tid = rt_thread_create("lx_wk", logxfer_worker, me,
                                       4096, 30, 10);
    if (tid == RT_NULL) {
        me->copying = RT_FALSE;
        LOG_E("create worker failed");
        return RT_FALSE;
    }
    
    rt_thread_startup(tid);
    return RT_TRUE;
}

/* ======================== States ======================== */
static QState logxfer_initial(LogXfer *me, QEvt const * const e) {
    RT_UNUSED(e);

    me->connected = RT_FALSE;
    me->copying = RT_FALSE;
    me->abort = RT_FALSE;
    
    QActive_subscribe(&me->super, BTN_CODE_SIG);
    
    LOG_D("initialized");
    return Q_TRAN(&logxfer_active);
}

static QState logxfer_active(LogXfer *me, QEvt const * const e) {
    switch(e->sig){
        case Q_ENTRY_SIG:
            QTimeEvt_armX(&me->poll_tmr, USB_POLL_MS, USB_POLL_MS);
            LOG_D("active");
            return Q_HANDLED();
        
        case Q_EXIT_SIG:
            QTimeEvt_disarm(&me->poll_tmr);
            return Q_HANDLED();
        
        case LOG_XFER_POLL_SIG: {
            rt_uint8_t cur = check_is_mounted(UDISK_MOUNTPOINT) ? 1u : 0u;
            if (cur != me->connected) {
                me->connected = cur;
                if (cur) {
                    LOG_I("USB connected");
                    Status_led_ctr(LOAD_LED, 1000, 0);
                } else {
                    LOG_W("USB disconnected");
                    Status_led_ctr(LOAD_LED, 0, 1000);
                    if (me->copying) {
                        me->abort = RT_TRUE;
                        LOG_W("copy aborted");
                    }
                }
            }
            return Q_HANDLED();
        }

        case BTN_CODE_SIG: {
            BtnEvt const *evt = Q_EVT_CAST(BtnEvt);
            if (evt->code != BUTTON_MUIL) {
                return Q_HANDLED();
            }
            if (!me->connected || !check_is_mounted(UDISK_MOUNTPOINT)) {
                LOG_W("copy ignored: USB not mounted");
                return Q_HANDLED();
            }
            if (me->copying) {
                LOG_W("copy ignored: busy");
                return Q_HANDLED();
            }

            Status_led_ctr(LOAD_LED, 100, 100);
            LOG_I("copy start");
            if (!start_copy_worker(me)) {
                Status_led_ctr(LOAD_LED, 0, 1000);
            }
            return Q_HANDLED();
        }

        case LOG_XFER_DONE_SIG: {
            LogXferDoneEvt const *evt = Q_EVT_CAST(LogXferDoneEvt);
            me->copying = RT_FALSE;
            Status_led_ctr(LOAD_LED, 0, 1000);

            if (evt->aborted) {
                LOG_W("copy aborted: ok=%u fail=%u kb=%lu",
                      evt->ok, evt->fail, (unsigned long)(evt->bytes / 1024u));
            } else {
                LOG_I("copy done: ok=%u fail=%u kb=%lu",
                      evt->ok, evt->fail, (unsigned long)(evt->bytes / 1024u));
            }
            return Q_HANDLED();
        }

        default:
            return Q_SUPER(&QHsm_top);
    }
}

/* ======================== Public API ======================== */
void LogXfer_ctor(void) {
    LogXfer *me = &LogXfer_inst;
    QActive_ctor(&me->super, Q_STATE_CAST(&logxfer_initial));
    QTimeEvt_ctorX(&me->poll_tmr, &me->super, LOG_XFER_POLL_SIG, 0U);
}

void LogXfer_start(QPrioSpec const prioSpec,
                   QEvt const * * const qSto,
                   uint_fast16_t const qLen,
                   void * const stkSto,
                   uint_fast16_t const stkSize,
                   void const * const name)
{
    LogXfer *me = &LogXfer_inst;

    QACTIVE_START(&me->super,
                  prioSpec,
                  qSto, qLen,
                  stkSto, stkSize,
                  (void *)0);

    rt_thread_t thread = (rt_thread_t)&me->super.thread;
    if (thread != RT_NULL) {
        rt_strncpy(thread->parent.name, name, RT_NAME_MAX);
    }
}

//#define LOGXFER_USING_MSH
#if defined(FINSH_USING_MSH) && defined(LOGXFER_USING_MSH)

static void logxfer_cmd_status(LogXfer *me) {
   rt_kprintf("\n[LogXfer] USB:%s Copy:%s Abort:%s\n",
              me->connected ? "Y" : "N",
              me->copying ? "Y" : "N",
              me->abort ? "Y" : "N");
   
   if (me->copying) {
       rt_kprintf("          OK:%u Fail:%u %luKB\n",
                  me->ok_cnt, me->fail_cnt,
                  (unsigned long)(me->bytes_cnt / 1024));
       rt_kprintf("          %s -> %s\n", me->src, me->dst);
   }
   
   /* 列出日志文件 */
   DIR *dir = opendir("/log");
   if (dir == RT_NULL) {
       rt_kprintf("[Log] Cannot open /log\n");
       return;
   }
   
   struct dirent *entry;
   struct stat st;
   char path[48];
   uint32_t total = 0;
   int cnt = 0;
   
   rt_kprintf("\n%-20s %6s\n", "Name", "KB");
   
   while ((entry = readdir(dir)) != RT_NULL) {
       if (entry->d_type != DT_REG) continue;
       rt_snprintf(path, sizeof(path), "/log/%s", entry->d_name);
       if (stat(path, &st) == 0) {
           rt_kprintf("%-20s %6lu\n", entry->d_name, (unsigned long)(st.st_size / 1024));
           total += st.st_size;
           cnt++;
       }
   }
   closedir(dir);
   
   rt_kprintf("Total: %d files %luKB\n", cnt, (unsigned long)(total / 1024));
}

static void logxfer(int argc, char **argv) {
   LogXfer *me = &LogXfer_inst;
   
   if (argc < 2) {
       logxfer_cmd_status(me);
       return;
   }
   
   if (rt_strcmp(argv[1], "abort") == 0) {
       if (!me->copying) {
           rt_kprintf("Not copying\n");
       } else {
           me->abort = RT_TRUE;
           rt_kprintf("Abort requested\n");
       }
   } else {
       rt_kprintf("logxfer [abort]\n");
   }
}
MSH_CMD_EXPORT(logxfer, LogXfer debug);

#endif /* FINSH_USING_MSH && LOGXFER_USING_MSH */
