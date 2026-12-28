/*
 * Copyright (c) 2025 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */

#include <rtdevice.h>
#include <rthw.h>
#include <board.h>
#ifdef PKG_USING_SYSWATCH
#include <syswatch.h>
#endif
#ifdef RT_USING_NETDEV
#include <netdev_ipaddr.h>
#include <netdev.h>
#endif
#include "app.h"
#include "config.h"
#include "modbus_uptime_protocol.h"
#include "qf_monitor.h"
#include "input.h"
#include "led.h"
#include "canbus.h"
#include "detector.h"
#include "bms.h"
#include "fire.h"
#include "status.h"
#include "logstore.h"
#include "logxfer.h"
#include "paras.h"
#include "signals.h"
#include "events.h"

#define DBG_TAG     "app"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>

#define APP_ASSERT_CCM_ADDR     0x1000FF00UL
#define APP_ASSERT_MAGIC        0x41535254UL  /* "ASRT" */
#define APP_REBOOT_CCM_ADDR     0x1000FF80UL
#define APP_REBOOT_MAGIC        0x52425452UL  /* "RBTR" */
#define APP_ALIVE_CCM_ADDR      0x1000FFC0UL
#define APP_ALIVE_MAGIC         0x414C4956UL  /* "ALIV" */

typedef struct {
    uint32_t magic;
    uint32_t reason;
    uint32_t tick;
    uint32_t crc32;
} AppRebootRecord;

typedef struct {
    uint32_t magic;
    uint32_t crc32;
} AppAliveSentinel;

typedef struct {
    uint32_t magic;
    uint32_t tick;
    uint32_t line;
    char func[32];
    char ex[64];
    uint32_t crc32;
} AppAssertRecord;

static volatile rt_bool_t s_in_assert_log = RT_FALSE;
static volatile rt_bool_t s_app_log_ready = RT_FALSE;

#define APP_FLUSH_TAG           "__FLUSH__"

static ulog_backend_t s_sys_be = RT_NULL;
static ulog_backend_t s_data_be = RT_NULL;
static ulog_backend_t s_console_be = RT_NULL;
static ulog_backend_filter_t s_orig_sys_filter = RT_NULL;
static ulog_backend_filter_t s_orig_console_filter = RT_NULL;
static rt_thread_t s_ulog_async_th = RT_NULL;
static struct rt_mutex s_flush_req_lock;
static struct rt_semaphore s_flush_done_sem;
static volatile rt_bool_t s_flush_hook_ready = RT_FALSE;

static rt_bool_t app_console_filter(struct ulog_backend *backend, rt_uint32_t level,
                                    const char *tag, rt_bool_t is_raw,
                                    const char *log, rt_size_t len) {
    if (!is_raw && tag != RT_NULL && rt_strcmp(tag, APP_FLUSH_TAG) == 0) {
        return RT_FALSE;
    }
    if (s_orig_console_filter != RT_NULL) {
        return s_orig_console_filter(backend, level, tag, is_raw, log, len);
    }
    return RT_TRUE;
}

static rt_bool_t app_sys_filter(struct ulog_backend *backend, rt_uint32_t level,
                                const char *tag, rt_bool_t is_raw,
                                const char *log, rt_size_t len) {
    if (!is_raw && tag != RT_NULL && rt_strcmp(tag, APP_FLUSH_TAG) == 0) {
        if (backend != RT_NULL && backend->flush != RT_NULL) {
            backend->flush(backend);
        }
        if (s_data_be != RT_NULL && s_data_be->flush != RT_NULL) {
            s_data_be->flush(s_data_be);
        }
        rt_sem_release(&s_flush_done_sem);
        return RT_FALSE;
    }
    if (s_orig_sys_filter != RT_NULL) {
        return s_orig_sys_filter(backend, level, tag, is_raw, log, len);
    }
    return RT_TRUE;
}

static void app_ulog_flush_init(void) {
    s_sys_be = ulog_backend_find("sys");
    s_data_be = ulog_backend_find("data");
    s_console_be = ulog_backend_find("console");
    s_ulog_async_th = rt_thread_find("ulog_async");

    if (s_sys_be == RT_NULL || s_ulog_async_th == RT_NULL) {
        return;
    }
    if (rt_mutex_init(&s_flush_req_lock, "uflk", RT_IPC_FLAG_PRIO) != RT_EOK) {
        return;
    }
    if (rt_sem_init(&s_flush_done_sem, "ufdn", 0, RT_IPC_FLAG_FIFO) != RT_EOK) {
        rt_mutex_detach(&s_flush_req_lock);
        return;
    }

    if (s_console_be != RT_NULL) {
        s_orig_console_filter = s_console_be->filter;
        ulog_backend_set_filter(s_console_be, app_console_filter);
    }
    s_orig_sys_filter = s_sys_be->filter;
    ulog_backend_set_filter(s_sys_be, app_sys_filter);
    s_flush_hook_ready = RT_TRUE;
}

void App_ulogFlush(rt_int32_t timeout_ms) {
    if (!s_flush_hook_ready ||
        rt_thread_self() == RT_NULL ||
        rt_thread_self() == s_ulog_async_th ||
        rt_interrupt_get_nest() != 0 ||
        rt_critical_level() != 0 ||
        rt_hw_interrupt_is_disabled()) {
        return;
    }

    if (timeout_ms < 100) {
        timeout_ms = 100;
    }
    rt_tick_t ticks = rt_tick_from_millisecond((rt_uint32_t)timeout_ms);
    if (rt_mutex_take(&s_flush_req_lock, ticks) != RT_EOK) {
        return;
    }
    rt_sem_control(&s_flush_done_sem, RT_IPC_CMD_RESET, RT_NULL);
    ulog_output(LOG_LVL_ASSERT, APP_FLUSH_TAG, RT_FALSE, " ");
    (void)rt_sem_take(&s_flush_done_sem, ticks);
    rt_mutex_release(&s_flush_req_lock);
}

rt_bool_t App_isLogReady(void) {
    return s_app_log_ready;
}

static uint32_t app_crc32(const void *data, rt_size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFUL;
    for (rt_size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (uint8_t b = 0; b < 8U; b++) {
            crc = (crc >> 1) ^ ((crc & 1U) ? 0xEDB88320UL : 0U);
        }
    }
    return ~crc;
}

static void app_copy_str(char *dst, rt_size_t dst_size, const char *src) {
    if (dst_size == 0U) return;
    if (src == RT_NULL) {
        dst[0] = '\0';
        return;
    }
    rt_size_t i = 0U;
    while (i + 1U < dst_size && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

void App_setRebootReason(AppRebootReason reason) {
    AppRebootRecord rec;
    volatile AppRebootRecord *slot = (volatile AppRebootRecord *)APP_REBOOT_CCM_ADDR;
    rec.magic  = APP_REBOOT_MAGIC;
    rec.reason = (uint32_t)reason;
    rec.tick   = (uint32_t)rt_tick_get();
    rec.crc32  = app_crc32(&rec, (rt_size_t)((const uint8_t *)&rec.crc32 - (const uint8_t *)&rec));
    rt_memcpy((void *)slot, &rec, sizeof(rec));
}

static const char *app_reboot_reason_str(uint32_t reason) {
    switch (reason) {
        case APP_REBOOT_BTN:      return "BTN";
        case APP_REBOOT_MODBUS:   return "MODBUS";
        case APP_REBOOT_FACTORY:  return "FACTORY";
        case APP_REBOOT_OTA:      return "OTA";
        case APP_REBOOT_MSH:      return "MSH";
        case APP_REBOOT_SYSWATCH: return "SYSWATCH";
        case APP_REBOOT_ASSERT:   return "ASSERT";
        default:                  return "NONE";
    }
}

static void app_assert_hook(const char *ex, const char *func, rt_size_t line) {
    AppAssertRecord rec;
    volatile AppAssertRecord *slot = (volatile AppAssertRecord *)APP_ASSERT_CCM_ADDR;

    App_setRebootReason(APP_REBOOT_ASSERT);

    rt_memset(&rec, 0, sizeof(rec));
    rec.magic = APP_ASSERT_MAGIC;
    rec.tick  = (uint32_t)rt_tick_get();
    rec.line  = (uint32_t)line;
    app_copy_str(rec.func, sizeof(rec.func), func);
    app_copy_str(rec.ex, sizeof(rec.ex), ex);
    rec.crc32 = app_crc32(&rec, (rt_size_t)((const uint8_t *)&rec.crc32 - (const uint8_t *)&rec));
    rt_memcpy((void *)slot, &rec, sizeof(rec));

    rt_kprintf("(%s) assertion failed at function:%s, line number:%d \n",
               ex ? ex : "", func ? func : "", (int)line);
    rt_backtrace();

    if (!s_in_assert_log &&
        !rt_hw_interrupt_is_disabled() &&
        rt_critical_level() == 0 &&
        rt_interrupt_get_nest() == 0 &&
        rt_thread_self() != RT_NULL) {
        s_in_assert_log = RT_TRUE;
        LOG_E("ASSERT:%s %s:%u", ex ? ex : "", func ? func : "", (unsigned)line);
        App_ulogFlush(500);
    }

    {
        volatile int dummy = 0;
        while (dummy == 0) {
        }
    }
}

static void app_check_prev_assert(void) {
    volatile AppAssertRecord *slot = (volatile AppAssertRecord *)APP_ASSERT_CCM_ADDR;
    AppAssertRecord rec;
    rt_memcpy(&rec, (const void *)slot, sizeof(rec));
    if (rec.magic == APP_ASSERT_MAGIC) {
        uint32_t calc = app_crc32(&rec, (rt_size_t)((const uint8_t *)&rec.crc32 - (const uint8_t *)&rec));
        if (calc == rec.crc32) {
            rec.func[sizeof(rec.func) - 1U] = '\0';
            rec.ex[sizeof(rec.ex) - 1U] = '\0';
            LOG_E("LAST ASSERT(tick=%lu): %s @%s:%lu",
                  (unsigned long)rec.tick, rec.ex, rec.func, (unsigned long)rec.line);
        }
        slot->magic = 0U;
    }
}

static void app_append_rst_flag(char *buf, rt_size_t size, rt_size_t *off, const char *name) {
    if (*off >= size) return;
    int n = rt_snprintf(buf + *off, size - *off, "%s%s", (*off > 0U) ? "|" : "", name);
    if (n > 0) {
        *off += (rt_size_t)n;
        if (*off >= size) *off = size - 1U;
    }
}

static void app_log_boot_info(void) {
    char rst[48];
    rt_size_t off = 0U;
    const char *cause = "POR";
    volatile AppRebootRecord *rb_slot = (volatile AppRebootRecord *)APP_REBOOT_CCM_ADDR;
    volatile AppAliveSentinel *al_slot = (volatile AppAliveSentinel *)APP_ALIVE_CCM_ADDR;
    AppRebootRecord rb_rec;
    AppAliveSentinel al_rec;

    rt_memcpy(&rb_rec, (const void *)rb_slot, sizeof(rb_rec));
    rt_memcpy(&al_rec, (const void *)al_slot, sizeof(al_rec));

    if (rb_rec.magic == APP_REBOOT_MAGIC &&
        app_crc32(&rb_rec, (rt_size_t)((const uint8_t *)&rb_rec.crc32 - (const uint8_t *)&rb_rec)) == rb_rec.crc32) {
        cause = app_reboot_reason_str(rb_rec.reason);
        rb_slot->magic = 0U;
    } else {
        if (rb_rec.magic != 0U) {
            rb_slot->magic = 0U;
        }
        if (al_rec.magic == APP_ALIVE_MAGIC &&
            app_crc32(&al_rec, (rt_size_t)((const uint8_t *)&al_rec.crc32 - (const uint8_t *)&al_rec)) == al_rec.crc32) {
            cause = "WDT/PIN/EXT";
        }
    }

    al_rec.magic = APP_ALIVE_MAGIC;
    al_rec.crc32 = app_crc32(&al_rec, (rt_size_t)((const uint8_t *)&al_rec.crc32 - (const uint8_t *)&al_rec));
    rt_memcpy((void *)al_slot, &al_rec, sizeof(al_rec));

    rst[0] = '\0';
    if (__HAL_RCC_GET_FLAG(RCC_FLAG_LPWRRST)) app_append_rst_flag(rst, sizeof(rst), &off, "LPWR");
    if (__HAL_RCC_GET_FLAG(RCC_FLAG_WWDGRST)) app_append_rst_flag(rst, sizeof(rst), &off, "WWDG");
    if (__HAL_RCC_GET_FLAG(RCC_FLAG_IWDGRST)) app_append_rst_flag(rst, sizeof(rst), &off, "IWDG");
    if (__HAL_RCC_GET_FLAG(RCC_FLAG_SFTRST))  app_append_rst_flag(rst, sizeof(rst), &off, "SFT");
    if (__HAL_RCC_GET_FLAG(RCC_FLAG_PORRST))  app_append_rst_flag(rst, sizeof(rst), &off, "POR");
    if (__HAL_RCC_GET_FLAG(RCC_FLAG_PINRST))  app_append_rst_flag(rst, sizeof(rst), &off, "PIN");
    if (__HAL_RCC_GET_FLAG(RCC_FLAG_BORRST))  app_append_rst_flag(rst, sizeof(rst), &off, "BOR");
    __HAL_RCC_CLEAR_RESET_FLAGS();

    const unsigned app_maj = SW_REVISION / 10000U;
    const unsigned app_min = (SW_REVISION / 100U) % 100U;
    const unsigned app_pat = SW_REVISION % 100U;
    const unsigned base_maj = SW_BASELINE_VER / 10U;
    const unsigned base_min = SW_BASELINE_VER % 10U;

    struct modbus_boot_version bv;
    if (modbus_read_boot_version((const uint8_t *)(uintptr_t)0x08000000u, 0x00020000u, &bv)) {
        if (off > 0U) {
            LOG_I("BOOT app=%u.%u.%u(b%u.%u) boot=%u.%u.%u rst=%s hw=%s",
                  app_maj, app_min, app_pat, base_maj, base_min,
                  (unsigned)bv.major, (unsigned)bv.minor, (unsigned)bv.patch, cause, rst);
        } else {
            LOG_I("BOOT app=%u.%u.%u(b%u.%u) boot=%u.%u.%u rst=%s",
                  app_maj, app_min, app_pat, base_maj, base_min,
                  (unsigned)bv.major, (unsigned)bv.minor, (unsigned)bv.patch, cause);
        }
    } else {
        if (off > 0U) {
            LOG_I("BOOT app=%u.%u.%u(b%u.%u) boot=unreported rst=%s hw=%s",
                  app_maj, app_min, app_pat, base_maj, base_min, cause, rst);
        } else {
            LOG_I("BOOT app=%u.%u.%u(b%u.%u) boot=unreported rst=%s",
                  app_maj, app_min, app_pat, base_maj, base_min, cause);
        }
    }

    app_check_prev_assert();
}

#ifdef PKG_USING_SYSWATCH
static void app_syswatch_hook(syswatch_event_t eid, rt_thread_t t) {
    const char *ev = "UNKNOWN";
    const char *name = (t != RT_NULL) ? t->parent.name : "?";
    rt_uint8_t prio = 0U;
    if (t != RT_NULL) {
#if (RTTHREAD_VERSION <= 50100)
        prio = t->current_priority;
#else
        prio = RT_SCHED_PRIV(t).current_priority;
#endif
    }

    if (eid == SYSWATCH_EVENT_SYSTEM_RESET) {
        App_setRebootReason(APP_REBOOT_SYSWATCH);
        ev = "RESET";
    }
    else if (eid == SYSWATCH_EVENT_THREAD_KILL) ev = "KILL";
    else if (eid == SYSWATCH_EVENT_THREAD_RESUMED) ev = "RESUMED";

    if (eid == SYSWATCH_EVENT_THREAD_RESUMED) {
        LOG_W("syswatch %s th=%.*s prio=%u", ev, RT_NAME_MAX, name, (unsigned)prio);
    } else {
        LOG_E("syswatch %s th=%.*s prio=%u", ev, RT_NAME_MAX, name, (unsigned)prio);
    }

    if (!rt_hw_interrupt_is_disabled() &&
        rt_interrupt_get_nest() == 0 &&
        rt_critical_level() == 0) {
        App_ulogFlush(500);
    }
}
#endif

#ifdef RT_USING_NETDEV
static void app_fmt_ip4(char buf[16], const ip_addr_t *addr) {
    const uint8_t *b = (const uint8_t *)addr;
    rt_snprintf(buf, 16, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

static void app_netdev_status_cb(struct netdev *nd, enum netdev_cb_type type) {
    if (nd == RT_NULL) return;
    char ip[16];
    app_fmt_ip4(ip, &nd->ip_addr);

    switch (type) {
        case NETDEV_CB_STATUS_LINK_UP:
            LOG_I("net %s LINK_UP ip=%s", nd->name, ip);
            break;
        case NETDEV_CB_STATUS_LINK_DOWN:
            LOG_W("net %s LINK_DOWN ip=%s", nd->name, ip);
            break;
        case NETDEV_CB_STATUS_UP:
            LOG_I("net %s UP ip=%s", nd->name, ip);
            break;
        case NETDEV_CB_STATUS_DOWN:
            LOG_W("net %s DOWN ip=%s", nd->name, ip);
            break;
        default:
            break;
    }
}

static void app_netdev_attach(struct netdev *nd) {
    if (nd == RT_NULL) return;
    char ip[16];
    app_fmt_ip4(ip, &nd->ip_addr);
    netdev_set_status_callback(nd, app_netdev_status_cb);
    LOG_I("net %s attach up=%d link=%d ip=%s",
          nd->name, netdev_is_up(nd) ? 1 : 0, netdev_is_link_up(nd) ? 1 : 0, ip);
}

static void app_netdev_reg_cb(struct netdev *nd, enum netdev_cb_type type) {
    if (type == NETDEV_CB_REGISTER && nd != RT_NULL) {
        app_netdev_attach(nd);
    }
}

static void app_netdev_mon_init(void) {
    static const char *const names[] = {"e0", "e1", "w5500"};
    for (rt_size_t i = 0U; i < sizeof(names) / sizeof(names[0]); i++) {
        app_netdev_attach(netdev_get_by_name(names[i]));
    }
    netdev_set_register_callback(app_netdev_reg_cb);
}
#endif

#define EVT_POOL_SMALL_NUM   80
#define EVT_POOL_MEDIUM_NUM  32
#define EVT_POOL_LARGE_NUM   16

/* Small event pool */
static QF_MPOOL_EL(CanCfgFilterReqEvt)
    smallPoolSto[EVT_POOL_SMALL_NUM];

/* Medium event pool */
static QF_MPOOL_EL(CanTxEvt)
    mediumPoolSto[EVT_POOL_MEDIUM_NUM];

/* Large event pool */
typedef struct {
    QEvt super;
    uint8_t reserved[64];  /* reserved space */
} LargeEvtTemplate;

typedef char app_large_evt_guard[
    (sizeof(ParasSetEvt) <= sizeof(LargeEvtTemplate) &&
     sizeof(ParasSettingEvt) <= sizeof(LargeEvtTemplate)) ? 1 : -1];

static QF_MPOOL_EL(LargeEvtTemplate)
    largePoolSto[EVT_POOL_LARGE_NUM];

#define MAX_PUB_SIG   (MAX_SIG + 1)

void App_init(void){
    app_ulog_flush_init();
    rt_assert_set_hook(app_assert_hook);
#ifdef PKG_USING_SYSWATCH
    syswatch_set_event_hook(app_syswatch_hook);
#endif
    app_log_boot_info();
    s_app_log_ready = RT_TRUE;
#ifdef RT_USING_NETDEV
    app_netdev_mon_init();
#endif

    QF_poolInit(smallPoolSto,
                sizeof(smallPoolSto),
                sizeof(smallPoolSto[0]));

    QF_poolInit(mediumPoolSto,
                sizeof(mediumPoolSto),
                sizeof(mediumPoolSto[0]));

    QF_poolInit(largePoolSto,
                sizeof(largePoolSto),
                sizeof(largePoolSto[0]));

    // initialize publish-subscribe
    static QSubscrList subscrSto[MAX_PUB_SIG];
    QActive_psInit(subscrSto, Q_DIM(subscrSto));

    qf_monitor_init();
}

void App_Start(void){
    Input_ctor();
    static QEvt const * inputQueueSto[INPUT_DEF_QUEUE_SIZE];
    static rt_uint8_t inputStackSto[INPUT_DEF_STACK_SIZE];
    Input_start(INPUT_DEF_PRIORITY,
        inputQueueSto, Q_DIM(inputQueueSto),
        inputStackSto, Q_DIM(inputStackSto),
        "Input");

    Led_ctor();
    static QEvt const * ledQueueSto[LED_DEF_QUEUE_SIZE];
    static rt_uint8_t ledStackSto[LED_DEF_STACK_SIZE];
    Led_start(LED_DEF_PRIORITY,
        ledQueueSto, Q_DIM(ledQueueSto),
        ledStackSto, Q_DIM(ledStackSto),
        "Led");

    Canbus_ctor();
    static QEvt const * canQueueSto[CAN_DEF_QUEUE_SIZE];
    static rt_uint8_t canStackSto[CAN_DEF_STACK_SIZE];
    Canbus_start(CAN_DEF_PRIORITY,
        canQueueSto, Q_DIM(canQueueSto),
        canStackSto, Q_DIM(canStackSto),
        "Can");

    Detector_ctor();
    static QEvt const * detectorQueueSto[DETECTOR_DEF_QUEUE_SIZE];
    static rt_uint8_t detectorStackSto[DETECTOR_DEF_STACK_SIZE];
    Detector_start(DETECTOR_DEF_PRIORITY,
        detectorQueueSto, Q_DIM(detectorQueueSto),
        detectorStackSto, Q_DIM(detectorStackSto),
        "Detector");

    BMS_ctor();
    static QEvt const * bmsQueueSto[BMS_DEF_QUEUE_SIZE];
    static rt_uint8_t bmsStackSto[BMS_DEF_STACK_SIZE];
    BMS_start(BMS_DEF_PRIORITY,
        bmsQueueSto, Q_DIM(bmsQueueSto),
        bmsStackSto, Q_DIM(bmsStackSto),
        "Bms");

    Fire_ctor();
    static QEvt const * fireCtrlQueueSto[FIRECTRL_DEF_QUEUE_SIZE];
    static rt_uint8_t fireCtrlStackSto[FIRECTRL_DEF_STACK_SIZE];
    Fire_start(FIRECTRL_DEF_PRIORITY,
        fireCtrlQueueSto, Q_DIM(fireCtrlQueueSto),
        fireCtrlStackSto, Q_DIM(fireCtrlStackSto),
        "Fire");

    Status_ctor();
    static QEvt const * statusQueueSto[STATUS_DEF_QUEUE_SIZE];
    static rt_uint8_t   statusStackSto[STATUS_DEF_STACK_SIZE];
    Status_start(STATUS_DEF_PRIORITY,
                 statusQueueSto, Q_DIM(statusQueueSto),
                 statusStackSto, Q_DIM(statusStackSto),
                 "Status");

    LogStore_ctor();
    static QEvt const * logstoreQueueSto[LOGSTORE_DEF_QUEUE_SIZE];
    static rt_uint8_t   logstoreStackSto[LOGSTORE_DEF_STACK_SIZE];
    LogStore_start(LOGSTORE_DEF_PRIORITY,
                   logstoreQueueSto, Q_DIM(logstoreQueueSto),
                   logstoreStackSto, Q_DIM(logstoreStackSto),
                   "LogStore");

    LogXfer_ctor();
    static QEvt const * logxferQueueSto[LOGXFER_DEF_QUEUE_SIZE];
    static rt_uint8_t   logxferStackSto[LOGXFER_DEF_STACK_SIZE];
    LogXfer_start(LOGXFER_DEF_PRIORITY,
              logxferQueueSto, Q_DIM(logxferQueueSto),
              logxferStackSto, Q_DIM(logxferStackSto),
              "LogXfer");

    Paras_ctor();
    static QEvt const *parasQSto[PARAS_DEF_QUEUE_SIZE];
    static rt_uint8_t parasStackSto[PARAS_DEF_STACK_SIZE];
    Paras_start(Q_PRIO(PARAS_DEF_PRIORITY, 0U),
               parasQSto, Q_DIM(parasQSto),
               parasStackSto, Q_DIM(parasStackSto),
               "Paras");
}
