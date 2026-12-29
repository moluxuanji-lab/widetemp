/*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */

#include <flashdb.h>
#include <fal_cfg.h>
#include <rtdevice.h>
#include <board.h>
#include "qpc.h"
#include "led.h"
#include "paras.h"
#include "config.h"
#include "signals.h"
#include "events.h"

Q_DEFINE_THIS_FILE

#define DBG_TAG     "paras"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>
#include "config_store_flashdb.h"
#include "paras_internal.h"
#include "boot_state.h"
#include "tftp_policy.h"
#include <rthw.h>
#ifdef RT_USING_ULOG
#include "app.h"
#include "qf_monitor.h"
#endif
/* Startup selects SETTING_LEGACY, SETTING_PRODUCTION, or SETTING_RECOVERY;
 * a successful maintenance write switches to SETTING_PRODUCTION for live apply. */
static enum { SETTING_LEGACY, SETTING_PRODUCTION, SETTING_RECOVERY } setting_source;
static struct rt_mutex production_db_lock;
static struct rt_timer reboot_timer;
static volatile bool reboot_armed, reboot_reserved;
#define REBOOT_TIMEOUT_TAG 0x52535435U

bool paras_reboot_pending(void)
{
    return reboot_armed || reboot_reserved;
}

#ifdef __ARMCC_VERSION
#define __real_rt_hw_cpu_reset $Super$$rt_hw_cpu_reset
#define __wrap_rt_hw_cpu_reset $Sub$$rt_hw_cpu_reset
#endif
void __real_rt_hw_cpu_reset(void);

static void reboot_timeout(void *parameter)
{
    RT_UNUSED(parameter);
    HAL_PWR_EnableBkUpAccess();
    RTC->BKP19R = REBOOT_TIMEOUT_TAG;
    __DSB();
    __real_rt_hw_cpu_reset();
}
static bool production_config_ready;
static bool s_forced_reboot_timeout;
/* Only a verified empty production domain may replace damaged legacy settings. */
static bool allow_full_replacement;
static ConfigStoreCache production_config_cache = { .result = CONFIG_STORE_IO_ERROR };
#define PRODUCTION_RECHECK_COOLDOWN_MS 1000
static rt_tick_t recheck_fail_tick;
static bool recheck_cooldown_active;

/* ========================= KV keys ========================= */
#define KV_FIRST_NAME                   "kv_first"
#define KV_RECORD_BLOB_NAME             "kv_blob_record"
#define KV_RUNNING_BLOB_NAME            "kv_blob_running"
#define KV_SETTING_BLOB_NAME            "kv_blob_setting"

/* ========================= flash worker cfg ========================= */
#define PARAS_FLASH_TH_NAME             "pflash"
#define PARAS_FLASH_TH_STACK            2560
#define PARAS_FLASH_TH_PRIO             FLASH_MODBUS_THREAD_PRIORITY
#define PARAS_FLASH_TH_TICK             10

/* ========================= data types ========================= */
struct record {
   char name[16];
   char local[16];
};

struct running {
   rt_uint64_t run_time;      /* 单位：分钟 */
   rt_uint64_t fault_time;    /* 单位：分钟 */
   rt_uint32_t reboot_times;
};

typedef struct {
   QActive super;
   QTimeEvt tick_tmr;
   struct fdb_kvdb db;
   struct record record;
   struct running running;
   struct setting setting;
   uint8_t fault;
   bool running_ready; /* false: running contains only this boot's deltas */
} Paras;

static Paras paras_inst;
QActive * const AO_Paras = &paras_inst.super;

static struct fdb_default_kv_node default_kv_set[] = {
   {KV_FIRST_NAME, "0", 1},
};

/* ========================= fdb helpers ========================= */
static rt_err_t fdb_write_kv_blob(Paras *me, const char *key, const void *buf, size_t len) {
   struct fdb_blob blob;

   if (rt_mutex_take(&production_db_lock, RT_WAITING_FOREVER) != RT_EOK)
       return -RT_ERROR;
   const fdb_err_t status = fdb_kv_set_blob(&me->db, key, fdb_blob_make(&blob, buf, len));
   rt_mutex_release(&production_db_lock);
   if (status != FDB_NO_ERR) {
       LOG_E("wr %s failed: %d", key, (int)status);
       return -RT_ERROR;
   }
   return RT_EOK;
}

typedef struct {
    fdb_db_t db;
    const struct fdb_kv *kv;
} LegacyBlobReadCtx;

static bool read_legacy_blob_raw(void *ctx, void *buf, size_t len)
{
    const LegacyBlobReadCtx *r = ctx;
    struct fdb_blob blob;
    fdb_blob_make(&blob, buf, len);
    fdb_kv_to_blob((fdb_kv_t)r->kv, &blob);
    return fdb_blob_read(r->db, &blob) == len;
}

static rt_err_t fdb_read_kv_blob(Paras *me, const char *key, void *buf, size_t len)
{
    struct fdb_kv kv = {0};
    union { struct record record; struct running running; struct setting setting; } check;

    if (!fdb_kv_get_obj(&me->db, key, &kv))
        return -RT_EEMPTY;
    /* A cache hit may precede the final KV commit. Never accept PRE_WRITE. */
    if (kv.status != FDB_KV_WRITE || !kv.crc_is_ok)
        return -RT_EIO;
    if (kv.value_len != len || len > sizeof(check))
        return -RT_EINVAL; /* Existing but wrong size, not a missing key. */

    /* The SFUD port can report the requested length without filling buf.
     * Two independent fills disagree on untouched bytes. Never turn them
     * into a running baseline or authorize a default replacement. */
    LegacyBlobReadCtx ctx = { (fdb_db_t)&me->db, &kv };
    if (!config_store_double_read(read_legacy_blob_raw, &ctx, buf, &check, len))
        return -RT_EIO;
    /* A failed SPI transfer may also have pre-filled BOTH copies with FF. */
    if (config_store_is_all_ff(buf, len))
        return -RT_EINVAL; /* all FF, never a usable baseline */
    return RT_EOK;
}

static rt_err_t fdb_write_verified(Paras *me, const char *key, const void *buf,
                                   void *readback, size_t len)
{
    if (fdb_write_kv_blob(me, key, buf, len) != RT_EOK)
        return -RT_ERROR;
    if (fdb_read_kv_blob(me, key, readback, len) != RT_EOK || rt_memcmp(buf, readback, len) != 0) {
        LOG_E("verify %s failed", key);
        return -RT_ERROR;
    }
    return RT_EOK;
}


static void setting_from_config_store(struct setting *dst, const ConfigStore *src)
{
    dst->smokepre       = src->smoke;
    dst->tempWarn       = (uint8_t)src->warn;
    dst->tempAlarm      = (uint8_t)src->alarm;
    dst->detector_count = (uint8_t)src->detector_count;
    dst->detector_mask  = src->detector_mask;
    dst->bms_mask       = (uint8_t)src->bms_mask;
    dst->bright         = (uint8_t)src->brightness;
    memcpy(dst->project_name, src->project_name, sizeof(dst->project_name));
}

static void config_store_from_setting(ConfigStore *dst, const struct setting *src)
{
    dst->smoke          = src->smokepre;
    dst->warn           = src->tempWarn;
    dst->alarm          = src->tempAlarm;
    dst->detector_count = src->detector_count;
    dst->detector_mask  = (uint16_t)src->detector_mask;
    dst->bms_mask       = src->bms_mask;
    dst->brightness     = src->bright;
    memcpy(dst->project_name, src->project_name, sizeof(dst->project_name));
}

static void publish_config_locked(const ConfigStore *next, bool reset)
{
    setting_source = SETTING_PRODUCTION;

    if (!AO_Paras->prio) {
        LOG_W("production config saved; live apply deferred until reboot");
    } else if (reset) {
        static QEvt const reset_event = QEVT_INITIALIZER(PARAS_RESET_SIG);
        QACTIVE_POST(AO_Paras, &reset_event, RT_NULL);
    } else {
        ParasSetEvt *evt = Q_NEW(ParasSetEvt, PARAS_SET_REQ_SIG);
        setting_from_config_store(&evt->setting, next);
        evt->change_flags = CFG_CHG_NONE;
        evt->reply_to = RT_NULL;
        QACTIVE_POST(AO_Paras, &evt->super, RT_NULL);
    }
}

ConfigStoreResult paras_production_config_read(ConfigStore *out)
{
    if (!production_config_ready)
        return CONFIG_STORE_IO_ERROR;
    if (rt_mutex_take(&production_db_lock, 0) != RT_EOK)
        return CONFIG_STORE_BUSY;
    const bool pending = production_config_cache.verify_pending;
    const bool suspect = production_config_cache.storage_suspect;
    if ((pending || suspect) && recheck_cooldown_active &&
        (rt_tick_t)(rt_tick_get() - recheck_fail_tick) <
            rt_tick_from_millisecond(PRODUCTION_RECHECK_COOLDOWN_MS)) {
        rt_mutex_release(&production_db_lock);
        return CONFIG_STORE_IO_ERROR;
    }
    const ConfigStoreResult result = config_store_flashdb_read_production(
        &paras_inst.db, &production_config_cache, out);
    if (pending || suspect) {
        if (result == CONFIG_STORE_OK) {
            recheck_cooldown_active = false;
        } else if (result == CONFIG_STORE_IO_ERROR) {
            recheck_fail_tick = rt_tick_get();
            recheck_cooldown_active = true;
        }
    }
    /* A late confirmation applies the settings once. Never replay a
     * maintenance reset of records and running statistics from FC03. */
    if (pending && result == CONFIG_STORE_OK)
        publish_config_locked(out, false);
    rt_mutex_release(&production_db_lock);
    return result;
}

/* Both writers serialize persistence, cache publication and event order.
 * The AO never performs database I/O on its 1 KiB stack. */
static ConfigStoreResult save_config_locked(const ConfigStore *next, bool reset)
{
    if (!config_store_valid(next))
        return CONFIG_STORE_INVALID;
    if (production_config_cache.result != CONFIG_STORE_OK && !allow_full_replacement)
        return production_config_cache.result;

    recheck_cooldown_active = false;
    /* Legacy recovery may replace an empty database. Do not publish the
     * temporary seed, and revoke replacement on an uncertain write. */
    ConfigStoreCache replacement;
    ConfigStoreCache *cache = &production_config_cache;
    if (allow_full_replacement) {
        config_store_cache_seed(&replacement, CONFIG_STORE_OK, false, NULL, next);
        cache = &replacement;
    }
    const ConfigStoreResult result = config_store_flashdb_write_production(
        &paras_inst.db, cache, next);
    if (allow_full_replacement && (result == CONFIG_STORE_OK || cache->verify_pending)) {
        production_config_cache = replacement;
        allow_full_replacement = false;
    }
    if (result != CONFIG_STORE_OK) {
        LOG_W("cfg save fail=%d", (int)result);
        return result;
    }
    LOG_I("cfg save: sp=%u tw=%u ta=%u cnt=%u dm=0x%X bm=%u br=%u proj=%s",
          (unsigned)next->smoke, (unsigned)next->warn, (unsigned)next->alarm,
          (unsigned)next->detector_count, (unsigned)next->detector_mask,
          (unsigned)next->bms_mask, (unsigned)next->brightness, next->project_name);
#ifdef RT_USING_ULOG
    App_ulogFlush(1000);
#endif
    publish_config_locked(next, reset);
    return CONFIG_STORE_OK;
}

ConfigStoreResult paras_production_config_write(const ConfigStore *next)
{
    if (!production_config_ready)
        return CONFIG_STORE_IO_ERROR;
    if (paras_reboot_pending() || rt_mutex_take(&production_db_lock, 0) != RT_EOK)
        return CONFIG_STORE_BUSY;
    const ConfigStoreResult result = save_config_locked(next, false);
    rt_mutex_release(&production_db_lock);
    return result;
}

/* ========================= flash worker (merge/overwrite) ========================= */
#define PFLAG_RECORD        (1u<<0)
#define PFLAG_RUNNING       (1u<<1)
#define PFLAG_SETTING       (1u<<2)
#define PFLAG_RESET_ALL     (1u<<3)
#define PFLAG_REBOOT        (1u<<4)
#define PFLAG_WRITES        (PFLAG_RECORD | PFLAG_RUNNING | PFLAG_SETTING | PFLAG_RESET_ALL)

static rt_thread_t paras_flash_th = RT_NULL;
static rt_event_t paras_evt = RT_NULL;
static rt_mutex_t paras_wlock = RT_NULL;

/* 缓存区：保存"最新要写入flash的数据" */
static struct record  wr_record;
static struct running wr_running;
static bool wr_running_ready;
static bool wr_running_dirty;
static uint32_t wr_running_seq; /* bumped by every snapshot or reset */
static struct running recovered_running; /* published once, under paras_wlock */
static struct setting wr_setting;
/* Set at boot, then published by pflash under paras_wlock. This flag is
 * independent of record/running readiness and the production overlay. */
static bool legacy_setting_ready;

static bool setting_baseline_ready(void)
{
    if (setting_source == SETTING_PRODUCTION)
        return true;
    rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
    const bool ready = legacy_setting_ready;
    rt_mutex_release(paras_wlock);
    return ready;
}

static rt_err_t write_legacy_setting(Paras *me, const struct setting *setting)
{
    /* An isolated read candidate must not persist its overlay to fallback keys. */
    if (setting_source != SETTING_LEGACY)
        return RT_EOK;
    const rt_err_t write_status = fdb_write_kv_blob(me, KV_SETTING_BLOB_NAME,
                                                    setting, sizeof(*setting));
    if (write_status != RT_EOK) {
        LOG_W("legacy setting write failed: %d", (int)write_status);
        return write_status;
    }
    if (setting_baseline_ready())
        return RT_EOK;

    /* Only an explicit replacement can reach here without a trusted base.
     * Do not enable partial writes until pflash confirms that snapshot. */
    struct setting check;
    if (rt_mutex_take(&production_db_lock, RT_WAITING_FOREVER) != RT_EOK) {
        LOG_W("setting readback lock failed; partial updates still blocked");
        return -RT_ERROR;
    }
    const rt_err_t status = fdb_read_kv_blob(me, KV_SETTING_BLOB_NAME, &check, sizeof(check));
    rt_mutex_release(&production_db_lock);
    if (status != RT_EOK) {
        LOG_W("setting readback failed: %d; partial updates still blocked", (int)status);
        return status;
    }
    if (rt_memcmp(&check, setting, sizeof(check)) != 0) {
        LOG_W("setting not confirmed; partial updates still blocked");
        return -RT_EIO;
    }
    rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
    if (rt_memcmp(&wr_setting, setting, sizeof(*setting)) == 0)
        legacy_setting_ready = true;
    rt_mutex_release(paras_wlock);
    return RT_EOK;
}

static void add_running(struct running *total, const struct running *prior)
{
    total->run_time += prior->run_time;
    total->fault_time += prior->fault_time;
    total->reboot_times += prior->reboot_times;
}

static bool recover_log_due(void)
{
    static bool logged;
    static rt_tick_t last_log;
    const rt_tick_t now = rt_tick_get();
    if (!logged || (rt_tick_t)(now - last_log) >= 10U * RT_TICK_PER_SECOND) {
        logged = true;
        last_log = now;
        return true;
    }
    return false;
}

/* This read is pflash-only. Never do FlashDB I/O on the 1 KiB Paras AO
 * stack or hold the short snapshot lock across storage access.
 * Returns false when the running baseline could not be recovered yet. */
static bool recover_running(Paras *me)
{
    rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
    const bool needed = wr_running_dirty && !wr_running_ready;
    rt_mutex_release(paras_wlock);
    if (!needed)
        return true;
    if (!me->db.parent.init_ok) {
        if (recover_log_due())
            LOG_W("running recovery deferred: database unavailable");
        return false;
    }
    if (rt_mutex_take(&production_db_lock, 0) != RT_EOK) {
        if (recover_log_due())
            LOG_W("running recovery deferred: database busy");
        return false;
    }

    struct running prior;
    const rt_err_t status = fdb_read_kv_blob(me, KV_RUNNING_BLOB_NAME, &prior, sizeof(prior));
    rt_mutex_release(&production_db_lock);
    if (status != RT_EOK) {
        if (recover_log_due())
            LOG_W("running recovery deferred: read %d", (int)status);
        return false;
    }

    rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
    if (wr_running_dirty && !wr_running_ready) {
        /* Include any newer snapshot posted while the read was in flight.
         * Do not mutate AO-owned state from this thread. */
        recovered_running = prior;
        add_running(&wr_running, &prior);
        wr_running_ready = true;
    }
    rt_mutex_release(paras_wlock);
    return true;
}

/* pflash owns the retry deadline. Never cache a failed snapshot for replay:
 * an intervening reset or tick can supersede it while FlashDB is busy.
 * Keep dirty set until the write succeeds; only a snapshot whose sequence is
 * still current may clear it. */
static bool flush_running(Paras *me, const struct running *snapshot, uint32_t seq)
{
    const bool ok = fdb_write_kv_blob(me, KV_RUNNING_BLOB_NAME,
                                      snapshot, sizeof(*snapshot)) == RT_EOK;
    rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
    if (wr_running_seq == seq)
        wr_running_dirty = !ok;
    rt_mutex_release(paras_wlock);
    return ok;
}

bool paras_reserve_reboot(void)
{
    rt_enter_critical();
    const bool available = !paras_reboot_pending() && !tftp_storage_busy();
    if (available)
        reboot_reserved = true;
    rt_exit_critical();
    return available;
}

void paras_cancel_reboot(void)
{
    rt_enter_critical();
    reboot_reserved = false;
    rt_exit_critical();
}

void paras_request_reboot(uint32_t delay_ms)
{
    if (paras_reserve_reboot())
        paras_start_reserved_reboot(delay_ms);
    else
        LOG_W("reboot busy: transfer or reset pending");
}

void paras_start_reserved_reboot(uint32_t delay_ms)
{
    rt_enter_critical();
    if (!reboot_reserved) {
        rt_exit_critical();
        return;
    }
    reboot_armed = true;
    reboot_reserved = false;
    rt_timer_init(&reboot_timer, "rst5s", reboot_timeout, RT_NULL, 5U * RT_TICK_PER_SECOND,
                  RT_TIMER_FLAG_ONE_SHOT | RT_TIMER_FLAG_HARD_TIMER);
    const rt_err_t started = rt_timer_start(&reboot_timer);
    rt_exit_critical();
    if (started != RT_EOK) {
        reboot_timeout(RT_NULL);
        return;
    }
    if (delay_ms)
        rt_thread_mdelay(delay_ms);
    if (!paras_evt || !paras_wlock || rt_event_send(paras_evt, PFLAG_REBOOT) != RT_EOK)
        LOG_E("storage worker unavailable, awaiting reboot deadline");
}

static bool reboot_if_idle(void)
{
    rt_uint32_t pending;
    bool idle = false;
    if (rt_mutex_take(&production_db_lock, 0) != RT_EOK)
        return false;
    if (rt_mutex_take(paras_wlock, 0) == RT_EOK) {
        if (rt_event_recv(paras_evt, PFLAG_WRITES, RT_EVENT_FLAG_OR, 0, &pending) == -RT_ETIMEOUT &&
            boot_state_try_lock_for_reset()) {
            rt_enter_critical();
            idle = !tftp_storage_busy();
            if (idle)
                rt_hw_cpu_reset();
            rt_exit_critical();
            boot_state_unlock_after_reset();
        }
        rt_mutex_release(paras_wlock);
    }
    rt_mutex_release(&production_db_lock);
    return idle;
}

static void paras_flash_thread_entry(void *parameter)
{
    Paras *me = (Paras *)parameter;
    bool reboot_pending = false;
    bool retry = false;
    bool retrying_write = false;
    rt_tick_t failed_at = 0;

    for (;;) {
        rt_uint32_t recved = 0;
        rt_int32_t wait = RT_WAITING_FOREVER;
        if (retry) {
            const rt_tick_t elapsed = rt_tick_get() - failed_at;
            wait = elapsed >= RT_TICK_PER_SECOND ? 0 : (rt_int32_t)(RT_TICK_PER_SECOND - elapsed);
        }
        const rt_err_t status = rt_event_recv(paras_evt,
            PFLAG_WRITES | PFLAG_REBOOT,
            RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR, wait, &recved);
        const bool timed_out = retry && status == -RT_ETIMEOUT;
        if (timed_out)
            recved = PFLAG_RUNNING;
        else if (status != RT_EOK)
            continue;

        if (recved & PFLAG_REBOOT)
            reboot_pending = true;
        bool recover_deferred = false;
        if ((recved & PFLAG_RUNNING) || reboot_pending)
            recover_deferred = !recover_running(me);

        rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
        struct record l_record = wr_record;
        struct running l_running = wr_running;
        const uint32_t l_running_seq = wr_running_seq;
        const bool write_running = (reboot_pending || (recved & (PFLAG_RUNNING | PFLAG_RESET_ALL)))
                                   && wr_running_ready && wr_running_dirty;
        struct setting l_setting = wr_setting;
        rt_mutex_release(paras_wlock);

        if (recved & (PFLAG_RECORD | PFLAG_RESET_ALL)) {
            const rt_err_t record_status = fdb_write_kv_blob(me, KV_RECORD_BLOB_NAME,
                                                             &l_record, sizeof(l_record));
            if (record_status != RT_EOK)
                LOG_W("record persist failed: %d", (int)record_status);
        }
        bool write_failed = false;
        if (write_running) {
            /* One automatic retry per ordinary post. Persistent errors wait
             * for the next tick instead of keeping the NOR busy. */
            write_failed = !flush_running(me, &l_running, l_running_seq);
            retry = write_failed && !(timed_out && retrying_write);
            retrying_write = retry;
            if (retry)
                failed_at = rt_tick_get();
        } else if (!timed_out && recover_deferred) {
            retrying_write = false;
            retry = true;
            failed_at = rt_tick_get();
        } else if (timed_out) {
            retry = false;
        } else {
            retry = false;
        }
        if (recved & (PFLAG_SETTING | PFLAG_RESET_ALL)) {
            const rt_err_t setting_status = write_legacy_setting(me, &l_setting);
            if (setting_status != RT_EOK && !(recved & PFLAG_SETTING))
                LOG_W("legacy setting not persisted during reset: %d", (int)setting_status);
        }
        if (reboot_pending && !retry) {
            if (timed_out && (recover_deferred || write_failed))
                LOG_E("reboot: running statistics not persisted after retry");
#ifdef RT_USING_ULOG
            App_ulogFlush(1500);
#endif
            if (reboot_if_idle()) {
                reboot_pending = false;
            } else {
                rt_thread_mdelay(100);
                rt_event_send(paras_evt, PFLAG_REBOOT);
            }
        }
    }
}

static void paras_flash_worker_init(Paras *me) {
    RT_UNUSED(me);

    paras_evt = rt_event_create("pevt", RT_IPC_FLAG_PRIO);
    RT_ASSERT(paras_evt != RT_NULL);
    
    paras_wlock = rt_mutex_create("plk", RT_IPC_FLAG_PRIO);
    RT_ASSERT(paras_wlock != RT_NULL);
   
    paras_flash_th = rt_thread_create(PARAS_FLASH_TH_NAME,
                                        paras_flash_thread_entry,
                                        &paras_inst,
                                        PARAS_FLASH_TH_STACK,
                                        PARAS_FLASH_TH_PRIO,
                                        PARAS_FLASH_TH_TICK);
    RT_ASSERT(paras_flash_th != RT_NULL);
    rt_thread_startup(paras_flash_th);
}

static void paras_flash_post_record(Paras *me) {
   rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
   wr_record = me->record;
   rt_event_send(paras_evt, PFLAG_RECORD);
   rt_mutex_release(paras_wlock);
}

static void paras_flash_post_running(Paras *me) {
   rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
   if (!me->running_ready && wr_running_ready) {
       /* Adopt once. Until then the AO only accumulates this boot's deltas. */
       add_running(&me->running, &recovered_running);
       me->running_ready = true;
   }
   wr_running = me->running;
   wr_running_ready = me->running_ready;
   wr_running_dirty = true;
   ++wr_running_seq;
   rt_event_send(paras_evt, PFLAG_RUNNING);
   rt_mutex_release(paras_wlock);
}

static void paras_flash_post_setting(Paras *me) {
   rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
   wr_setting = me->setting;
   rt_event_send(paras_evt, PFLAG_SETTING);
   rt_mutex_release(paras_wlock);
}

static void paras_flash_post_reset_all(Paras *me) {
   rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
   wr_record = me->record;
   /* A reset supersedes a recovered baseline the AO has not adopted yet.
    * While the original is unreadable, never replace it with defaults. */
   me->running_ready = wr_running_ready;
   wr_running = me->running;
   wr_running_dirty = wr_running_ready;
   ++wr_running_seq;
   wr_setting = me->setting;
   rt_event_send(paras_evt, PFLAG_RESET_ALL);
   rt_mutex_release(paras_wlock);

   if (!me->running_ready)
       LOG_W("reset: unreadable running history preserved");
}

/* ======================== 配置变化检测 ======================== */

static uint16_t setting_diff(const struct setting *old_cfg, const struct setting *new_cfg) {
    uint16_t flags = CFG_CHG_NONE;
    
    if (old_cfg->smokepre != new_cfg->smokepre)         flags |= CFG_CHG_SMOKE_PRE;
    if (old_cfg->tempWarn != new_cfg->tempWarn)         flags |= CFG_CHG_TEMP_WARN;
    if (old_cfg->tempAlarm != new_cfg->tempAlarm)       flags |= CFG_CHG_TEMP_ALARM;
    if (old_cfg->detector_mask != new_cfg->detector_mask || old_cfg->detector_count != new_cfg->detector_count)
        flags |= CFG_CHG_DET_MASK;
    if (old_cfg->bms_mask != new_cfg->bms_mask)         flags |= CFG_CHG_BMS_MASK;
    if (memcmp(old_cfg->project_name, new_cfg->project_name, sizeof(old_cfg->project_name)) != 0)
        flags |= CFG_CHG_PROJECT;
    if (old_cfg->bright != new_cfg->bright)             flags |= CFG_CHG_BRIGHT;
    
    return flags;
}

static uint16_t paras_apply_setting(struct setting *target, const struct setting *new_cfg, uint16_t flags) {
    uint16_t applied = CFG_CHG_NONE;
    
    if (flags & CFG_CHG_SMOKE_PRE) {
        if (new_cfg->smokepre >= 1 && new_cfg->smokepre <= 520) {
            target->smokepre = new_cfg->smokepre;
            applied |= CFG_CHG_SMOKE_PRE;
            LOG_I("smokepre->%u", new_cfg->smokepre);
        } else {
            LOG_W("smokepre %u out of range", new_cfg->smokepre);
        }
    }
    
    if (flags & CFG_CHG_TEMP_WARN) {
        if (new_cfg->tempWarn >= 1 && new_cfg->tempWarn <= 200) {
            target->tempWarn = new_cfg->tempWarn;
            applied |= CFG_CHG_TEMP_WARN;
            LOG_I("tempWarn->%u", new_cfg->tempWarn);
        } else {
            LOG_W("tempWarn %u out of range", new_cfg->tempWarn);
        }
    }
    
    if (flags & CFG_CHG_TEMP_ALARM) {
        if (new_cfg->tempAlarm >= 1 && new_cfg->tempAlarm <= 200) {
            if (new_cfg->tempAlarm > target->tempWarn) {
                target->tempAlarm = new_cfg->tempAlarm;
                applied |= CFG_CHG_TEMP_ALARM;
                LOG_I("tempAlarm->%u", new_cfg->tempAlarm);
            } else {
                LOG_W("tempAlarm must > tempWarn");
            }
        } else {
            LOG_W("tempAlarm %u out of range", new_cfg->tempAlarm);
        }
    }
    
    if (flags & CFG_CHG_DET_MASK) {
        if (detector_count_valid(new_cfg->detector_count)) {
            target->detector_mask = new_cfg->detector_mask;
            target->detector_count = new_cfg->detector_count;
            applied |= CFG_CHG_DET_MASK;
            LOG_I("det_cnt->%u det_mask->0x%02X",
                  (unsigned)new_cfg->detector_count, (unsigned)new_cfg->detector_mask);
        } else {
            LOG_W("detector_count %u out of range", (unsigned)new_cfg->detector_count);
        }
    }
    
    if (flags & CFG_CHG_BMS_MASK) {
        target->bms_mask = new_cfg->bms_mask;
        applied |= CFG_CHG_BMS_MASK;
        LOG_I("bms_mask->0x%08X", (unsigned)new_cfg->bms_mask);
    }

    if (flags & CFG_CHG_PROJECT) {
        if (config_store_project_name_valid(new_cfg->project_name)) {
            memcpy(target->project_name, new_cfg->project_name, sizeof(target->project_name));
            applied |= CFG_CHG_PROJECT;
            LOG_I("project->%s", target->project_name);
        } else {
            LOG_W("project_name invalid");
        }
    }
    
    if (flags & CFG_CHG_BRIGHT) {
        uint8_t br = new_cfg->bright;
        if(br > 100U) br = 100U;
        target->bright = br;
        applied |= CFG_CHG_BRIGHT;
        LOG_I("bright->%u%%", br);
    }
    
    return applied;
}

static void paras_pub_setting_change(Paras *me, uint16_t change_flags) {
    ParasSettingEvt *evt = Q_NEW(ParasSettingEvt, PARAS_SETTING_SIG);
    evt->setting = me->setting;
    evt->change_flags = change_flags;
    QF_PUBLISH(&evt->super, &me->super);
    LOG_D("Config published, changes=0x%04X", change_flags);
}

/* ========================= default reset/load ========================= */
static void paras_reset_default(Paras *me) {
    rt_memset(&me->record, 0, sizeof(me->record));
    rt_memset(&me->running, 0, sizeof(me->running));
    rt_memset(&me->setting, 0, sizeof(me->setting));

    rt_sprintf(me->record.name, "DianChiGuiFire");
    rt_sprintf(me->record.local, "WideTemp");

    me->running.run_time        = 0;
    me->running.fault_time      = 0;
    me->running.reboot_times    = 0;

    setting_from_config_store(&me->setting, &config_store_default);

    me->fault                   = 0;

    LOG_I("reset to default");
}

/* ========================= state machine ========================= */
static QState paras_initial(Paras *me, QEvt const * const e);
static QState paras_active(Paras *me, QEvt const * const e);

static QState paras_initial(Paras *me, QEvt const * const e) {
    RT_UNUSED(e);

    me->record  = wr_record;
    me->running = wr_running;
    me->setting = wr_setting;
    
    paras_flash_worker_init(me);

    QActive_subscribe(&me->super, SYS_FAULT_SIG);

    me->running.reboot_times++;
    paras_flash_post_running(me);

    if (s_forced_reboot_timeout) {
        s_forced_reboot_timeout = false;
        LOG_W("forced reboot: storage sync deadline expired");
    }
    {
        const char *src_str = (setting_source == SETTING_PRODUCTION) ? "PROD" :
                              (setting_source == SETTING_RECOVERY)   ? "RECV" : "LEGACY";
        const char *proj = config_store_project_name_valid(me->setting.project_name)
                           ? me->setting.project_name : me->record.local;
        LOG_I("cfg[%s] %s@%s rb=%u rt=%lu ft=%lu",
              src_str, me->record.name, proj,
              (unsigned)me->running.reboot_times,
              (unsigned long)me->running.run_time,
              (unsigned long)me->running.fault_time);
        LOG_I("sp=%u tw=%u ta=%u cnt=%u dm=0x%02X bm=%u br=%u",
              (unsigned)me->setting.smokepre, (unsigned)me->setting.tempWarn,
              (unsigned)me->setting.tempAlarm, (unsigned)me->setting.detector_count,
              (unsigned)me->setting.detector_mask, (unsigned)me->setting.bms_mask,
              (unsigned)me->setting.bright);
        if (setting_source == SETTING_RECOVERY)
            LOG_W("cfg in RECOVERY mode (both slots invalid); using defaults");
    }

    paras_pub_setting_change(me, CFG_CHG_ALL);
    LOG_D("initialized");
    return Q_TRAN(&paras_active);
}

static QState paras_active(Paras *me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            QTimeEvt_armX(&me->tick_tmr, PARAS_DEF_TICK_MS, PARAS_DEF_TICK_MS);
            return Q_HANDLED();

        case PARAS_RESET_SIG:
            if (setting_source == SETTING_RECOVERY)
                return Q_HANDLED();
            paras_reset_default(me);
            paras_flash_post_reset_all(me);
            paras_pub_setting_change(me, CFG_CHG_ALL);
            return Q_HANDLED();

        /* Posted by paras_production_config_write() so maintenance updates apply live. */
        case PARAS_SET_REQ_SIG: {
            ParasSetEvt const *evt = Q_EVT_CAST(ParasSetEvt);
            uint16_t request_flags = evt->change_flags;
            uint16_t applied = CFG_CHG_NONE;
            if (setting_source == SETTING_RECOVERY) {
                LOG_W("setting update rejected: production configuration recovery");
            } else if (!setting_baseline_ready()) {
                /* Inferred changes depend on an unreadable baseline. Even an
                 * explicit full update must pass every existing field check. */
                const uint16_t fields = CFG_CHG_SMOKE_PRE | CFG_CHG_TEMP_WARN | CFG_CHG_TEMP_ALARM |
                    CFG_CHG_DET_MASK | CFG_CHG_BMS_MASK | CFG_CHG_PROJECT | CFG_CHG_BRIGHT;
                if ((request_flags & fields) == fields) {
                    struct setting replacement;
                    setting_from_config_store(&replacement, &config_store_default);
                    if (paras_apply_setting(&replacement, &evt->setting, fields) == fields) {
                        me->setting = replacement;
                        applied = fields;
                    }
                }
                if (applied == CFG_CHG_NONE)
                    LOG_W("setting update rejected: no trusted base or valid full replacement");
            } else {
                if (request_flags == 0)
                    request_flags = setting_diff(&me->setting, &evt->setting);
                if (request_flags == CFG_CHG_NONE) {
                    LOG_D("no change");
                    return Q_HANDLED();
                }
                applied = paras_apply_setting(&me->setting, &evt->setting, request_flags);
            }
            
            if (applied != CFG_CHG_NONE) {
                if (applied & CFG_CHG_PROJECT)
                    memcpy(me->record.local, me->setting.project_name, sizeof(me->record.local));
                /* paras_production_config_write() switches to SETTING_PRODUCTION before posting,
                 * so production configs skip legacy Flash writes; keep guard for legacy safety. */
                if (setting_source == SETTING_LEGACY)
                    paras_flash_post_setting(me);
                paras_pub_setting_change(me, applied);
            }
            
            if (evt->reply_to != RT_NULL && evt->reply_to->prio != 0) {
                ParasSetRspEvt *rsp = Q_NEW(ParasSetRspEvt, PARAS_SET_RSP_SIG);
                rsp->success = (applied != CFG_CHG_NONE);
                rsp->applied_flags = applied;
                QACTIVE_POST(evt->reply_to, &rsp->super, &me->super);
            }
            
            return Q_HANDLED();
        }

       case SYS_FAULT_SIG:{
           SysFaultEvt const *evt = Q_EVT_CAST(SysFaultEvt);
           me->fault = (evt->fault_code != 0) ? 1 : 0;
           return Q_HANDLED();
       }

        case PARAS_TICK_SIG: {
            if (paras_reboot_pending())
                return Q_HANDLED();
            me->running.run_time++;
            if(me->fault) me->running.fault_time++;
            paras_flash_post_running(me);
#ifdef RT_USING_ULOG
            static uint16_t health_mins = 0U;
            health_mins++;
            rt_bool_t log_summary = (health_mins >= 360U) ? RT_TRUE : RT_FALSE;
            if (log_summary)
                health_mins = 0U;
            qf_monitor_check_and_log(log_summary, me->running.run_time);
#endif
            return Q_HANDLED();
        }

        default:
            return Q_SUPER(&QHsm_top);
    }
}

/* ========================= public AO lifecycle ========================= */
void Paras_ctor(void) {
    Paras *me = &paras_inst;
    QActive_ctor(&me->super, Q_STATE_CAST(&paras_initial));
    QTimeEvt_ctorX(&me->tick_tmr, &me->super, PARAS_TICK_SIG, 0U);
}

void Paras_start(QPrioSpec const prioSpec,
                QEvt const * * const qSto,
                uint_fast16_t const qLen,
                void * const stkSto,
                uint_fast16_t const stkSize,
                void const * const name)
{
    QACTIVE_START(&paras_inst.super,
                    prioSpec,
                    qSto, qLen,
                    stkSto, stkSize,
                    (void *)0);

    rt_thread_t thread = (rt_thread_t)&paras_inst.super.thread;
    if (thread != RT_NULL) {
        rt_strncpy(thread->parent.name, name, RT_NAME_MAX);
    }
}

/* Startup only. A failed lookup alone is not proof of absence. */
static rt_err_t read_legacy_at_boot(Paras *me, const char *key, void *value, size_t size)
{
    const rt_err_t status = fdb_read_kv_blob(me, key, value, size);
    if (status != -RT_EEMPTY)
        return status;
    if (fdb_kvdb_check(&me->db) != FDB_NO_ERR)
        return -RT_EIO;
    const size_t key_len = rt_strlen(key);
    struct fdb_kv_iterator it;
    fdb_kv_iterator_init(&me->db, &it);
    while (fdb_kv_iterate(&me->db, &it)) {
        if (it.curr_kv.name_len == key_len && rt_memcmp(it.curr_kv.name, key, key_len) == 0)
            return -RT_EIO;
    }
    return -RT_EEMPTY;
}

static rt_err_t paras_load_legacy(Paras *me)
{
    struct record record;
    struct running running;
    struct setting setting;
    char marker;
    const rt_err_t marker_status = read_legacy_at_boot(me, KV_FIRST_NAME, &marker, sizeof(marker));
    const rt_err_t record_status = read_legacy_at_boot(me, KV_RECORD_BLOB_NAME, &record, sizeof(record));
    const rt_err_t running_status = read_legacy_at_boot(me, KV_RUNNING_BLOB_NAME, &running, sizeof(running));
    const rt_err_t setting_status = read_legacy_at_boot(me, KV_SETTING_BLOB_NAME, &setting, sizeof(setting));
    const bool complete = marker_status == RT_EOK && marker == '1';
    const bool record_ok = record_status == RT_EOK;
    const bool running_ok = running_status == RT_EOK;
    const bool setting_ok = setting_status == RT_EOK;
    legacy_setting_ready = setting_ok;
    /* Explicit FC16 may stage a new production config, never repair history
     * or expose defaults through FC03. Short reads and bad CRC stay blocked. */
    allow_full_replacement = complete && record_ok && running_ok && setting_status == -RT_EINVAL;

    if (!record_ok || !running_ok || !setting_ok)
        paras_reset_default(me);
    if (record_ok)
        rt_memcpy(&me->record, &record, sizeof(record));
    me->running_ready = running_ok;
    if (running_ok)
        rt_memcpy(&me->running, &running, sizeof(running));
    if (setting_ok)
        rt_memcpy(&me->setting, &setting, sizeof(setting));

    if (record_ok && running_ok && setting_ok && complete)
        return RT_EOK;

    /* Reconstruct only confirmed missing entries, never uncertain data. */
    if ((marker_status != RT_EOK && marker_status != -RT_EEMPTY) ||
        (!record_ok && record_status != -RT_EEMPTY) ||
        (!running_ok && running_status != -RT_EEMPTY) ||
        (!setting_ok && setting_status != -RT_EEMPTY))
        return -RT_EIO;

    /* Recover interrupted initialization, including an old marker written too early. */
    if (complete && fdb_write_verified(me, KV_FIRST_NAME, "0", &marker, sizeof(marker)) != RT_EOK)
        return -RT_ERROR;
    if ((!record_ok && fdb_write_verified(me, KV_RECORD_BLOB_NAME, &me->record,
                                         &record, sizeof(record)) != RT_EOK) ||
        (!running_ok && fdb_write_verified(me, KV_RUNNING_BLOB_NAME, &me->running,
                                          &running, sizeof(running)) != RT_EOK) ||
        (!setting_ok && fdb_write_verified(me, KV_SETTING_BLOB_NAME, &me->setting,
                                          &setting, sizeof(setting)) != RT_EOK))
        return -RT_ERROR;

    legacy_setting_ready = true; /* Existing or written and verified above. */
    me->running_ready = true; /* Existing record or verified first initialization. */
    return fdb_write_verified(me, KV_FIRST_NAME, "1", &marker, sizeof(marker));
}

int db_paras_init(void) {
    Paras *me = &paras_inst;
    HAL_PWR_EnableBkUpAccess();
    if (RTC->BKP19R == REBOOT_TIMEOUT_TAG) {
        RTC->BKP19R = 0;
        s_forced_reboot_timeout = true;
        LOG_W("forced reboot: storage sync deadline expired or timer unavailable");
    }
    
    me->running_ready = false;
    wr_running_ready = false;
    wr_running_dirty = false;
    if (rt_mutex_init(&production_db_lock, "pcfg", RT_IPC_FLAG_PRIO) != RT_EOK)
        return -RT_ERROR;
    struct fdb_default_kv defkv;
    defkv.kvs = default_kv_set;
    defkv.num = sizeof(default_kv_set)/sizeof(default_kv_set[0]);
    /* RT_ASSERT drops its argument when RT_USING_DEBUG is off. */
    const fdb_err_t db_status = fdb_kvdb_init(&me->db, "db_paras", PARAS_PART_NAME, &defkv, RT_NULL);
    if (db_status != FDB_NO_ERR) {
        LOG_E("FlashDB initialization failed: %d", (int)db_status);
        RT_ASSERT(db_status == FDB_NO_ERR);
    }
    
    const rt_err_t legacy_status = paras_load_legacy(me);
    if (legacy_status != RT_EOK)
        LOG_E("parameter initialization incomplete; check defaults and recovered values");

    LOG_I("name=%s local=%s", me->record.name, me->record.local);
    LOG_I("reboot=%u rt=%lu ft=%lu",
          (unsigned)me->running.reboot_times,
          (unsigned long)me->running.run_time,
          (unsigned long)me->running.fault_time);
    LOG_I("sp=%u tw=%u ta=%u dmsk=%u bmsk=%u",
          (unsigned)me->setting.smokepre,
          (unsigned)me->setting.tempWarn, (unsigned)me->setting.tempAlarm,
          (unsigned)me->setting.detector_mask, (unsigned)me->setting.bms_mask);

    ConfigStore stored;
    bool present = false, both_invalid = false;
    const ConfigStoreResult status = config_store_flashdb_load_state(
        &me->db, CONFIG_STORE_FLASHDB_PRODUCTION, &stored, &present, &both_invalid);
    setting_source = SETTING_LEGACY;
    if (status == CONFIG_STORE_OK && (present || both_invalid)) {
        setting_source = both_invalid ? SETTING_RECOVERY : SETTING_PRODUCTION;
        setting_from_config_store(&me->setting, &stored);
        memcpy(me->record.local, me->setting.project_name, sizeof(me->record.local));
        if (both_invalid)
            LOG_W("both saved production configurations are invalid; using built-in defaults");
        else
            LOG_I("production configuration loaded");
    } else if (status != CONFIG_STORE_OK) {
        LOG_W("production configuration unavailable: %d", (int)status);
    }
    ConfigStore active;
    config_store_from_setting(&active, &me->setting);
    allow_full_replacement = allow_full_replacement && status == CONFIG_STORE_OK &&
        !present && !both_invalid && config_store_flashdb_production_empty(&me->db);
    if (allow_full_replacement)
        LOG_W("legacy setting invalid; write full maintenance config");
    const ConfigStoreResult cache_status = status == CONFIG_STORE_OK && !present && !both_invalid && legacy_status != RT_EOK
        ? CONFIG_STORE_IO_ERROR : status;
    config_store_cache_seed(&production_config_cache, cache_status, present, &stored, &active);
    recheck_cooldown_active = false;
    recheck_fail_tick = 0;
    production_config_ready = true;
    wr_record   = me->record;
    wr_running  = me->running;
    wr_running_ready = me->running_ready;
    wr_setting  = me->setting;
    
    return legacy_status;
}

bool paras_get_status_snapshot(ParasStatusSnapshot *out)
{
    if (!out || paras_wlock == RT_NULL || rt_mutex_take(paras_wlock, 0) != RT_EOK)
        return false;
    const struct running snapshot = wr_running;
    const bool ready = wr_running_ready;
    rt_mutex_release(paras_wlock);
    rt_memcpy(out->name, paras_inst.record.name, sizeof(out->name));
    if (config_store_project_name_valid(paras_inst.setting.project_name))
        rt_memcpy(out->local, paras_inst.setting.project_name, sizeof(out->local));
    else
        rt_memcpy(out->local, paras_inst.record.local, sizeof(out->local));
    out->run_time = snapshot.run_time;
    out->fault_time = snapshot.fault_time;
    out->reboot_times = snapshot.reboot_times;
    out->running_ready = ready;
    out->bright = paras_inst.setting.bright;
    out->smokepre = paras_inst.setting.smokepre;
    out->tempWarn = paras_inst.setting.tempWarn;
    out->tempAlarm = paras_inst.setting.tempAlarm;
    out->detector_mask = paras_inst.setting.detector_mask;
    out->detector_count = installed_detectors(paras_inst.setting.detector_count);
    out->bms_mask = paras_inst.setting.bms_mask;
    return true;
}

ConfigStoreResult paras_shell_commit(bool reset, ParasConfigEditFn edit,
                                     const char *key, const char *text)
{
    if (!production_config_ready || !AO_Paras->prio)
        return CONFIG_STORE_IO_ERROR;
    if (paras_reboot_pending() || rt_mutex_take(&production_db_lock, 0) != RT_EOK)
        return CONFIG_STORE_BUSY;

    /* Read-modify-write under the same lock as FC16. Do not derive a
     * partial change from defaults or an AO event still in flight. */
    ConfigStore next = config_store_default;
    ConfigStoreResult result = CONFIG_STORE_OK;
    if (setting_source == SETTING_RECOVERY)
        result = CONFIG_STORE_IO_ERROR;
    else if (!reset) {
        result = config_store_cache_read(&production_config_cache, &next);
        /* A verified empty production store may be seeded from the active
         * defaults when the legacy setting is untrusted. The edit is still
         * validated as a complete configuration before anything is saved. */
        if (result != CONFIG_STORE_OK && allow_full_replacement) {
            next = config_store_default;
            result = CONFIG_STORE_OK;
        }
        if (result == CONFIG_STORE_OK && (!edit || !edit(&next, key, text)))
            result = CONFIG_STORE_INVALID;
    }
    if (result == CONFIG_STORE_OK)
        result = save_config_locked(&next, reset);
    rt_mutex_release(&production_db_lock);
    return result;
}
INIT_ENV_EXPORT(db_paras_init);

void __wrap_rt_hw_cpu_reset(void)
{
#ifdef RT_USING_FINSH
    if (rt_interrupt_get_nest() == 0 && rt_thread_self() &&
        rt_strcmp(rt_thread_self()->parent.name, FINSH_THREAD_NAME) == 0) {
        if (paras_reserve_reboot()) {
#ifdef RT_USING_ULOG
            App_setRebootReason(APP_REBOOT_MSH);
#endif
            paras_start_reserved_reboot(0);
        } else {
            LOG_W("reboot busy: transfer or reset pending");
        }
        return;
    }
#endif
    __real_rt_hw_cpu_reset();
}
