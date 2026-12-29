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
#include <unistd.h>
#ifdef PKG_USING_SYSWATCH
#include <syswatch.h>
#endif
#ifdef RT_USING_NETDEV
#include <netdev_ipaddr.h>
#include <netdev.h>
#endif
#include "app.h"
#include "app_log_control.h"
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
#include <ulog_be.h>

#define APP_ASSERT_CCM_ADDR     0x1000FF00UL
#define APP_ASSERT_MAGIC        0x41535254UL  /* "ASRT" */
#define APP_REBOOT_CCM_ADDR     0x1000FF80UL
#define APP_REBOOT_MAGIC        0x52425452UL  /* "RBTR" */
#define APP_ALIVE_CCM_ADDR      0x1000FFC0UL
#define APP_ALIVE_MAGIC         0x414C4956UL  /* "ALIV" */
#define APP_CCM_END_ADDR        0x10010000UL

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

typedef char app_ccm_struct_guard[
    (sizeof(AppAssertRecord) == 112U &&
     offsetof(AppAssertRecord, crc32) == 108U &&
     sizeof(AppRebootRecord) == 16U &&
     offsetof(AppRebootRecord, crc32) == 12U &&
     sizeof(AppAliveSentinel) == 8U &&
     offsetof(AppAliveSentinel, crc32) == 4U) ? 1 : -1];

static volatile rt_bool_t s_in_assert_log = RT_FALSE;
static volatile rt_bool_t s_app_log_ready = RT_FALSE;

/* Only the normal async consumer may flush its file backends. A direct
 * ulog_flush() call from an export worker would become a second consumer.
 * Use the independent raw queue as a control channel instead of a regular
 * filtered log record. A two-phase, ticketed barrier handles a producer
 * arriving between ulog's ordinary and raw queue drains. */
static ulog_backend_t s_sys_be = RT_NULL;
static ulog_backend_t s_data_be = RT_NULL;
static ulog_backend_t s_console_be = RT_NULL;
static void (*s_orig_console_output)(struct ulog_backend *, rt_uint32_t,
                                     const char *, rt_bool_t, const char *, rt_size_t);
static void (*s_orig_sys_output)(struct ulog_backend *, rt_uint32_t,
                                 const char *, rt_bool_t, const char *, rt_size_t);
static struct ulog_backend s_control_be;
static rt_thread_t s_ulog_async_th = RT_NULL;
static struct rt_mutex s_flush_req_lock;
static struct rt_semaphore s_flush_done_sem;
static volatile rt_bool_t s_flush_hook_ready = RT_FALSE;
static volatile AppLogControl s_flush_control;
static volatile rt_err_t s_flush_result;
static uint32_t s_flush_next_ticket;

static AppRebootRecord s_boot_reboot;
static AppAssertRecord s_boot_assert;
static volatile rt_bool_t s_boot_reboot_valid;
static volatile rt_bool_t s_boot_assert_valid;
static volatile rt_bool_t s_boot_logged;
static volatile rt_bool_t s_boot_assert_logged;
static volatile rt_bool_t s_boot_assert_expr_logged;
static volatile rt_thread_t s_asserting_thread = RT_NULL;
static uint32_t s_asserting_tick;
static uint32_t s_reboot_epoch, s_assert_epoch;
static uint32_t s_boot_reboot_epoch, s_boot_assert_epoch;

static void app_finish_boot_records(void);
#ifdef PKG_USING_SYSWATCH
static void app_syswatch_hook(syswatch_event_t eid, rt_thread_t t);
#endif

static rt_err_t app_flush_file(ulog_backend_t backend) {
    /* These are the existing ulog file backend objects, not console
     * backends. Its void flush callback can leave bytes pending on error
     * and ignores fsync's return. Explicitly verify both conditions. */
    struct ulog_file_be *be = (struct ulog_file_be *)backend;
    if (be == RT_NULL || !be->enable || be->file_buf == RT_NULL ||
        backend->flush == RT_NULL) {
        return -RT_ERROR;
    }
    backend->flush(backend);
    if (be->buf_ptr_now != be->file_buf) {
        return -RT_ERROR;
    }
    if (be->cur_log_file_fd >= 0 && fsync(be->cur_log_file_fd) != 0) {
        return -RT_ERROR;
    }
    return RT_EOK;
}

static rt_bool_t app_log_contains(const char *log, rt_size_t len, const char *word) {
    rt_size_t n = rt_strlen(word);
    if (n > len) return RT_FALSE;
    for (rt_size_t i = 0; i <= len - n; ++i) {
        if (rt_memcmp(log + i, word, n) == 0) return RT_TRUE;
    }
    return RT_FALSE;
}

static void app_sys_output(struct ulog_backend *backend, rt_uint32_t level,
                           const char *tag, rt_bool_t is_raw,
                           const char *log, rt_size_t len) {
    rt_bool_t boot = RT_FALSE, last_assert = RT_FALSE, assert_expr = RT_FALSE;
    struct ulog_file_be *file = (struct ulog_file_be *)backend;
    if (!is_raw && tag != RT_NULL && rt_strcmp(tag, "app") == 0 &&
        rt_thread_self() == s_ulog_async_th) {
        boot = !s_boot_logged && app_log_contains(log, len, "BOOT app=");
        last_assert = !s_boot_assert_logged && app_log_contains(log, len, "LAST ASSERT(");
        assert_expr = !s_boot_assert_expr_logged && app_log_contains(log, len, "LAST ASSERT expr=");
    }
    /* Before accepting a boot diagnostic into the file backend, verify
     * there is room for the complete line. A void backend callback may
     * otherwise silently drop the remainder of a line on a failed write. */
    rt_bool_t track = (boot || last_assert || assert_expr) && len < file->buf_size &&
                      app_flush_file(backend) == RT_EOK;
    s_orig_sys_output(backend, level, tag, is_raw, log, len);
    if (track && file->buf_ptr_now == file->file_buf + len &&
        app_flush_file(backend) == RT_EOK) {
        if (boot) s_boot_logged = RT_TRUE;
        if (last_assert) s_boot_assert_logged = RT_TRUE;
        if (assert_expr) s_boot_assert_expr_logged = RT_TRUE;
    }
}

static void app_console_output(struct ulog_backend *backend, rt_uint32_t level,
                               const char *tag, rt_bool_t is_raw,
                               const char *log, rt_size_t len) {
    if (!is_raw) {
        s_orig_console_output(backend, level, tag, is_raw, log, len);
        return;
    }
    /* Raw ulog records are NUL-separated. Suppress the private control
     * records (including truncated writes); preserve other raw text. */
    for (rt_size_t i = 0; i < len;) {
        rt_size_t end = i;
        while (end < len && log[end] != '\0') ++end;
        rt_size_t prefix = i;
        while (prefix < end && !app_log_control_prefix(log + prefix, end - prefix))
            ++prefix;
        if (prefix == end) {
            if (end > i) s_orig_console_output(backend, level, tag, is_raw, log + i, end - i);
        } else if (prefix > i) {
            rt_kprintf("%.*s", (int)(prefix - i), log + i);
        }
        i = end + 1U;
    }
}

static void app_control_output(struct ulog_backend *backend, rt_uint32_t level,
                               const char *tag, rt_bool_t is_raw,
                               const char *log, rt_size_t len) {
    RT_UNUSED(backend);
    RT_UNUSED(level);
    RT_UNUSED(tag);
    if (!is_raw || rt_thread_self() != s_ulog_async_th) return;

    for (rt_size_t i = 0; i < len; ++i) {
        uint32_t ticket;
        unsigned phase;
        if (!app_log_control_decode(log + i, len - i, &ticket, &phase)) continue;
        rt_base_t irq = rt_hw_interrupt_disable();
        rt_bool_t matches = app_log_control_matches(&s_flush_control, ticket, phase);
        rt_hw_interrupt_enable(irq);
        if (!matches) continue;

        rt_err_t result = RT_EOK;
        if (phase == 2U) {
            rt_err_t sys_result = app_flush_file(s_sys_be);
            rt_err_t data_result = app_flush_file(s_data_be);
            if (sys_result != RT_EOK || data_result != RT_EOK)
                result = -RT_ERROR;
            if (sys_result == RT_EOK) app_finish_boot_records();
        }
        /* The request may have timed out while the filesystem was busy.
         * Never signal a later caller for an expired ticket/phase. */
        irq = rt_hw_interrupt_disable();
        matches = app_log_control_matches(&s_flush_control, ticket, phase);
        if (matches) {
            s_flush_result = result;
            s_flush_control.acknowledged = true;
        }
        rt_hw_interrupt_enable(irq);
        if (matches) rt_sem_release(&s_flush_done_sem);
        i += APP_LOG_CONTROL_SIZE - 1U;
    }
}

static void app_ulog_flush_init(void) {
    s_sys_be = ulog_backend_find("sys");
    s_data_be = ulog_backend_find("data");
    s_console_be = ulog_backend_find("console");
    s_ulog_async_th = rt_thread_find("ulog_async");

    if (s_sys_be == RT_NULL || s_data_be == RT_NULL || s_ulog_async_th == RT_NULL ||
        s_sys_be->output == RT_NULL) {
        rt_kprintf("app_ulog_flush_init failed: missing backend or ulog_async\n");
        return;
    }
    if (rt_mutex_init(&s_flush_req_lock, "uflk", RT_IPC_FLAG_PRIO) != RT_EOK) {
        rt_kprintf("app_ulog_flush_init failed: mutex init\n");
        return;
    }
    if (rt_sem_init(&s_flush_done_sem, "ufdn", 0, RT_IPC_FLAG_FIFO) != RT_EOK) {
        rt_kprintf("app_ulog_flush_init failed: sem init\n");
        rt_mutex_detach(&s_flush_req_lock);
        return;
    }

    s_control_be.output = app_control_output;
    if (ulog_backend_register(&s_control_be, "ufctrl", RT_TRUE) != RT_EOK) {
        rt_kprintf("app_ulog_flush_init failed: ufctrl register\n");
        rt_sem_detach(&s_flush_done_sem);
        rt_mutex_detach(&s_flush_req_lock);
        return;
    }

    rt_base_t irq = rt_hw_interrupt_disable();
    s_orig_sys_output = s_sys_be->output;
    s_sys_be->output = app_sys_output;
    if (s_console_be != RT_NULL && s_console_be->output != RT_NULL) {
        s_orig_console_output = s_console_be->output;
        s_console_be->output = app_console_output;
    }
    s_flush_hook_ready = RT_TRUE;
    rt_hw_interrupt_enable(irq);
}

static rt_int32_t app_flush_remaining(rt_tick_t start, rt_tick_t budget) {
    rt_tick_t elapsed = rt_tick_get() - start;
    return elapsed < budget ? (rt_int32_t)(budget - elapsed) : 0;
}

rt_err_t App_ulogFlush(rt_int32_t timeout_ms) {
    if (!s_flush_hook_ready || rt_thread_self() == RT_NULL ||
        rt_interrupt_get_nest() != 0 || rt_critical_level() != 0 ||
        rt_hw_interrupt_is_disabled() || timeout_ms <= 0) return -RT_ERROR;

    rt_thread_t consumer = rt_thread_find("ulog_async");
    if (consumer == RT_NULL || rt_thread_self() == consumer) return -RT_ERROR;
    rt_tick_t budget = rt_tick_from_millisecond((rt_uint32_t)timeout_ms);
    rt_tick_t start = rt_tick_get();
    if (rt_mutex_take(&s_flush_req_lock, (rt_int32_t)budget) != RT_EOK) return -RT_ETIMEOUT;
    s_ulog_async_th = consumer;

    uint32_t ticket = ++s_flush_next_ticket;
    if (ticket == 0U) ticket = ++s_flush_next_ticket;
    rt_err_t result = -RT_ETIMEOUT;
    static const rt_uint32_t retry_ms_table[] = { 10U, 20U, 50U, 100U };
    for (unsigned phase = 1U; phase <= 2U; ++phase) {
        rt_base_t irq = rt_hw_interrupt_disable();
        s_flush_control.ticket = ticket;
        s_flush_control.phase = phase;
        s_flush_control.acknowledged = false;
        rt_hw_interrupt_enable(irq);
        rt_sem_control(&s_flush_done_sem, RT_IPC_CMD_RESET, RT_NULL);

        char packet[APP_LOG_CONTROL_SIZE];
        app_log_control_encode(packet, ticket, phase);
        rt_size_t retry_idx = 0U;
        for (;;) {
            rt_int32_t remaining = app_flush_remaining(start, budget);
            if (remaining <= 0) { result = -RT_ETIMEOUT; break; }
            /* ulog_raw bypasses regular filters/queue capacity. Its own
             * buffer can still be full, allocation fail, or a higher-priority
             * caller's wakeup can be cleared by ulog_async_waiting_log()'s
             * RT_IPC_CMD_RESET. Back off 10->20->50->100 ms to recover quickly
             * from the wakeup race without filling the 4 KiB async_rb under
             * prolonged stalls. */
            ulog_raw("%s", packet);
            rt_int32_t retry_ticks = (rt_int32_t)rt_tick_from_millisecond(retry_ms_table[retry_idx]);
            if (retry_ticks < 1) retry_ticks = 1;
            if (retry_idx + 1U < (sizeof(retry_ms_table) / sizeof(retry_ms_table[0])))
                ++retry_idx;
            remaining = app_flush_remaining(start, budget);
            if (remaining > 0)
                (void)rt_sem_take(&s_flush_done_sem, remaining < retry_ticks ? remaining : retry_ticks);

            irq = rt_hw_interrupt_disable();
            rt_bool_t acknowledged = s_flush_control.acknowledged;
            if (acknowledged) result = s_flush_result;
            rt_hw_interrupt_enable(irq);
            if (acknowledged) break;
        }
        if (result != RT_EOK) break;
    }

    rt_base_t irq = rt_hw_interrupt_disable();
    s_flush_control.ticket = 0U;
    s_flush_control.phase = 0U;
    rt_hw_interrupt_enable(irq);
    rt_mutex_release(&s_flush_req_lock);
    return result;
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

static void app_make_reboot_record(AppRebootRecord *rec, AppRebootReason reason, uint32_t tick) {
    rec->magic  = APP_REBOOT_MAGIC;
    rec->reason = (uint32_t)reason;
    rec->tick   = tick;
    rec->crc32  = app_crc32(rec, offsetof(AppRebootRecord, crc32));
}

static rt_bool_t app_valid_reboot_record(const AppRebootRecord *rec) {
    return rec->magic == APP_REBOOT_MAGIC &&
           rec->reason >= APP_REBOOT_BTN && rec->reason <= APP_REBOOT_ASSERT &&
           app_crc32(rec, offsetof(AppRebootRecord, crc32)) == rec->crc32;
}

void App_setRebootReason(AppRebootReason reason) {
    volatile AppRebootRecord *slot = (volatile AppRebootRecord *)APP_REBOOT_CCM_ADDR;
    if (reason < APP_REBOOT_BTN || reason > APP_REBOOT_ASSERT) {
        rt_base_t irq = rt_hw_interrupt_disable();
        slot->magic = 0U;
        ++s_reboot_epoch;
        rt_hw_interrupt_enable(irq);
        return;
    }
    AppRebootRecord rec;
    app_make_reboot_record(&rec, reason, (uint32_t)rt_tick_get());
    rt_base_t irq = rt_hw_interrupt_disable();
    rt_memcpy((void *)slot, &rec, sizeof(rec));
    ++s_reboot_epoch;
    rt_hw_interrupt_enable(irq);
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

static void app_record_assert_ccm(const char *ex, const char *func, rt_size_t line) {
    AppAssertRecord rec;
    volatile AppAssertRecord *slot = (volatile AppAssertRecord *)APP_ASSERT_CCM_ADDR;

    AppRebootRecord rb_rec;
    volatile AppRebootRecord *rb_slot = (volatile AppRebootRecord *)APP_REBOOT_CCM_ADDR;

    rt_memset(&rec, 0, sizeof(rec));
    rec.magic = APP_ASSERT_MAGIC;
    rec.tick  = (uint32_t)rt_tick_get();
    rec.line  = (uint32_t)line;
    app_copy_str(rec.func, sizeof(rec.func), func);
    app_copy_str(rec.ex, sizeof(rec.ex), ex);
    rec.crc32 = app_crc32(&rec, offsetof(AppAssertRecord, crc32));
    app_make_reboot_record(&rb_rec, APP_REBOOT_ASSERT, rec.tick);
    rt_base_t irq = rt_hw_interrupt_disable();
    rt_memcpy((void *)slot, &rec, sizeof(rec));
    rt_memcpy((void *)rb_slot, &rb_rec, sizeof(rb_rec));
    ++s_assert_epoch;
    ++s_reboot_epoch;
    s_asserting_thread = rt_thread_self();
    s_asserting_tick = rec.tick;
    rt_hw_interrupt_enable(irq);
}

static void app_assert_hook(const char *ex, const char *func, rt_size_t line) {
    app_record_assert_ccm(ex, func, line);

    rt_kprintf("(%s) assertion failed at function:%s, line number:%d \n",
               ex ? ex : "", func ? func : "", (int)line);
    rt_backtrace();

    if (s_app_log_ready && !s_in_assert_log &&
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

static int app_install_assert_hook(void) {
    /* Before INIT_ENV (FlashDB, parameters, filesystem), not just main.
     * The hook records CCM diagnostics even when ulog is not ready. */
    rt_assert_set_hook(app_assert_hook);
#ifdef PKG_USING_SYSWATCH
    /* The watcher starts during component init, before main. */
    syswatch_set_event_hook(app_syswatch_hook);
#endif
    return RT_EOK;
}
INIT_PREV_EXPORT(app_install_assert_hook);

static void app_finish_boot_records(void) {
    /* A boot line must have reached the file buffer, then the async
     * barrier must have drained and fsync'ed it. Never erase an unlogged
     * record, including when filters drop it or the filesystem fails.
     * Compare exact snapshots so a new reset/assertion cannot be erased. */
    if (!s_boot_logged ||
        (s_boot_assert_valid && (!s_boot_assert_logged || !s_boot_assert_expr_logged))) return;
    volatile AppRebootRecord *rb_slot = (volatile AppRebootRecord *)APP_REBOOT_CCM_ADDR;
    volatile AppAssertRecord *as_slot = (volatile AppAssertRecord *)APP_ASSERT_CCM_ADDR;
    rt_base_t irq = rt_hw_interrupt_disable();
    if (s_boot_reboot_valid && s_boot_reboot_epoch == s_reboot_epoch &&
        rt_memcmp((const void *)rb_slot, &s_boot_reboot, sizeof(s_boot_reboot)) == 0) {
        rb_slot->magic = 0U;
    }
    if (s_boot_assert_valid && s_boot_assert_epoch == s_assert_epoch &&
        rt_memcmp((const void *)as_slot, &s_boot_assert, sizeof(s_boot_assert)) == 0) {
        as_slot->magic = 0U;
    }
    s_boot_reboot_valid = RT_FALSE;
    s_boot_assert_valid = RT_FALSE;
    rt_hw_interrupt_enable(irq);
}

static rt_bool_t app_valid_assert_record(const AppAssertRecord *rec) {
    return rec->magic == APP_ASSERT_MAGIC &&
           app_crc32(rec, offsetof(AppAssertRecord, crc32)) == rec->crc32;
}

static rt_bool_t app_valid_alive_sentinel(const AppAliveSentinel *rec) {
    return rec->magic == APP_ALIVE_MAGIC &&
           app_crc32(rec, offsetof(AppAliveSentinel, crc32)) == rec->crc32;
}

static void app_snapshot_boot_records(AppAliveSentinel *al_rec) {
    volatile AppRebootRecord *rb_slot = (volatile AppRebootRecord *)APP_REBOOT_CCM_ADDR;
    volatile AppAssertRecord *as_slot = (volatile AppAssertRecord *)APP_ASSERT_CCM_ADDR;
    volatile AppAliveSentinel *al_slot = (volatile AppAliveSentinel *)APP_ALIVE_CCM_ADDR;

    rt_base_t irq = rt_hw_interrupt_disable();
    rt_memcpy(&s_boot_reboot, (const void *)rb_slot, sizeof(s_boot_reboot));
    s_boot_reboot_epoch = s_reboot_epoch;
    rt_memcpy(&s_boot_assert, (const void *)as_slot, sizeof(s_boot_assert));
    s_boot_assert_epoch = s_assert_epoch;
    rt_memcpy(al_rec, (const void *)al_slot, sizeof(*al_rec));
    rt_hw_interrupt_enable(irq);

    s_boot_reboot_valid = app_valid_reboot_record(&s_boot_reboot);
    s_boot_assert_valid = app_valid_assert_record(&s_boot_assert);
}

static const char *app_resolve_boot_cause(const AppAliveSentinel *al_rec) {
    if (s_boot_reboot_valid) {
        return app_reboot_reason_str(s_boot_reboot.reason);
    }
    if (app_valid_alive_sentinel(al_rec)) {
        return "WDT/PIN/EXT";
    }
    return "POR";
}

static void app_check_prev_assert(void) {
    if (s_boot_assert_valid) {
        /* Keep the unmodified snapshot for the compare-and-clear step.
         * Locally ensure NUL termination even for corrupted strings. */
        AppAssertRecord rec = s_boot_assert;
        rec.func[sizeof(rec.func) - 1U] = '\0';
        rec.ex[sizeof(rec.ex) - 1U] = '\0';
        /* Two bounded lines avoid silently truncating a max-length
         * expression plus function and location in the 128-byte ulog line. */
        LOG_E("LAST ASSERT(tick=%lu): @%s:%lu",
              (unsigned long)rec.tick, rec.func, (unsigned long)rec.line);
        LOG_E("LAST ASSERT expr=%s", rec.ex);
    }
}

#ifdef PKG_USING_SYSWATCH
static void app_recover_assert_thread(rt_thread_t thread) {
    /* syswatch mode 2 kills/restarts a thread without resetting the MCU.
     * Its retained assertion remains diagnostic history, not the cause
     * of a later unrelated hardware reset. Clear only the matching cause,
     * never a subsequently accepted reboot request. */
    if (thread == RT_NULL) return;
    volatile AppRebootRecord *slot = (volatile AppRebootRecord *)APP_REBOOT_CCM_ADDR;
    rt_base_t irq = rt_hw_interrupt_disable();
    if (thread == s_asserting_thread) {
        AppRebootRecord rec;
        rt_memcpy(&rec, (const void *)slot, sizeof(rec));
        if (app_valid_reboot_record(&rec) && rec.reason == APP_REBOOT_ASSERT &&
            rec.tick == s_asserting_tick) {
            slot->magic = 0U;
            ++s_reboot_epoch;
        }
        s_asserting_thread = RT_NULL;
        s_in_assert_log = RT_FALSE;
    }
    rt_hw_interrupt_enable(irq);
}
#endif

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
    volatile AppAliveSentinel *al_slot = (volatile AppAliveSentinel *)APP_ALIVE_CCM_ADDR;
    AppAliveSentinel al_rec;

    app_snapshot_boot_records(&al_rec);
    const char *cause = app_resolve_boot_cause(&al_rec);

    al_rec.magic = APP_ALIVE_MAGIC;
    al_rec.crc32 = app_crc32(&al_rec, offsetof(AppAliveSentinel, crc32));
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
    /* Try immediately; if a queue or storage error prevents confirmation
     * the slots survive for the next successful barrier or reboot. */
    if (App_ulogFlush(1500) != RT_EOK)
        rt_kprintf("boot diagnostic flush not confirmed; retaining CCM records\n");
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
    else if (eid == SYSWATCH_EVENT_THREAD_KILL) {
        app_recover_assert_thread(t);
        ev = "KILL";
    }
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

typedef char app_ccm_slot_guard[
    (APP_ASSERT_CCM_ADDR + sizeof(AppAssertRecord) <= APP_REBOOT_CCM_ADDR &&
     APP_REBOOT_CCM_ADDR + sizeof(AppRebootRecord) <= APP_ALIVE_CCM_ADDR &&
     APP_ALIVE_CCM_ADDR + sizeof(AppAliveSentinel) <= APP_CCM_END_ADDR) ? 1 : -1];

static QF_MPOOL_EL(LargeEvtTemplate)
    largePoolSto[EVT_POOL_LARGE_NUM];

#define MAX_PUB_SIG   (MAX_SIG + 1)

void App_init(void){
    app_ulog_flush_init();
    /* Also install here for builds without component auto-init. */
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
