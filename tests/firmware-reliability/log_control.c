// SPDX-License-Identifier: GPL-3.0-or-later
/* Execute the actual application barrier and retained-record helpers with
 * deterministic ulog/RTOS/filesystem doubles; no device or network I/O. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "app_log_control.h"

typedef unsigned char rt_uint8_t;
typedef unsigned short rt_uint16_t;
typedef unsigned rt_uint32_t, rt_tick_t;
typedef int rt_int32_t, rt_err_t, rt_bool_t, rt_base_t;
typedef rt_bool_t ml_bool;
typedef size_t rt_size_t;
#define RT_NAME_MAX 8
#define RTTHREAD_VERSION 50100
#define PKG_USING_SYSWATCH 1
struct rt_thread {
    struct {
        char name[RT_NAME_MAX];
    } parent;
    rt_uint8_t current_priority;
};
typedef struct rt_thread *rt_thread_t;
#define RT_FALSE 0
#define RT_TRUE 1
#define RT_NULL NULL
#define RT_EOK 0
#define RT_ERROR 1
#define RT_ETIMEOUT 2
#define RT_IPC_FLAG_PRIO 0
#define RT_IPC_FLAG_FIFO 0
#define RT_IPC_CMD_RESET 0
#define RT_UNUSED(v) ((void)(v))
#define rt_strcmp strcmp
#define rt_strlen strlen
#define rt_memcmp memcmp
#define rt_memcpy memcpy
#define rt_memset memset
#define rt_kprintf printf

typedef enum {
    SYSWATCH_EVENT_SYSTEM_RESET = 0,
    SYSWATCH_EVENT_THREAD_KILL,
    SYSWATCH_EVENT_THREAD_RESUMED,
} syswatch_event_t;

typedef struct {
    rt_bool_t abort;
    rt_uint16_t fail_cnt;
} LogXfer;

typedef struct {
    const char *prefix;
    rt_uint8_t count;
    ml_bool add_header;
} CopyCall;

static CopyCall copy_calls[4];
static unsigned copy_call_count;
static void copy_one_set(LogXfer *me, const char *prefix, rt_uint8_t count, ml_bool add_header) {
    RT_UNUSED(me);
    if (copy_call_count < (sizeof(copy_calls) / sizeof(copy_calls[0]))) {
        copy_calls[copy_call_count++] = (CopyCall){ prefix, count, add_header };
    }
}

static char pending_logs[8][160];
static unsigned pending_log_count;
static void queue_app_log(const char *fmt, ...) {
    if (pending_log_count >= (sizeof(pending_logs) / sizeof(pending_logs[0]))) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(pending_logs[pending_log_count], sizeof(pending_logs[0]), fmt, ap);
    va_end(ap);
    ++pending_log_count;
}
#define LOG_E(...) queue_app_log(__VA_ARGS__)
#define LOG_W(...) queue_app_log(__VA_ARGS__)

struct ulog_backend {
    void (*output)(struct ulog_backend *, rt_uint32_t, const char *,
                   rt_bool_t, const char *, rt_size_t);
    void (*flush)(struct ulog_backend *);
};
typedef struct ulog_backend *ulog_backend_t;
struct ulog_file_be {
    struct ulog_backend parent;
    int cur_log_file_fd;
    rt_size_t buf_size;
    rt_bool_t enable;
    unsigned char *file_buf, *buf_ptr_now;
};
struct rt_mutex { bool held; };
struct rt_semaphore { unsigned count; };

typedef enum {
    APP_REBOOT_NONE, APP_REBOOT_BTN, APP_REBOOT_MODBUS, APP_REBOOT_FACTORY,
    APP_REBOOT_OTA, APP_REBOOT_MSH, APP_REBOOT_SYSWATCH, APP_REBOOT_ASSERT
} AppRebootReason;

static struct rt_thread caller = { { "caller" }, 20 };
static struct rt_thread consumer = { { "ulog" }, 30 };
static struct rt_thread other = { { "worker" }, 18 };
static rt_thread_t current = &caller;
static rt_tick_t now;
static int irq_depth;
static bool drop_first, drop_phase2_first, drop_all, stale_first, fail_write, fail_sync;
static bool normal_waiting, drained_normal;
static unsigned raw_calls, phase1_calls, phase2_calls, file_flushes;
static rt_int32_t sem_timeouts[16];
static unsigned sem_timeout_count;
static char raw_packet[APP_LOG_CONTROL_SIZE], stale_packet[APP_LOG_CONTROL_SIZE];
static bool raw_pending;
static struct ulog_backend *control;
static unsigned char sys_buffer[512], data_buffer[1024];
static struct ulog_file_be sys_file, data_file;
static struct ulog_backend console;

static rt_thread_t rt_thread_self(void) { return current; }
static rt_thread_t rt_thread_find(const char *name)
{
    return strcmp(name, "ulog_async") == 0 ? &consumer : RT_NULL;
}
static rt_base_t rt_hw_interrupt_disable(void) { return irq_depth++; }
static void rt_hw_interrupt_enable(rt_base_t prev) { irq_depth = prev; }
static int rt_hw_interrupt_is_disabled(void) { return irq_depth != 0; }
static int rt_interrupt_get_nest(void) { return 0; }
static int rt_critical_level(void) { return 0; }
static rt_tick_t rt_tick_get(void) { return now; }
static rt_tick_t rt_tick_from_millisecond(rt_uint32_t ms) { return ms; }
static int rt_mutex_init(struct rt_mutex *m, const char *n, int f) { m->held = false; return 0; }
static int rt_mutex_take(struct rt_mutex *m, int timeout) { assert(!m->held); m->held = true; return 0; }
static void rt_mutex_release(struct rt_mutex *m) { assert(m->held); m->held = false; }
static void rt_mutex_detach(struct rt_mutex *m) { RT_UNUSED(m); }
static int rt_sem_init(struct rt_semaphore *s, const char *n, unsigned count, int f) { s->count = count; return 0; }
static void rt_sem_detach(struct rt_semaphore *s) { RT_UNUSED(s); }
static void rt_sem_control(struct rt_semaphore *s, int cmd, void *v) { s->count = 0; }
static void rt_sem_release(struct rt_semaphore *s) { ++s->count; }

static void ulog_raw(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(raw_packet, sizeof(raw_packet), fmt, ap);
    va_end(ap);
    assert(n == (int)sizeof(raw_packet) - 1);
    raw_pending = true;
    ++raw_calls;
}

static void deliver(const char *bytes, size_t len) {
    rt_thread_t old = current;
    current = &consumer;
    control->output(control, 7, "", RT_TRUE, bytes, len);
    current = old;
}

static rt_err_t rt_sem_take(struct rt_semaphore *s, rt_int32_t timeout) {
    uint32_t ticket;
    unsigned phase;
    if (sem_timeout_count < (sizeof(sem_timeouts) / sizeof(sem_timeouts[0])))
        sem_timeouts[sem_timeout_count++] = timeout;
    if (raw_pending) {
        raw_pending = false;
        assert(app_log_control_decode(raw_packet, sizeof(raw_packet), &ticket, &phase));
        if (phase == 1U) ++phase1_calls;
        else ++phase2_calls;
        if (stale_first) {
            stale_first = false;
            deliver(stale_packet, sizeof(stale_packet));
            assert(s->count == 0);
        }
        if (drop_first) {
            drop_first = false;
            /* Independent raw buffer can short-write, including missing
             * terminator. It must not acknowledge even a valid prefix. */
            deliver(raw_packet, sizeof(raw_packet) - 1U);
            assert(s->count == 0);
        } else if (drop_phase2_first && phase == 2U) {
            /* Simulate a high-priority caller whose phase 2 notice is cleared
             * by ulog_async_waiting_log()'s RT_IPC_CMD_RESET. */
            drop_phase2_first = false;
            assert(s->count == 0);
        } else if (!drop_all) {
            /* Reproduce the race: a preceding normal log was queued
             * after the first ordinary drain ended, before raw phase 1.
             * Only the next ordinary drain may deliver that log. */
            if (phase == 2U) {
                if (normal_waiting) {
                    normal_waiting = false;
                    drained_normal = true;
                }
                rt_thread_t old = current;
                current = &consumer;
                for (unsigned i = 0U; i < pending_log_count; ++i) {
                    sys_file.parent.output(&sys_file.parent, 3, "app", RT_FALSE,
                                           pending_logs[i], strlen(pending_logs[i]));
                }
                pending_log_count = 0U;
                current = old;
            }
            deliver(raw_packet, sizeof(raw_packet));
        }
    }
    if (!s->count) {
        now += (rt_tick_t)timeout;
        return -RT_ETIMEOUT;
    }
    --s->count;
    ++now;
    return RT_EOK;
}

static ulog_backend_t ulog_backend_find(const char *name) {
    if (!strcmp(name, "sys")) return &sys_file.parent;
    if (!strcmp(name, "data")) return &data_file.parent;
    return &console;
}
static int ulog_backend_register(ulog_backend_t be, const char *name, rt_bool_t color) {
    assert(!strcmp(name, "ufctrl"));
    control = be;
    return RT_EOK;
}
static void fake_flush(ulog_backend_t backend) {
    struct ulog_file_be *be = (struct ulog_file_be *)backend;
    assert(current == &consumer);
    assert(!normal_waiting);
    ++file_flushes;
    if (!fail_write) be->buf_ptr_now = be->file_buf;
}
static void fake_output(ulog_backend_t backend, rt_uint32_t level, const char *tag,
                        rt_bool_t raw, const char *log, rt_size_t len) {
    struct ulog_file_be *be = (struct ulog_file_be *)backend;
    assert((size_t)(be->buf_ptr_now - be->file_buf) + len < be->buf_size);
    memcpy(be->buf_ptr_now, log, len);
    be->buf_ptr_now += len;
}
static int fake_fsync(int fd) {
    assert(fd >= 0 && current == &consumer);
    return fail_sync ? -1 : 0;
}
#define fsync fake_fsync

#include "log_control.inc"

static void reset_files(void) {
    sys_file.buf_ptr_now = sys_file.file_buf;
    data_file.buf_ptr_now = data_file.file_buf;
    raw_calls = phase1_calls = phase2_calls = file_flushes = 0;
    drop_first = drop_phase2_first = drop_all = fail_write = fail_sync = stale_first = false;
    normal_waiting = drained_normal = raw_pending = false;
    sem_timeout_count = 0;
    pending_log_count = 0;
    copy_call_count = 0;
}

static void test_protocol(void) {
    char p[APP_LOG_CONTROL_SIZE];
    uint32_t ticket;
    unsigned phase;
    app_log_control_encode(p, UINT32_C(0xF1230ABC), 2);
    assert(app_log_control_decode(p, sizeof(p), &ticket, &phase));
    assert(ticket == UINT32_C(0xF1230ABC) && phase == 2);
    for (size_t n = 0; n < sizeof(p); ++n)
        assert(!app_log_control_decode(p, n, &ticket, &phase));
    p[13] = '3';
    assert(!app_log_control_decode(p, sizeof(p), &ticket, &phase));
}

static void test_barrier(void) {
    reset_files();
    normal_waiting = true;
    drop_first = true;
    sys_file.buf_ptr_now++;
    data_file.buf_ptr_now++;
    rt_tick_t start = now;
    assert(App_ulogFlush(1000) == RT_EOK);
    assert((now - start) < 30U);
    assert(drained_normal && phase1_calls == 2 && phase2_calls == 1 &&
           file_flushes == 2 && !s_flush_req_lock.held);
    memcpy(stale_packet, raw_packet, sizeof(stale_packet));

    reset_files();
    drop_phase2_first = true;
    sys_file.buf_ptr_now++;
    data_file.buf_ptr_now++;
    start = now;
    assert(App_ulogFlush(1000) == RT_EOK);
    assert((now - start) < 30U);
    assert(phase1_calls == 1 && phase2_calls == 2 &&
           file_flushes == 2 && !s_flush_req_lock.held);

    reset_files();
    stale_first = true;
    assert(App_ulogFlush(1000) == RT_EOK && file_flushes == 2);
    assert(phase1_calls == 1 && phase2_calls == 1);

    reset_files();
    drop_all = true;
    assert(App_ulogFlush(250) == -RT_ETIMEOUT && raw_calls == 5);
    assert(sem_timeout_count == 5 &&
           sem_timeouts[0] == 10 && sem_timeouts[1] == 20 &&
           sem_timeouts[2] == 50 && sem_timeouts[3] == 100 &&
           sem_timeouts[4] == 70);
    assert(!file_flushes && s_flush_control.ticket == 0 && !s_flush_req_lock.held);

    reset_files();
    sys_file.buf_ptr_now++;
    fail_write = true;
    assert(App_ulogFlush(500) == -RT_ERROR);
    assert(sys_file.buf_ptr_now != sys_file.file_buf);
    reset_files();
    fail_sync = true;
    assert(App_ulogFlush(500) == -RT_ERROR);
    reset_files();
    current = &consumer;
    assert(App_ulogFlush(500) == -RT_ERROR);
    current = &caller;
    assert(!raw_calls);
}

static void test_retained_records(void) {
    reset_files();
    app_make_reboot_record(&retained_reboot, APP_REBOOT_ASSERT, 42);
    retained_assert.magic = APP_ASSERT_MAGIC;
    retained_assert.tick = 42;
    s_boot_reboot = retained_reboot;
    s_boot_assert = retained_assert;
    s_boot_reboot_valid = s_boot_assert_valid = RT_TRUE;
    s_boot_logged = s_boot_assert_logged = s_boot_assert_expr_logged = RT_FALSE;

    current = &consumer;
    static const char boot[] = "I/app: BOOT app=1.0.0 rst=ASSERT";
    static const char as[] = "E/app: LAST ASSERT(tick=42): @f:5";
    static const char expr[] = "E/app: LAST ASSERT expr=x";
    sys_file.parent.output(&sys_file.parent, 6, "app", RT_FALSE, boot, sizeof(boot) - 1U);
    sys_file.parent.output(&sys_file.parent, 3, "app", RT_FALSE, as, sizeof(as) - 1U);
    current = &caller;
    assert(App_ulogFlush(500) == RT_EOK);
    assert(retained_reboot.magic == APP_REBOOT_MAGIC && retained_assert.magic == APP_ASSERT_MAGIC);

    current = &consumer;
    sys_file.parent.output(&sys_file.parent, 3, "app", RT_FALSE, expr, sizeof(expr) - 1U);
    current = &caller;
    fail_sync = true;
    assert(App_ulogFlush(500) == -RT_ERROR);
    assert(retained_reboot.magic == APP_REBOOT_MAGIC && retained_assert.magic == APP_ASSERT_MAGIC);
    fail_sync = false;
    App_setRebootReason(APP_REBOOT_OTA);
    assert(App_ulogFlush(500) == RT_EOK);
    assert(retained_reboot.magic == APP_REBOOT_MAGIC && retained_reboot.reason == APP_REBOOT_OTA);
    assert(retained_assert.magic == 0);

    retained_assert.magic = APP_ASSERT_MAGIC;
    s_asserting_thread = &other;
    s_asserting_tick = now;
    App_setRebootReason(APP_REBOOT_ASSERT);
    s_in_assert_log = RT_TRUE;
    app_recover_assert_thread(&caller);
    assert(retained_reboot.magic == APP_REBOOT_MAGIC);
    app_recover_assert_thread(&other);
    assert(retained_reboot.magic == 0 && retained_assert.magic == APP_ASSERT_MAGIC && !s_in_assert_log);
    s_asserting_thread = &other;
    s_asserting_tick = now;
    App_setRebootReason(APP_REBOOT_OTA);
    app_recover_assert_thread(&other);
    assert(retained_reboot.magic == APP_REBOOT_MAGIC && retained_reboot.reason == APP_REBOOT_OTA);

    /* APP_REBOOT_NONE clears any existing reboot slot and bumps epoch instead
     * of writing a dead magic record. */
    uint32_t prev_epoch = s_reboot_epoch;
    App_setRebootReason(APP_REBOOT_NONE);
    assert(retained_reboot.magic == 0U && s_reboot_epoch == prev_epoch + 1U);
    assert(!app_valid_reboot_record(&retained_reboot));

    /* Early assertion before ulog is ready still records valid CCM diagnostics. */
    reset_files();
    memset(&retained_reboot, 0, sizeof(retained_reboot));
    memset(&retained_assert, 0, sizeof(retained_assert));
    memset(&retained_alive, 0, sizeof(retained_alive));
    s_app_log_ready = RT_FALSE;
    current = &other;
    now = 123;
    app_record_assert_ccm("db_status == FDB_NO_ERR", "db_paras_init", 1052);
    current = &caller;
    assert(app_valid_assert_record(&retained_assert));
    assert(app_valid_reboot_record(&retained_reboot) && retained_reboot.reason == APP_REBOOT_ASSERT);
    assert(strcmp(retained_assert.func, "db_paras_init") == 0 && retained_assert.line == 1052U);
    assert(strcmp(retained_assert.ex, "db_status == FDB_NO_ERR") == 0);

    /* Boot cause resolution priority: reboot record > alive sentinel > POR. */
    AppAliveSentinel al;
    memset(&retained_reboot, 0, sizeof(retained_reboot));
    memset(&retained_assert, 0, sizeof(retained_assert));
    memset(&retained_alive, 0, sizeof(retained_alive));
    app_snapshot_boot_records(&al);
    assert(!s_boot_reboot_valid && !s_boot_assert_valid);
    assert(strcmp(app_resolve_boot_cause(&al), "POR") == 0);

    retained_alive.magic = APP_ALIVE_MAGIC;
    retained_alive.crc32 = app_crc32(&retained_alive, offsetof(AppAliveSentinel, crc32));
    app_snapshot_boot_records(&al);
    assert(!s_boot_reboot_valid && strcmp(app_resolve_boot_cause(&al), "WDT/PIN/EXT") == 0);
    retained_alive.crc32 ^= 1U;
    app_snapshot_boot_records(&al);
    assert(strcmp(app_resolve_boot_cause(&al), "POR") == 0);

    retained_alive.crc32 ^= 1U;
    app_make_reboot_record(&retained_reboot, APP_REBOOT_MSH, 500);
    app_snapshot_boot_records(&al);
    assert(s_boot_reboot_valid && strcmp(app_resolve_boot_cause(&al), "MSH") == 0);
    retained_reboot.crc32 ^= 1U;
    app_snapshot_boot_records(&al);
    assert(!s_boot_reboot_valid && strcmp(app_resolve_boot_cause(&al), "WDT/PIN/EXT") == 0);

    /* Full boot record persistence lifecycle via app_check_prev_assert() + BOOT line. */
    reset_files();
    s_boot_logged = s_boot_assert_logged = s_boot_assert_expr_logged = RT_FALSE;
    app_make_reboot_record(&retained_reboot, APP_REBOOT_ASSERT, 77);
    memset(&retained_assert, 0, sizeof(retained_assert));
    retained_assert.magic = APP_ASSERT_MAGIC;
    retained_assert.tick = 77;
    retained_assert.line = 9;
    strcpy(retained_assert.func, "fn");
    strcpy(retained_assert.ex, "cond");
    retained_assert.crc32 = app_crc32(&retained_assert, offsetof(AppAssertRecord, crc32));
    app_snapshot_boot_records(&al);
    assert(s_boot_reboot_valid && s_boot_assert_valid);
    queue_app_log("I/app: BOOT app=1.0.0(b1.0) boot=1.0.0 rst=ASSERT");
    app_check_prev_assert();
    fail_sync = true;
    assert(App_ulogFlush(500) == -RT_ERROR);
    assert(retained_reboot.magic == APP_REBOOT_MAGIC && retained_assert.magic == APP_ASSERT_MAGIC);
    /* Since fsync failed when those lines entered the buffer, the conservative
     * tracker leaves them unconfirmed until re-logged on a healthy flush/boot. */
    fail_sync = false;
    assert(App_ulogFlush(500) == RT_EOK);
    assert(retained_reboot.magic == APP_REBOOT_MAGIC && retained_assert.magic == APP_ASSERT_MAGIC);
    queue_app_log("I/app: BOOT app=1.0.0(b1.0) boot=1.0.0 rst=ASSERT");
    app_check_prev_assert();
    assert(App_ulogFlush(500) == RT_EOK);
    assert(retained_reboot.magic == 0U && retained_assert.magic == 0U);

    /* syswatch hook: SYSTEM_RESET records SYSWATCH; THREAD_KILL clears matching
     * ASSERT while keeping assert history and never clobbering OTA. */
    reset_files();
    app_syswatch_hook(SYSWATCH_EVENT_SYSTEM_RESET, &other);
    assert(app_valid_reboot_record(&retained_reboot) && retained_reboot.reason == APP_REBOOT_SYSWATCH);

    reset_files();
    retained_assert.magic = APP_ASSERT_MAGIC;
    s_asserting_thread = &other;
    s_asserting_tick = now;
    App_setRebootReason(APP_REBOOT_ASSERT);
    app_syswatch_hook(SYSWATCH_EVENT_THREAD_KILL, &other);
    assert(retained_reboot.magic == 0U && retained_assert.magic == APP_ASSERT_MAGIC);

    reset_files();
    s_asserting_thread = &other;
    s_asserting_tick = now;
    App_setRebootReason(APP_REBOOT_OTA);
    app_syswatch_hook(SYSWATCH_EVENT_THREAD_KILL, &other);
    assert(retained_reboot.magic == APP_REBOOT_MAGIC && retained_reboot.reason == APP_REBOOT_OTA);
}

static void test_usb_export_abort(void) {
    LogXfer lx;

    reset_files();
    memset(&lx, 0, sizeof(lx));
    drop_all = true;
    copy_logs_worker(&lx);
    assert(lx.abort == RT_TRUE && lx.fail_cnt == 1U && copy_call_count == 0U);

    reset_files();
    memset(&lx, 0, sizeof(lx));
    fail_sync = true;
    copy_logs_worker(&lx);
    assert(lx.abort == RT_TRUE && lx.fail_cnt == 1U && copy_call_count == 0U);

    reset_files();
    memset(&lx, 0, sizeof(lx));
    copy_logs_worker(&lx);
    assert(lx.abort == RT_FALSE && lx.fail_cnt == 0U && copy_call_count == 2U);
    assert(strcmp(copy_calls[0].prefix, "sys") == 0 && copy_calls[0].count == 24U && !copy_calls[0].add_header);
    assert(strcmp(copy_calls[1].prefix, "data") == 0 && copy_calls[1].count == 96U && copy_calls[1].add_header);
}

int main(void) {
    sys_file = (struct ulog_file_be){ {fake_output, fake_flush}, 3, sizeof(sys_buffer), true,
                                    sys_buffer, sys_buffer };
    data_file = (struct ulog_file_be){ {fake_output, fake_flush}, 4, sizeof(data_buffer), true,
                                     data_buffer, data_buffer };
    app_ulog_flush_init();
    assert(s_flush_hook_ready);
    test_protocol();
    test_barrier();
    test_retained_records();
    test_usb_export_abort();
    return 0;
}
