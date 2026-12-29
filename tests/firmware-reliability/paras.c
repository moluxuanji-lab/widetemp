// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdlib.h>
#include <setjmp.h>
#include <stdarg.h>
#include "host.h"
#include "led.h"
#include "config_store_flashdb.h"
#include "paras_internal.h"

struct rt_mutex { bool held; };
typedef struct rt_mutex *rt_mutex_t;
static struct rt_mutex snapshots;
static unsigned posts, publications, live_requests;
static bool fail_setting_write, skip_read, skip_read_after_write;
static unsigned blob_reads;
static unsigned fail_running, attempts;
static bool fail_record;
static void (*during_failure)(void);
static void (*during_success)(void);
static jmp_buf idle;
typedef int32_t rt_int32_t;
enum { RT_TICK_PER_SECOND = 1000, RT_ETIMEOUT = 20 };
static uint32_t test_tick = 10000U;
#define rt_tick_get() test_tick
#define rt_tick_from_millisecond(ms) ((uint32_t)(ms))
static bool paras_evt = true;
static bool boot_locked, transfer_active, state_busy;
static unsigned resets, deferrals;
enum { RT_EVENT_FLAG_OR = 1, RT_EVENT_FLAG_CLEAR = 2 };
static int receive(unsigned mask, unsigned options, int wait, unsigned *flags)
{
    if (posts & mask) {
        *flags = posts & mask;
        if (options & RT_EVENT_FLAG_CLEAR)
            posts &= ~mask;
        return RT_EOK;
    }
    if (!wait)
        return -RT_ETIMEOUT;
    if (wait < 0)
        longjmp(idle, 1);
    assert(wait == RT_TICK_PER_SECOND);
    skip_read = false;
    return -RT_ETIMEOUT;
}
#define rt_event_recv(evt, mask, flags, wait, out) receive(mask, flags, wait, out)
static unsigned critical_depth, timer_starts, forced_resets;
static bool timer_failure;
static struct { uint32_t BKP19R; } backup;
#define RTC (&backup)
#define __DSB() ((void)0)
static unsigned backup_access_enable_count;
#define HAL_PWR_EnableBkUpAccess() (++backup_access_enable_count)
#define rt_enter_critical() (++critical_depth)
#define rt_exit_critical() do { assert(critical_depth); --critical_depth; } while (0)
enum { RT_TIMER_FLAG_ONE_SHOT = 0, RT_TIMER_FLAG_HARD_TIMER = 0 };
struct rt_timer { void (*callback)(void *); uint32_t ticks, start; };
static void rt_timer_init(struct rt_timer *timer, const char *name,
                          void (*callback)(void *), void *arg, uint32_t ticks, int flags)
{
    assert(critical_depth && !flags && !arg && ticks == 5000);
    timer->callback = callback;
    timer->ticks = ticks;
}
static int rt_timer_start(struct rt_timer *timer)
{
    ++timer_starts;
    timer->start = test_tick;
    return timer_failure ? -RT_ERROR : RT_EOK;
}
#define boot_state_try_lock_for_reset() (boot_locked = !state_busy)
#define boot_state_unlock_after_reset() (boot_locked = false)
#define tftp_storage_busy() transfer_active
static void simulate_reset(void);
static void dispatch_reset(void);
#define rt_hw_cpu_reset dispatch_reset
static void resume_storage(unsigned delay);
#define rt_thread_mdelay resume_storage
static int take(rt_mutex_t lock, int wait)
{
    if (lock->held) {
        assert(!wait);
        return -RT_ERROR;
    }
    lock->held = true;
    return RT_EOK;
}

extern fdb_err_t __real_fdb_kv_set_blob(fdb_kvdb_t db, const char *key, fdb_blob_t blob);
extern size_t __real_fdb_blob_read(fdb_db_t db, fdb_blob_t blob);

fdb_err_t __wrap_fdb_kv_set_blob(fdb_kvdb_t db, const char *key, fdb_blob_t blob)
{
    assert(!snapshots.held);
    if (!strcmp(key, "kv_blob_running")) {
        ++attempts;
        if (fail_running) {
            --fail_running;
            if (during_failure)
                during_failure();
            return FDB_WRITE_ERR;
        }
    }
    if (fail_setting_write && strcmp(key, "kv_blob_setting") == 0)
        return FDB_WRITE_ERR;
    if (fail_record && strcmp(key, "kv_blob_record") == 0)
        return FDB_WRITE_ERR;
    const fdb_err_t err = __real_fdb_kv_set_blob(db, key, blob);
    if (err == FDB_NO_ERR && !strcmp(key, "kv_blob_running") && during_success)
        during_success();
    if (err == FDB_NO_ERR && skip_read_after_write &&
        (!strcmp(key, "cfg_v2_0") || !strcmp(key, "cfg_v2_1"))) {
        skip_read = true;
        skip_read_after_write = false;
    }
    return err;
}

size_t __wrap_fdb_blob_read(fdb_db_t db, fdb_blob_t blob)
{
    ++blob_reads;
    return skip_read ? blob->size : __real_fdb_blob_read(db, blob);
}

#define RT_WAITING_FOREVER (-1)
/* RT-Thread drops the whole expression when RT_USING_DEBUG is disabled. */
#define RT_ASSERT(condition) ((void)0)
#define rt_mutex_init(...) RT_EOK
#define rt_mutex_take take
#define rt_mutex_release(lock) ((lock)->held = false)
static bool event_failure;
static int post_event(unsigned flags)
{
    if (event_failure)
        return -RT_ERROR;
    posts |= flags;
    return RT_EOK;
}
#define rt_event_send(evt, flags) post_event(flags)
#define rt_memset memset
#define rt_memcmp memcmp
#define rt_memcpy memcpy
#define rt_strlen strlen
#define rt_strcmp strcmp
#define QEVT_INITIALIZER(sig) {sig}
#define rt_sprintf sprintf
#define rt_kprintf(...) ((void)0)
#define QTimeEvt_armX(...) ((void)0)
#define QF_PUBLISH(...) (++publications)
static void dispatch_live(QActive *ao, QEvt const *e);
#define QACTIVE_POST(ao, e, sender) dispatch_live(ao, e)
#define PARAS_PART_NAME "."
static char last_log[192];
static char log_history[1024];
static unsigned log_count;
static void capture_log(const char *fmt, ...)
{
    va_list ap;
    size_t used = strlen(log_history);
    ++log_count;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof(last_log), fmt, ap);
    va_end(ap);
    if (used < sizeof(log_history) - 1)
        snprintf(log_history + used, sizeof(log_history) - used, "%s;", last_log);
}
static void reset_logs(void)
{
    log_count = 0;
    last_log[0] = '\0';
    log_history[0] = '\0';
}
#undef LOG_W
#undef LOG_E
#define LOG_W(...) capture_log(__VA_ARGS__)
#define LOG_E(...) capture_log(__VA_ARGS__)
#define RT_USING_FINSH
#define RT_USING_ULOG
#define FINSH_THREAD_NAME "tshell"
/* App diagnostics are not part of this host harness. Capture the reason
 * setter so a denied serial reset cannot silently overwrite it. */
enum { APP_REBOOT_OTA = 4, APP_REBOOT_MSH = 5 };
static unsigned reason_writes, recorded_reason;
static void App_setRebootReason(unsigned reason)
{
    ++reason_writes;
    recorded_reason = reason;
}
#define App_ulogFlush(...) ((void)0)
#define qf_monitor_check_and_log(...) ((void)0)
static unsigned raw_resets;
static int interrupt_depth;
static struct { struct { const char *name; } parent; } reset_caller, *current_thread = &reset_caller;
#define rt_thread_self() current_thread
#define rt_interrupt_get_nest() interrupt_depth
#include "paras.inc"

static void dispatch_reset(void)
{
    if (timer_failure)
        __wrap_rt_hw_cpu_reset();
    else
        simulate_reset();
}

void __real_rt_hw_cpu_reset(void)
{
    if (reboot_armed)
        simulate_reset();
    else
        ++raw_resets;
}

static Paras *const me = &paras_inst;
static void simulate_reset(void)
{
    assert(reboot_armed);
    if (RTC->BKP19R == REBOOT_TIMEOUT_TAG) {
        ++forced_resets;
    } else {
        assert(production_db_lock.held && snapshots.held && boot_locked && !transfer_active && !posts);
        ++resets;
    }
    reboot_armed = false;
}
static void advance_ticks(uint32_t ticks)
{
    test_tick += ticks;
    if (reboot_armed && test_tick - reboot_timer.start >= reboot_timer.ticks)
        reboot_timer.callback(NULL);
}
static void resume_storage(unsigned delay)
{
    if (delay == 1000) {
        advance_ticks(delay);
        return;
    }
    assert(delay == 100 && ++deferrals <= 4 && !snapshots.held && !boot_locked);
    production_db_lock.held = false;
    transfer_active = false;
    state_busy = false;
}
static unsigned dirty_on_failure;
static void observe_dirty_failure(void)
{
    assert(wr_running_dirty);
    ++dirty_on_failure;
}
static void tick_during_success_once(void)
{
    during_success = NULL;
    ++me->running.run_time;
    paras_flash_post_running(me);
}
static void dispatch_live(QActive *ao, QEvt const *e)
{
    assert(ao == AO_Paras && (e->sig == PARAS_SET_REQ_SIG || e->sig == PARAS_RESET_SIG));
    assert(production_db_lock.held);
    ++live_requests;
    paras_active(me, e);
}

static int boot(void)
{
    if (me->db.parent.init_ok)
        assert(fdb_kvdb_deinit(&me->db) == FDB_NO_ERR);
    memset(me, 0, sizeof(*me));
    bool file = true;
    uint32_t sector = 4096, size = 16384;
    fdb_kvdb_control(&me->db, FDB_KVDB_CTRL_SET_SEC_SIZE, &sector);
    fdb_kvdb_control(&me->db, FDB_KVDB_CTRL_SET_MAX_SIZE, &size);
    fdb_kvdb_control(&me->db, FDB_KVDB_CTRL_SET_FILE_MODE, &file);
    posts = publications = live_requests = 0;
    int status = db_paras_init();
    if (!me->db.parent.init_ok) {
        fputs("FlashDB was not initialized with RT_ASSERT disabled\n", stderr);
        exit(EXIT_FAILURE);
    }
    return status;
}

static void save(const char *key, const void *data, size_t size)
{
    assert(fdb_write_kv_blob(me, key, data, size) == RT_EOK);
}

static void check_boot(void)
{
    fail_setting_write = true;
    assert(boot() != RT_EOK);
    assert(strcmp(fdb_kv_get(&me->db, KV_FIRST_NAME), "0") == 0);
    struct running prior = {.run_time = 700, .fault_time = 13, .reboot_times = 42};
    save(KV_RUNNING_BLOB_NAME, &prior, sizeof(prior));
    fail_setting_write = false;
    assert(boot() == RT_EOK);
    assert(me->running.run_time == 700 && me->running_ready && legacy_setting_ready);
    assert(strcmp(fdb_kv_get(&me->db, KV_FIRST_NAME), "1") == 0);

    // Old firmware could publish "complete" before the last record existed.
    me->setting.detector_count = 3;
    memset(me->setting.project_name, 0, sizeof(me->setting.project_name));
    strcpy(me->setting.project_name, "SiteB");
    save(KV_SETTING_BLOB_NAME, &me->setting, sizeof(me->setting));
    assert(fdb_kv_del(&me->db, KV_RECORD_BLOB_NAME) == FDB_NO_ERR);
    assert(boot() == RT_EOK);
    assert(strcmp(me->setting.project_name, "SiteB") == 0 && me->running.reboot_times == 42);
    assert(boot() == RT_EOK && strcmp(me->setting.project_name, "SiteB") == 0);

    skip_read = true;
    assert(boot() != RT_EOK && !me->running_ready && !legacy_setting_ready);
    ConfigStore out;
    assert(paras_production_config_read(&out) == CONFIG_STORE_IO_ERROR);
    assert(paras_production_config_write(&config_store_default) == CONFIG_STORE_IO_ERROR);
    ++me->running.reboot_times;
    paras_flash_post_running(me);
    recover_running(me);
    assert(!wr_running_ready);
    skip_read = false;
    recover_running(me);
    assert(wr_running_ready && wr_running.reboot_times == 43);
    ++me->running.run_time;
    paras_flash_post_running(me);
    paras_flash_post_running(me);
    assert(me->running_ready && wr_running.run_time == 701 && wr_running.reboot_times == 43);
    assert(boot() == RT_EOK && strcmp(me->setting.project_name, "SiteB") == 0 && me->running.run_time == 700);
}

static void check_replacement(void)
{
    unsigned char bad[sizeof(struct setting) + 1] = {0};
    for (size_t n = sizeof(bad) - 2; n <= sizeof(bad); n += 2) {
        save(KV_SETTING_BLOB_NAME, bad, n);
        assert(boot() != RT_EOK && !legacy_setting_ready && me->running_ready);
        struct fdb_kv kv;
        assert(fdb_kv_get_obj(&me->db, KV_SETTING_BLOB_NAME, &kv) && kv.value_len == n);
    }
    memset(bad, 0xff, sizeof(bad));
    save(KV_SETTING_BLOB_NAME, bad, sizeof(struct setting));
    assert(boot() != RT_EOK && !legacy_setting_ready);
    struct setting raw;
    struct fdb_blob blob;
    assert(fdb_kv_get_blob(&me->db, KV_SETTING_BLOB_NAME,
                           fdb_blob_make(&blob, &raw, sizeof(raw))) == sizeof(raw));
    assert(memcmp(&raw, bad, sizeof(raw)) == 0);
    ParasSetEvt req = {.super = {PARAS_SET_REQ_SIG}, .setting = me->setting};
    req.setting.bright = 52;
    for (unsigned flags = 0; flags < 255; ++flags) {
        const unsigned all = CFG_CHG_SMOKE_PRE | CFG_CHG_TEMP_WARN | CFG_CHG_TEMP_ALARM |
                             CFG_CHG_DET_MASK | CFG_CHG_BMS_MASK | CFG_CHG_PROJECT | CFG_CHG_BRIGHT;
        if ((flags & all) == all) continue;
        req.change_flags = flags;
        paras_active(me, &req.super);
        assert(me->setting.bright == 7 && !posts && !publications);
    }
    req.change_flags = CFG_CHG_ALL;
    req.setting.tempAlarm = req.setting.tempWarn;
    paras_active(me, &req.super);
    assert(!posts && !publications);
    req.setting.tempAlarm = FIRE_LEVEL2_THRESH;
    paras_active(me, &req.super);
    assert(posts == PFLAG_SETTING && publications == 1 && !setting_baseline_ready());
    struct setting stale = wr_setting;
    req.setting.bright = 53;
    paras_active(me, &req.super);
    write_legacy_setting(me, &stale);
    assert(!setting_baseline_ready());
    fail_setting_write = true;
    reset_logs();
    assert(write_legacy_setting(me, &wr_setting) != RT_EOK);
    assert(log_count == 2 && strstr(log_history, "legacy setting write failed") &&
           strstr(log_history, "kv_blob_setting"));
    fail_setting_write = false;
    assert(!setting_baseline_ready());
    skip_read = true;
    write_legacy_setting(me, &wr_setting);
    assert(!setting_baseline_ready());
    skip_read = false;
    assert(write_legacy_setting(me, &wr_setting) == RT_EOK);
    assert(setting_baseline_ready());
    assert(boot() == RT_EOK && me->setting.bright == 53);
}

static void drain_worker(void)
{
    if (!setjmp(idle))
        paras_flash_thread_entry(me);
}

static void tick_during_write(void)
{
    ++me->running.run_time;
    paras_flash_post_running(me);
}

static void reset_during_write(void)
{
    paras_active(me, &(QEvt){PARAS_RESET_SIG});
}

static void check_retry(void)
{
    assert(boot() == RT_EOK);
    me->running.run_time = 456;
    attempts = 0;
    fail_running = 2;
    paras_flash_post_running(me);
    drain_worker();
    assert(attempts == 2 && wr_running_dirty);
    fail_running = 1;
    ++me->running.run_time;
    paras_flash_post_running(me);
    drain_worker();
    assert(attempts == 4 && !wr_running_dirty);
    assert(boot() == RT_EOK && me->running.run_time == 457);
    fail_running = 1;
    during_failure = tick_during_write;
    paras_flash_post_running(me);
    drain_worker();
    assert(!wr_running_dirty && boot() == RT_EOK && me->running.run_time == 458);
    fail_running = 1;
    during_failure = reset_during_write;
    paras_flash_post_running(me);
    drain_worker();
    during_failure = NULL;
    assert(!wr_running_dirty && boot() == RT_EOK && !me->running.run_time);

    /* Issue #82: dirty must remain set across a failed write and be cleared
     * only after the retried write succeeds. */
    assert(boot() == RT_EOK);
    me->running.run_time = 500;
    dirty_on_failure = 0;
    fail_running = 1;
    during_failure = observe_dirty_failure;
    paras_flash_post_running(me);
    drain_worker();
    during_failure = NULL;
    assert(dirty_on_failure == 1 && !wr_running_dirty);
    assert(boot() == RT_EOK && me->running.run_time == 500);

    /* A tick posted while a write is in flight must not be cleared by that
     * older write's success; the newer snapshot is written next. */
    me->running.run_time = 600;
    during_success = tick_during_success_once;
    paras_flash_post_running(me);
    drain_worker();
    during_success = NULL;
    assert(!wr_running_dirty && boot() == RT_EOK && me->running.run_time == 601);

    /* A failed record write is checked and logged with its key. */
    me->running.run_time = 700;
    fail_record = true;
    reset_logs();
    paras_flash_post_reset_all(me);
    drain_worker();
    fail_record = false;
    assert(log_count > 0 && strstr(log_history, "kv_blob_record"));
    assert(boot() == RT_EOK && me->running.run_time == 700);
}

static void check_recover_lock_busy(void)
{
    skip_read = true;
    assert(boot() != RT_EOK && !me->running_ready);
    struct running prior = {.run_time = 800, .fault_time = 20, .reboot_times = 5};
    save(KV_RUNNING_BLOB_NAME, &prior, sizeof(prior));
    ++me->running.reboot_times;
    paras_flash_post_running(me);
    assert(wr_running_dirty && !wr_running_ready);

    test_tick += 10 * RT_TICK_PER_SECOND;
    production_db_lock.held = true;
    reset_logs();
    assert(!recover_running(me));
    assert(!wr_running_ready && wr_running_dirty && wr_running.reboot_times == 1);
    assert(log_count == 1 && strstr(last_log, "database busy"));
    production_db_lock.held = false;
    skip_read = false;
    assert(recover_running(me));
    assert(wr_running_ready && wr_running_dirty);
    assert(wr_running.reboot_times == 6 && wr_running.run_time == 800);
    assert(me->running.reboot_times == 1);
    assert(boot() == RT_EOK && me->running.reboot_times == 5);
}

static void check_recover_database_unavailable(void)
{
    skip_read = true;
    assert(boot() != RT_EOK && !me->running_ready);
    struct running prior = {.run_time = 810, .fault_time = 21, .reboot_times = 7};
    save(KV_RUNNING_BLOB_NAME, &prior, sizeof(prior));
    ++me->running.reboot_times;
    paras_flash_post_running(me);
    assert(wr_running_dirty && !wr_running_ready);

    test_tick += 10 * RT_TICK_PER_SECOND;
    bool saved_init = me->db.parent.init_ok;
    me->db.parent.init_ok = false;
    reset_logs();
    assert(!recover_running(me));
    assert(!wr_running_ready && wr_running_dirty && wr_running.reboot_times == 1);
    assert(log_count == 1 && strstr(last_log, "database unavailable"));
    me->db.parent.init_ok = saved_init;
    skip_read = false;
    assert(recover_running(me));
    assert(wr_running_ready && wr_running_dirty);
    assert(wr_running.reboot_times == 8 && wr_running.run_time == 810);
    assert(me->running.reboot_times == 1);
    assert(boot() == RT_EOK && me->running.reboot_times == 7);
}

static void check_maintenance(void)
{
    struct setting saved = me->setting, bad;
    memset(&bad, 0xff, sizeof(bad));
    save(KV_SETTING_BLOB_NAME, &bad, sizeof(bad));
    uint8_t corrupt[CONFIG_STORE_RECORD_SIZE] = {0};
    save("cfg_v2_1", corrupt, sizeof(corrupt));
    assert(boot() != RT_EOK && !allow_full_replacement);
    assert(paras_production_config_write(&config_store_default) == CONFIG_STORE_IO_ERROR);
    assert(fdb_kv_del(&me->db, "cfg_v2_1") == FDB_NO_ERR);
    save(KV_FIRST_NAME, "0", 1);
    assert(boot() != RT_EOK && !allow_full_replacement);
    assert(paras_production_config_write(&config_store_default) == CONFIG_STORE_IO_ERROR);
    save(KV_FIRST_NAME, "1", 1);
    assert(boot() != RT_EOK && allow_full_replacement);
    ConfigStore next = config_store_default, out;
    me->super.prio = 1;
    assert(paras_production_config_read(&out) == CONFIG_STORE_IO_ERROR);

    /* Issue #78: full Modbus FC16 creates the production bank from an
     * untrusted legacy setting when the production domain is verified empty. */
    const uint8_t fc16_bright8[] = {
        0, 1, 0, 0, 0, 37, 1, 16, 1, 0x10, 0, 15, 30,
        1, 44, 0, 80, 0, 120, 0, 8, 0, 0, 0, 0, 0, 8,
        'W', 'i', 'd', 'e', 'T', 'e', 'm', 'p', 0, 0, 0, 0, 0, 0, 0, 0
    };
    uint8_t reply[CONFIG_STORE_REPLY_CAPACITY];
    live_requests = publications = posts = 0;
    assert(config_store_reply(fc16_bright8, sizeof(fc16_bright8),
                              paras_production_config_read, paras_production_config_write,
                              reply) == 12);
    assert(reply[7] == 16 && me->setting.bright == 8 && publications == 1 &&
           posts == 0 && live_requests == 1 && !allow_full_replacement);
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK && out.brightness == 8);

    /* A fresh untrusted-legacy/empty-production boot also accepts a single
     * shell/app field edit, persisting defaults plus that edit as a real bank. */
    assert(fdb_kv_del(&me->db, "cfg_v2_0") == FDB_NO_ERR);
    save(KV_SETTING_BLOB_NAME, &bad, sizeof(bad));
    save(KV_FIRST_NAME, "1", 1);
    assert(boot() != RT_EOK && allow_full_replacement);
    assert(paras_production_config_read(&out) == CONFIG_STORE_IO_ERROR);
    me->super.prio = 1;
    live_requests = publications = posts = 0;
    assert(shell_update(false, "bright", "8") == CONFIG_STORE_OK);
    assert(me->setting.bright == 8 && publications == 1 && posts == 0 &&
           live_requests == 1 && !allow_full_replacement && setting_baseline_ready());
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK && out.brightness == 8);

    next.brightness = 101;
    assert(paras_production_config_write(&next) == CONFIG_STORE_INVALID);
    next.brightness = 8;
    production_db_lock.held = true;
    assert(shell_update(false, "bright", "8") == CONFIG_STORE_BUSY);
    assert(paras_production_config_write(&next) == CONFIG_STORE_BUSY);
    production_db_lock.held = false;
    assert(paras_production_config_write(&next) == CONFIG_STORE_OK);
    assert(!legacy_setting_ready && setting_baseline_ready() && !allow_full_replacement);
    assert(me->setting.bright == 8);
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK && out.brightness == 8);
    assert(boot() != RT_EOK && setting_source == SETTING_PRODUCTION && me->setting.bright == 8);
    assert(!legacy_setting_ready && setting_baseline_ready());
    me->super.prio = 1;
    assert(shell_update(false, "bright", "65543") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "bright", "-1") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "warn", "120") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "node", "BA") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "dmask", "0x1f") == CONFIG_STORE_OK);
    assert(shell_update(false, "node", "b") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "cabinet", "2") == CONFIG_STORE_INVALID);
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK);
    assert(out.brightness == 8 && out.detector_mask == 31);
    assert(shell_update(false, "count", "0") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "count", "9") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "count", "2") == CONFIG_STORE_OK);
    assert(shell_update(false, "project", "Bad Name") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "project", "") == CONFIG_STORE_INVALID);
    assert(shell_update(false, "project", "Site-X") == CONFIG_STORE_OK);
    assert(boot() != RT_EOK && me->setting.detector_mask == 31);
    assert(installed_detectors(me->setting.detector_count) == 2);
    assert(strcmp(me->setting.project_name, "Site-X") == 0);
    assert(strcmp(me->record.local, "Site-X") == 0);
    me->super.prio = 1;
    assert(shell_update(true, NULL, NULL) == CONFIG_STORE_OK);
    assert(posts == PFLAG_RESET_ALL && me->setting.bright == 7);
    drain_worker();
    assert(boot() != RT_EOK && me->setting.bright == 7 && !me->setting.detector_mask);
    assert(strcmp(me->setting.project_name, "WideTemp") == 0);
    assert(fdb_kv_del(&me->db, "cfg_v2_1") == FDB_NO_ERR);
    save(KV_SETTING_BLOB_NAME, &saved, sizeof(saved));
    assert(fdb_kv_del(&me->db, "cfg_v2_0") == FDB_NO_ERR);
    assert(boot() == RT_EOK);
}

static void check_production(void)
{
    ConfigStore next = config_store_default;
    assert(paras_production_config_write(&next) == CONFIG_STORE_OK);
    assert(boot() == RT_EOK && setting_source == SETTING_PRODUCTION);
    write_legacy_setting(me, &me->setting);
    struct setting saved;
    assert(fdb_read_kv_blob(me, KV_SETTING_BLOB_NAME, &saved, sizeof(saved)) == RT_EOK);
    assert(saved.bright == 53);
    uint8_t bad[CONFIG_STORE_RECORD_SIZE] = {0};
    save("cfg_v2_0", bad, sizeof(bad));
    save("cfg_v2_1", bad, sizeof(bad));
    assert(boot() == RT_EOK && setting_source == SETTING_RECOVERY);
    ParasSetEvt req = {.super = {PARAS_SET_REQ_SIG}, .setting = saved, .change_flags = CFG_CHG_ALL};
    paras_active(me, &req.super);
    paras_active(me, &(QEvt){PARAS_RESET_SIG});
    assert(!posts && !publications && me->setting.bright == 7);
}

/* Start in recovery with both slots damaged, as left by check_production.
 * Model an uncertain first save whose committed record becomes visible later. */
static void check_delayed_confirmation(void)
{
    ConfigStore next = config_store_default, out;
    next.brightness = 8;
    me->super.prio = 1;
    me->running.run_time = 456;
    assert(setting_source == SETTING_RECOVERY && !production_config_cache.persisted);
    config_store_cache_commit(&production_config_cache, CONFIG_STORE_IO_ERROR, &next);
    production_config_cache.verify_mask = 1;
    assert(paras_production_config_read(&out) == CONFIG_STORE_IO_ERROR);
    assert(paras_production_config_write(&next) == CONFIG_STORE_IO_ERROR);
    assert(!live_requests && !posts && !publications && setting_source == SETTING_RECOVERY);

    assert(config_store_flashdb_save_domain(&me->db, CONFIG_STORE_FLASHDB_PRODUCTION, &next)
           == CONFIG_STORE_OK);
    test_tick += 1000U;
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK && out.brightness == 8);
    assert(setting_source == SETTING_PRODUCTION && me->setting.bright == 8);
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK && out.brightness == 8);
    assert(live_requests == 1 && publications == 1 && !posts && me->running.run_time == 456);
    assert(shell_update(false, "bright", "9") == CONFIG_STORE_OK);
    assert(boot() == RT_EOK && me->setting.bright == 9);
}

/* Gaps #1, #6, #9, #22 & Residual Risk #15 cooldown. */
static void check_pending_end_to_end_and_cooldown(void)
{
    assert(boot() == RT_EOK && setting_source == SETTING_PRODUCTION);
    me->super.prio = 1;
    me->running.run_time = 777;
    ConfigStore out;

    /* Gap #6 & Risk #15: uncertain FC16 -> cooldown skips SPI -> late FC03 confirms once. */
    const uint8_t fc16[] = {
        0, 1, 0, 0, 0, 37, 1, 16, 1, 0x10, 0, 15, 30,
        1, 44, 0, 80, 0, 120, 0, 8, 0, 0, 0, 0, 0, 21,
        'W', 'i', 'd', 'e', 'T', 'e', 'm', 'p', 0, 0, 0, 0, 0, 0, 0, 0
    };
    const uint8_t fc03[] = {0, 2, 0, 0, 0, 6, 1, 3, 1, 0x10, 0, 15};
    uint8_t reply[CONFIG_STORE_REPLY_CAPACITY];
    test_tick = 20000U;
    skip_read_after_write = true;
    live_requests = posts = publications = 0;
    assert(config_store_reply(fc16, sizeof(fc16), paras_production_config_read,
                              paras_production_config_write, reply) == 9);
    assert(reply[7] == 0x90 && reply[8] == 4);
    assert(production_config_cache.verify_pending && !live_requests && !posts);

    /* Gap #9: shell_update set/reset must reject while verify_pending is true. */
    assert(shell_update(false, "bright", "30") == CONFIG_STORE_IO_ERROR);
    assert(shell_update(true, NULL, NULL) == CONFIG_STORE_IO_ERROR);

    /* Risk #15: first FC03 after failed FC16 checks FlashDB immediately and arms
     * cooldown; immediate repeated FC03 within 1000 ms skips FlashDB read. */
    blob_reads = 0;
    assert(config_store_reply(fc03, sizeof(fc03), paras_production_config_read,
                              paras_production_config_write, reply) == 9);
    assert(reply[7] == 0x83 && reply[8] == 4 && blob_reads > 0);
    blob_reads = 0;
    assert(config_store_reply(fc03, sizeof(fc03), paras_production_config_read,
                              paras_production_config_write, reply) == 9);
    assert(reply[7] == 0x83 && reply[8] == 4 && blob_reads == 0);

    /* After cooldown expires and fault clears, FC03 confirms and publishes once. */
    skip_read = false;
    test_tick += 1000U;
    assert(config_store_reply(fc03, sizeof(fc03), paras_production_config_read,
                              paras_production_config_write, reply) == sizeof(reply));
    assert(blob_reads > 0 && reply[22] == 21 && !production_config_cache.verify_pending);
    assert(live_requests == 1 && publications == 1 && !posts && me->setting.bright == 21);

    /* Gap #1: pending paras reset must apply defaults once WITHOUT replaying reset event. */
    skip_read_after_write = true;
    live_requests = posts = publications = 0;
    assert(shell_update(true, NULL, NULL) == CONFIG_STORE_IO_ERROR);
    assert(production_config_cache.verify_pending && !live_requests && !posts);
    skip_read = false;
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK && out.brightness == 7);
    assert(live_requests == 1 && publications == 1 && posts == 0 && me->running.run_time == 777);

    /* Gap #22: uncertain legacy-replacement write revokes allow_full_replacement. */
    struct setting bad;
    memset(&bad, 0xff, sizeof(bad));
    save(KV_SETTING_BLOB_NAME, &bad, sizeof(bad));
    assert(fdb_kv_del(&me->db, "cfg_v2_0") == FDB_NO_ERR);
    assert(fdb_kv_del(&me->db, "cfg_v2_1") == FDB_NO_ERR);
    save(KV_FIRST_NAME, "1", 1);
    assert(boot() != RT_EOK && allow_full_replacement);
    ConfigStore rep = config_store_default;
    rep.brightness = 13;
    test_tick += 1000U;
    skip_read_after_write = true;
    assert(paras_production_config_write(&rep) == CONFIG_STORE_IO_ERROR);
    assert(production_config_cache.verify_pending && !allow_full_replacement);
    assert(paras_production_config_write(&rep) == CONFIG_STORE_IO_ERROR);
    skip_read = false;
    assert(boot() != RT_EOK && setting_source == SETTING_PRODUCTION && me->setting.bright == 13);
}

/* B7 host part: verify paras_get_status_snapshot() NULL guard, lock-busy guard,
 * and full field copy without changing production lock semantics. */
static void check_status_snapshot(void)
{
    ParasStatusSnapshot snap;
    assert(!paras_get_status_snapshot(NULL));
    snapshots.held = true;
    assert(!paras_get_status_snapshot(&snap));
    snapshots.held = false;

    strncpy(me->record.name, "UnitCtrl", sizeof(me->record.name));
    strncpy(me->record.local, "Rack-B", sizeof(me->record.local));
    wr_running.run_time = 12345;
    wr_running.fault_time = 678;
    wr_running.reboot_times = 99;
    wr_running_ready = true;
    memset(me->setting.project_name, 0, sizeof(me->setting.project_name));
    strcpy(me->setting.project_name, "SiteB");
    me->setting.detector_count = 2;
    me->setting.bright = 44;
    me->setting.smokepre = 350;
    me->setting.tempWarn = 75;
    me->setting.tempAlarm = 115;
    me->setting.detector_mask = 0x55;
    me->setting.bms_mask = 1;

    memset(&snap, 0, sizeof(snap));
    assert(paras_get_status_snapshot(&snap));
    assert(strcmp(snap.name, "UnitCtrl") == 0 && strcmp(snap.local, "SiteB") == 0);
    assert(snap.detector_count == 2);
    assert(snap.run_time == 12345 && snap.fault_time == 678 && snap.reboot_times == 99);
    assert(snap.running_ready && snap.bright == 44);
    assert(snap.smokepre == 350 && snap.tempWarn == 75 && snap.tempAlarm == 115);
    assert(snap.detector_mask == 0x55 && snap.bms_mask == 1);

    /* Non-zero tail byte invalidates project_name and must fall back to record.local. */
    me->setting.project_name[7] = 'x';
    memset(&snap, 0, sizeof(snap));
    assert(paras_get_status_snapshot(&snap));
    assert(strcmp(snap.local, "Rack-B") == 0 && snap.detector_count == 2);
    memset(me->setting.project_name, 0, sizeof(me->setting.project_name));
    strcpy(me->setting.project_name, "SiteB");
}

/* B8: cover storage_suspect cooldown branch in paras_production_config_read(). */
static void check_storage_suspect_cooldown(void)
{
    assert(boot() != RT_EOK && setting_source == SETTING_PRODUCTION);
    ConfigStore out;
    ConfigStore next = config_store_default;
    next.brightness = 27;
    test_tick = 30000U;
    live_requests = 0;

    /* Put cache in storage_suspect state via a rejected write precondition
     * (verify_mask == 0) while active storage is temporarily inconsistent. */
    uint8_t saved_rec[CONFIG_STORE_RECORD_SIZE];
    struct fdb_blob blob;
    assert(fdb_kv_get_blob(&me->db, "cfg_v2_0",
                           fdb_blob_make(&blob, saved_rec, sizeof(saved_rec))) == sizeof(saved_rec));
    assert(fdb_kv_del(&me->db, "cfg_v2_0") == FDB_NO_ERR);
    assert(paras_production_config_write(&next) == CONFIG_STORE_IO_ERROR);
    assert(!production_config_cache.verify_pending && production_config_cache.storage_suspect);

    /* 1st FC03 hits FlashDB, fails, and arms the 1000 ms cooldown. */
    blob_reads = 0;
    assert(paras_production_config_read(&out) == CONFIG_STORE_IO_ERROR);
    assert(blob_reads == 0 || production_config_cache.storage_suspect);
    /* Re-read immediately after setting suspect with a corrupt slot present so
     * FlashDB actually calls fdb_blob_read on the first recheck. */
    uint8_t corrupt[CONFIG_STORE_RECORD_SIZE] = {0};
    assert(__real_fdb_kv_set_blob(&me->db, "cfg_v2_0",
                                  fdb_blob_make(&blob, corrupt, sizeof(corrupt))) == FDB_NO_ERR);
    test_tick += 1000U;
    blob_reads = 0;
    assert(paras_production_config_read(&out) == CONFIG_STORE_IO_ERROR);
    assert(blob_reads > 0 && production_config_cache.storage_suspect);

    /* Immediate 2nd read at the same tick must skip FlashDB completely. */
    blob_reads = 0;
    assert(paras_production_config_read(&out) == CONFIG_STORE_IO_ERROR);
    assert(blob_reads == 0 && production_config_cache.storage_suspect);

    /* Restore original record; after cooldown expires, read clears suspect
     * without publishing a new live apply event. */
    assert(__real_fdb_kv_set_blob(&me->db, "cfg_v2_0",
                                  fdb_blob_make(&blob, saved_rec, sizeof(saved_rec))) == FDB_NO_ERR);
    test_tick += 1000U;
    blob_reads = 0;
    assert(paras_production_config_read(&out) == CONFIG_STORE_OK && out.brightness == 13);
    assert(blob_reads > 0 && !production_config_cache.storage_suspect && live_requests == 0);
}

static void reboot_during_write(void)
{
    during_success = NULL;
    assert(production_db_lock.held && !resets);
    paras_request_reboot(0);
    tick_during_success_once();
    assert(!resets);
}

static void check_reboot_sync(void)
{
    assert(boot() == RT_EOK);
    const uint64_t before = me->running.run_time;
    during_success = reboot_during_write;
    paras_flash_post_running(me);
    drain_worker();
    assert(resets == 1 && !wr_running_dirty);
    assert(boot() == RT_EOK && me->running.run_time == before + 1);

    fail_running = 1;
    ++me->running.run_time;
    paras_flash_post_running(me);
    paras_request_reboot(0);
    drain_worker();
    assert(resets == 2 && !wr_running_dirty && boot() == RT_EOK);
    assert(me->running.run_time == before + 2);
    production_db_lock.held = true;
    paras_request_reboot(0);
    drain_worker();
    transfer_active = true;
    paras_request_reboot(0);
    assert(!paras_reboot_pending());
    transfer_active = false;
    assert(paras_reserve_reboot() && !paras_reserve_reboot());
    paras_start_reserved_reboot(0);
    transfer_active = true;
    drain_worker();
    state_busy = true;
    paras_request_reboot(0);
    drain_worker();
    assert(deferrals == 3 && resets == 5 && !boot_locked);

    fail_running = 2;
    ++me->running.run_time;
    paras_flash_post_running(me);
    paras_request_reboot(0);
    drain_worker();
    assert(resets == 6 && wr_running_dirty && strstr(last_log, "not persisted"));
    assert(boot() == RT_EOK && me->running.run_time == before + 2);

    during_success = tick_during_success_once;
    ++me->running.run_time;
    paras_flash_post_running(me);
    paras_request_reboot(0);
    paras_request_reboot(0);
    drain_worker();
    assert(resets == 7 && deferrals == 4 && !wr_running_dirty);
    assert(boot() == RT_EOK && me->running.run_time == before + 4);
    skip_read = true;
    assert(boot() != RT_EOK);
    ++me->running.run_time;
    paras_flash_post_running(me);
    fail_running = 1;
    attempts = 0;
    paras_request_reboot(0);
    drain_worker();
    assert(attempts == 2 && !wr_running_dirty && resets == 8);
    assert(boot() == RT_EOK && me->running.run_time == before + 5);
}

static void check_reboot_deadline(void)
{
    const unsigned starts = timer_starts;
    const uint32_t saved_tick = test_tick;
    const int saved_prio = me->super.prio;
    assert(boot() == RT_EOK);
    test_tick = UINT32_MAX - 2000;
    production_db_lock.held = true;
    paras_request_reboot(1000);
    advance_ticks(3999);
    paras_request_reboot(0);
    assert(timer_starts == starts + 1 && !forced_resets && paras_reboot_pending());
    assert(paras_production_config_write(&config_store_default) == CONFIG_STORE_BUSY);
    production_db_lock.held = false;
    assert(paras_production_config_write(&config_store_default) == CONFIG_STORE_BUSY);
    me->super.prio = 1;
    assert(paras_shell_commit(true, NULL, NULL, NULL) == CONFIG_STORE_BUSY);
    const uint64_t before = me->running.run_time;
    QEvt tick = {PARAS_TICK_SIG};
    paras_active(me, &tick);
    assert(me->running.run_time == before);
    production_db_lock.held = true;
    advance_ticks(1);
    assert(forced_resets == 1 && RTC->BKP19R == REBOOT_TIMEOUT_TAG);
    production_db_lock.held = false;
    reset_logs();
    assert(boot() == RT_EOK && !RTC->BKP19R && strstr(log_history, "deadline expired"));
    paras_evt = false;
    paras_request_reboot(0);
    advance_ticks(5000);
    assert(forced_resets == 2);
    paras_evt = true;
    assert(boot() == RT_EOK);
    timer_failure = true;
    reset_caller.parent.name = FINSH_THREAD_NAME;
    __wrap_rt_hw_cpu_reset();
    assert(forced_resets == 3 && !critical_depth && !paras_reboot_pending());
    timer_failure = false;
    assert(boot() == RT_EOK);
    reset_caller.parent.name = "worker";
    __wrap_rt_hw_cpu_reset();
    reset_caller.parent.name = FINSH_THREAD_NAME;
    interrupt_depth = 1;
    __wrap_rt_hw_cpu_reset();
    interrupt_depth = 0;
    current_thread = NULL;
    __wrap_rt_hw_cpu_reset();
    current_thread = &reset_caller;
    assert(raw_resets == 3 && !paras_reboot_pending());
    event_failure = true;
    __wrap_rt_hw_cpu_reset();
    event_failure = false;
    assert(paras_reboot_pending() && strstr(last_log, "worker unavailable"));
    advance_ticks(5000);
    assert(forced_resets == 4 && raw_resets == 3);
    assert(boot() == RT_EOK);
    me->super.prio = saved_prio;
    test_tick = saved_tick;
}

static void check_msh_reason_reservation(void)
{
    reset_caller.parent.name = FINSH_THREAD_NAME;
    recorded_reason = APP_REBOOT_OTA;
    const unsigned before = reason_writes, starts = timer_starts;
    transfer_active = true;
    __wrap_rt_hw_cpu_reset();
    assert(recorded_reason == APP_REBOOT_OTA && reason_writes == before &&
           timer_starts == starts && !paras_reboot_pending());
    transfer_active = false;
    assert(paras_reserve_reboot());
    __wrap_rt_hw_cpu_reset();
    assert(recorded_reason == APP_REBOOT_OTA && reason_writes == before &&
           timer_starts == starts && reboot_reserved);
    paras_cancel_reboot();
    __wrap_rt_hw_cpu_reset();
    assert(recorded_reason == APP_REBOOT_MSH && reason_writes == before + 1 &&
           timer_starts == starts + 1 && reboot_armed);
    __wrap_rt_hw_cpu_reset();
    assert(reason_writes == before + 1 && timer_starts == starts + 1);
    advance_ticks(5000);
    assert(!paras_reboot_pending());
}

int main(void)
{
#ifdef _WIN32
    assert(_set_fmode(_O_BINARY) == 0);
#endif
    paras_wlock = &snapshots;
    check_boot();
    check_retry();
    check_reboot_sync();
    check_reboot_deadline();
    check_recover_lock_busy();
    check_recover_database_unavailable();
    check_replacement();
    check_maintenance();
    check_production();
    check_delayed_confirmation();
    check_pending_end_to_end_and_cooldown();
    check_status_snapshot();
    check_storage_suspect_cooldown();
    check_msh_reason_reservation();
    assert(!snapshots.held && !production_db_lock.held);
    assert(fdb_kvdb_deinit(&me->db) == FDB_NO_ERR);
}
