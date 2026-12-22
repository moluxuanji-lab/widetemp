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
/* Startup selects SETTING_LEGACY, SETTING_PRODUCTION, or SETTING_RECOVERY;
 * a successful maintenance write switches to SETTING_PRODUCTION for live apply. */
static enum { SETTING_LEGACY, SETTING_PRODUCTION, SETTING_RECOVERY } setting_source;
static struct rt_mutex production_db_lock;
static bool production_config_ready;
/* Only a verified empty production domain may replace damaged legacy settings. */
static bool allow_full_replacement;
static ConfigStoreCache production_config_cache = { .result = CONFIG_STORE_IO_ERROR };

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
       LOG_E("wr %s", key);
       return -RT_ERROR;
   }
   return RT_EOK;
}

static rt_err_t fdb_read_kv_blob(Paras *me, const char *key, void *buf, size_t len)
{
    struct fdb_kv kv = {0};
    struct fdb_blob blob;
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
    rt_memset(buf, 0xA5, len);
    rt_memset(&check, 0x5A, len);
    fdb_blob_make(&blob, buf, len);
    fdb_kv_to_blob(&kv, &blob);
    if (fdb_blob_read((fdb_db_t)&me->db, &blob) != len)
        return -RT_EIO;
    fdb_blob_make(&blob, &check, len);
    fdb_kv_to_blob(&kv, &blob);
    if (fdb_blob_read((fdb_db_t)&me->db, &blob) != len || rt_memcmp(buf, &check, len) != 0)
        return -RT_EIO;
    /* A failed SPI transfer may also have pre-filled BOTH copies with FF. */
    for (size_t i = 0; i < len; ++i) {
        if (((const unsigned char *)buf)[i] != 0xFFu)
            return RT_EOK;
    }
    return -RT_EINVAL; /* all FF, never a usable baseline */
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
    dst->node          = (uint8_t)src->node;
    dst->smokepre      = src->smoke;
    dst->tempWarn      = (uint8_t)src->warn;
    dst->tempAlarm     = (uint8_t)src->alarm;
    dst->detector_mask = ((uint32_t)src->mask_hi << 16) | (uint32_t)src->mask_lo;
    dst->bms_mask      = (uint8_t)src->bms_mask;
    dst->cabinet_id    = (uint8_t)src->cabinet;
    dst->bright        = (uint8_t)src->brightness;
}

static void config_store_from_setting(ConfigStore *dst, const struct setting *src)
{
    dst->node       = src->node;
    dst->smoke      = src->smokepre;
    dst->warn       = src->tempWarn;
    dst->alarm      = src->tempAlarm;
    dst->mask_hi    = (uint16_t)(src->detector_mask >> 16);
    dst->mask_lo    = (uint16_t)src->detector_mask;
    dst->bms_mask   = src->bms_mask;
    dst->cabinet    = src->cabinet_id;
    dst->brightness = src->bright;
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
    const ConfigStoreResult result = config_store_flashdb_read_production(
        &paras_inst.db, &production_config_cache, out);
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
    if (result != CONFIG_STORE_OK)
        return result;
    publish_config_locked(next, reset);
    return CONFIG_STORE_OK;
}

ConfigStoreResult paras_production_config_write(const ConfigStore *next)
{
    if (!production_config_ready)
        return CONFIG_STORE_IO_ERROR;
    if (rt_mutex_take(&production_db_lock, 0) != RT_EOK)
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

static rt_thread_t paras_flash_th = RT_NULL;
static rt_event_t paras_evt = RT_NULL;
static rt_mutex_t paras_wlock = RT_NULL;

/* 缓存区：保存"最新要写入flash的数据" */
static struct record  wr_record;
static struct running wr_running;
static bool wr_running_ready;
static bool wr_running_dirty;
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

static void write_legacy_setting(Paras *me, const struct setting *setting)
{
    /* An isolated read candidate must not persist its overlay to fallback keys. */
    if (setting_source != SETTING_LEGACY)
        return;
    if (fdb_write_kv_blob(me, KV_SETTING_BLOB_NAME, setting, sizeof(*setting)) != RT_EOK ||
        setting_baseline_ready())
        return;

    /* Only an explicit replacement can reach here without a trusted base.
     * Do not enable partial writes until pflash confirms that snapshot. */
    struct setting check;
    if (rt_mutex_take(&production_db_lock, RT_WAITING_FOREVER) != RT_EOK) {
        LOG_W("setting readback lock failed; partial updates still blocked");
        return;
    }
    const rt_err_t status = fdb_read_kv_blob(me, KV_SETTING_BLOB_NAME, &check, sizeof(check));
    rt_mutex_release(&production_db_lock);
    if (status != RT_EOK || rt_memcmp(&check, setting, sizeof(check)) != 0) {
        LOG_W("setting not confirmed; partial updates still blocked");
        return;
    }
    rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
    if (rt_memcmp(&wr_setting, setting, sizeof(*setting)) == 0)
        legacy_setting_ready = true;
    rt_mutex_release(paras_wlock);
}

static void add_running(struct running *total, const struct running *prior)
{
    total->run_time += prior->run_time;
    total->fault_time += prior->fault_time;
    total->reboot_times += prior->reboot_times;
}

/* This read is pflash-only. Never do FlashDB I/O on the 1 KiB Paras AO
 * stack or hold the short snapshot lock across storage access. */
static void recover_running(Paras *me)
{
    rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
    const bool needed = wr_running_dirty && !wr_running_ready;
    rt_mutex_release(paras_wlock);
    if (!needed)
        return;
    if (!me->db.parent.init_ok || rt_mutex_take(&production_db_lock, 0) != RT_EOK) {
        LOG_W("running recovery deferred: database unavailable or busy");
        return;
    }

    struct running prior;
    const rt_err_t status = fdb_read_kv_blob(me, KV_RUNNING_BLOB_NAME, &prior, sizeof(prior));
    rt_mutex_release(&production_db_lock);
    if (status != RT_EOK) {
        LOG_W("running recovery deferred: read %d", (int)status);
        return; /* Wait for the next ordinary post; no busy retry. */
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
}

/* pflash owns the retry deadline. Never cache a failed snapshot for replay:
 * an intervening reset or tick can supersede it while FlashDB is busy. */
static bool flush_running(Paras *me, const struct running *snapshot)
{
    if (fdb_write_kv_blob(me, KV_RUNNING_BLOB_NAME, snapshot, sizeof(*snapshot)) == RT_EOK)
        return true;

    rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
    wr_running_dirty = true;
    rt_mutex_release(paras_wlock);
    return false;
}

static void paras_flash_thread_entry(void *parameter)
{
    Paras *me = (Paras *)parameter;
    bool retry = false;
    rt_tick_t failed_at = 0;

    for (;;) {
        rt_uint32_t recved = 0;
        rt_int32_t wait = RT_WAITING_FOREVER;
        if (retry) {
            const rt_tick_t elapsed = rt_tick_get() - failed_at;
            wait = elapsed >= RT_TICK_PER_SECOND ? 0 : (rt_int32_t)(RT_TICK_PER_SECOND - elapsed);
        }
        const rt_err_t status = rt_event_recv(paras_evt,
            PFLAG_RECORD | PFLAG_RUNNING | PFLAG_SETTING | PFLAG_RESET_ALL,
            RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR, wait, &recved);
        const bool timed_out = retry && status == -RT_ETIMEOUT;
        if (timed_out)
            recved = PFLAG_RUNNING;
        else if (status != RT_EOK)
            continue;

        if (recved & PFLAG_RUNNING)
            recover_running(me);

        rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
        struct record l_record = wr_record;
        struct running l_running = wr_running;
        const bool write_running = (recved & (PFLAG_RUNNING | PFLAG_RESET_ALL))
                                   && wr_running_ready && wr_running_dirty;
        if (write_running)
            wr_running_dirty = false;
        struct setting l_setting = wr_setting;
        rt_mutex_release(paras_wlock);

        if (recved & (PFLAG_RECORD | PFLAG_RESET_ALL))
            fdb_write_kv_blob(me, KV_RECORD_BLOB_NAME, &l_record, sizeof(l_record));
        if (write_running) {
            /* One automatic retry per ordinary post. Persistent errors wait
             * for the next tick instead of keeping the NOR busy. */
            retry = !flush_running(me, &l_running) && !timed_out;
            if (retry)
                failed_at = rt_tick_get();
        } else if (timed_out) {
            retry = false;
        }
        if (recved & (PFLAG_SETTING | PFLAG_RESET_ALL))
            write_legacy_setting(me, &l_setting);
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
   rt_mutex_release(paras_wlock);

   rt_event_send(paras_evt, PFLAG_RECORD);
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
   rt_mutex_release(paras_wlock);

   rt_event_send(paras_evt, PFLAG_RUNNING);
}

static void paras_flash_post_setting(Paras *me) {
   rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
   wr_setting = me->setting;
   rt_mutex_release(paras_wlock);

   rt_event_send(paras_evt, PFLAG_SETTING);
}

static void paras_flash_post_reset_all(Paras *me) {
   rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
   wr_record = me->record;
   /* A reset supersedes a recovered baseline the AO has not adopted yet.
    * While the original is unreadable, never replace it with defaults. */
   me->running_ready = wr_running_ready;
   wr_running = me->running;
   wr_running_dirty = wr_running_ready;
   wr_setting = me->setting;
   rt_mutex_release(paras_wlock);

   if (!me->running_ready)
       LOG_W("reset: unreadable running history preserved");
   rt_event_send(paras_evt, PFLAG_RESET_ALL);
}

/* ======================== 配置变化检测 ======================== */

static uint16_t setting_diff(const struct setting *old_cfg, const struct setting *new_cfg) {
    uint16_t flags = CFG_CHG_NONE;
    
    if (old_cfg->smokepre != new_cfg->smokepre)         flags |= CFG_CHG_SMOKE_PRE;
    if (old_cfg->tempWarn != new_cfg->tempWarn)         flags |= CFG_CHG_TEMP_WARN;
    if (old_cfg->tempAlarm != new_cfg->tempAlarm)       flags |= CFG_CHG_TEMP_ALARM;
    if (old_cfg->detector_mask != new_cfg->detector_mask) flags |= CFG_CHG_DET_MASK;
    if (old_cfg->bms_mask != new_cfg->bms_mask)         flags |= CFG_CHG_BMS_MASK;
    if (old_cfg->cabinet_id != new_cfg->cabinet_id)     flags |= CFG_CHG_CAB_NO;
    if (old_cfg->bright != new_cfg->bright)             flags |= CFG_CHG_BRIGHT;
    if (old_cfg->node != new_cfg->node)                 flags |= CFG_CHG_NODE;
    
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
        target->detector_mask = new_cfg->detector_mask;
        applied |= CFG_CHG_DET_MASK;
        LOG_I("detector_mask->0x%08X", (unsigned)new_cfg->detector_mask);
    }
    
    if (flags & CFG_CHG_BMS_MASK) {
        target->bms_mask = new_cfg->bms_mask;
        applied |= CFG_CHG_BMS_MASK;
        LOG_I("bms_mask->0x%08X", (unsigned)new_cfg->bms_mask);
    }
    
    if (flags & CFG_CHG_CAB_NO) {
        if (new_cfg->cabinet_id >= 1 && new_cfg->cabinet_id <= 3) {
            target->cabinet_id = new_cfg->cabinet_id;
            applied |= CFG_CHG_CAB_NO;
            LOG_I("cabinet_id->%u", new_cfg->cabinet_id);
        } else {
            LOG_W("cabinet_id %u out of range", new_cfg->cabinet_id);
        }
    }
    
    if (flags & CFG_CHG_BRIGHT) {
        uint8_t br = new_cfg->bright;
        if(br > 100U) br = 100U;
        target->bright = br;
        applied |= CFG_CHG_BRIGHT;
        LOG_I("bright->%u%%", br);
    }
    
    if (flags & CFG_CHG_NODE) {
        uint8_t n = new_cfg->node;
        if (n == 'A' || n == 'B') {
            target->node = n;
            applied |= CFG_CHG_NODE;
            LOG_I("node->%c", n);
        } else {
            LOG_W("invalid node: 0x%02X", n);
        }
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
    rt_sprintf(me->record.local, "ChuangZang");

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
                    CFG_CHG_DET_MASK | CFG_CHG_BMS_MASK | CFG_CHG_CAB_NO | CFG_CHG_BRIGHT | CFG_CHG_NODE;
                if ((request_flags & fields) == fields) {
                    struct setting replacement = {0};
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

        case PARAS_TICK_SIG:
            me->running.run_time++;
            if(me->fault) me->running.fault_time++;
            paras_flash_post_running(me);
            return Q_HANDLED();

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
    production_config_ready = true;
    wr_record   = me->record;
    wr_running  = me->running;
    wr_running_ready = me->running_ready;
    wr_setting  = me->setting;
    
    return legacy_status;
}
INIT_ENV_EXPORT(db_paras_init);

/*==========================================================================*/
/* MSH 调试命令 */
/*==========================================================================*/
#define PARAS_USING_MSH
#if defined(FINSH_USING_MSH) && defined(PARAS_USING_MSH)

/* 格式化时间：分钟 -> "Xd HH:MM" */
static void fmt_time(rt_uint64_t mins, char *buf, size_t len) {
    rt_uint32_t d = (rt_uint32_t)(mins / 1440);
    rt_uint32_t h = (rt_uint32_t)((mins % 1440) / 60);
    rt_uint32_t m = (rt_uint32_t)(mins % 60);
    rt_snprintf(buf, len, "%ud%02u:%02u", (unsigned)d, (unsigned)h, (unsigned)m);
}

static void paras_cmd_status(Paras *me) {
   char run_str[16], flt_str[16];
   if (paras_wlock == RT_NULL || rt_mutex_take(paras_wlock, 0) != RT_EOK) {
       rt_kprintf("Paras snapshot unavailable\n");
       return;
   }
   const struct running snapshot = wr_running;
   const bool ready = wr_running_ready;
   rt_mutex_release(paras_wlock);
   if (!ready)
       rt_kprintf("Running history unavailable; counters are this boot only.\n");
   fmt_time(snapshot.run_time, run_str, sizeof(run_str));
   fmt_time(snapshot.fault_time, flt_str, sizeof(flt_str));
   
   rt_uint32_t rate = (snapshot.run_time > 0) ?
       (rt_uint32_t)((snapshot.fault_time * 10000ULL) / snapshot.run_time) : 0;
   
   rt_kprintf("\n[Paras] %s @ %s\n", me->record.name, me->record.local);
   rt_kprintf("Node:%c Cab:%u Reboot:%u Bright:%u%%\n",
              me->setting.node ? (char)me->setting.node : '?',
              (unsigned)me->setting.cabinet_id,
              (unsigned)snapshot.reboot_times,
              (unsigned)me->setting.bright);
   rt_kprintf("Run:%-10s Flt:%-10s Rate:%u.%02u%%\n",
              run_str, flt_str,
              (unsigned)(rate/100), (unsigned)(rate%100));
   rt_kprintf("Smoke:%-4u Warn:%-3uC Alarm:%-3uC\n",
              (unsigned)me->setting.smokepre,
              (unsigned)me->setting.tempWarn,
              (unsigned)me->setting.tempAlarm);
   rt_kprintf("Det:0x%08X Bms:0x%08X\n",
              (unsigned)me->setting.detector_mask,
              (unsigned)me->setting.bms_mask);
}

/* Accept decimal and 0x-prefixed values. Reject overflow before narrowing. */
static bool parse_setting_word(const char *text, uint16_t *out)
{
    unsigned base = 10, value = 0;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text += 2;
    }
    if (!*text)
        return false;
    for (; *text; ++text) {
        unsigned digit;
        if (*text >= '0' && *text <= '9')
            digit = *text - '0';
        else if (*text >= 'A' && *text <= 'F')
            digit = *text - 'A' + 10;
        else if (*text >= 'a' && *text <= 'f')
            digit = *text - 'a' + 10;
        else
            return false;
        if (digit >= base || value > (UINT16_MAX - digit) / base)
            return false;
        value = value * base + digit;
    }
    *out = (uint16_t)value;
    return true;
}

static bool edit_setting(ConfigStore *cfg, const char *key, const char *text)
{
    if (!rt_strcmp(key, "node")) {
        if (!*text || text[1])
            return false;
        cfg->node = *text == 'a' ? 'A' : *text == 'b' ? 'B' : (uint8_t)*text;
        return cfg->node == 'A' || cfg->node == 'B';
    }
    uint16_t value;
    if (!parse_setting_word(text, &value))
        return false;
    if (!rt_strcmp(key, "smoke"))        cfg->smoke = value;
    else if (!rt_strcmp(key, "warn"))    cfg->warn = value;
    else if (!rt_strcmp(key, "alarm"))   cfg->alarm = value;
    else if (!rt_strcmp(key, "dmask"))   cfg->mask_lo = value;
    else if (!rt_strcmp(key, "bmask"))   cfg->bms_mask = value;
    else if (!rt_strcmp(key, "bright"))  cfg->brightness = value;
    else if (!rt_strcmp(key, "cabinet")) cfg->cabinet = value;
    else return false;
    return true;
}

static ConfigStoreResult shell_update(bool reset, const char *key, const char *text)
{
    if (!production_config_ready || !AO_Paras->prio)
        return CONFIG_STORE_IO_ERROR;
    if (rt_mutex_take(&production_db_lock, 0) != RT_EOK)
        return CONFIG_STORE_BUSY;

    /* Read-modify-write under the same lock as FC16. Do not derive a
     * partial change from defaults or an AO event still in flight. */
    ConfigStore next = config_store_default;
    ConfigStoreResult result = CONFIG_STORE_OK;
    if (setting_source == SETTING_RECOVERY)
        result = CONFIG_STORE_IO_ERROR;
    else if (!reset) {
        result = config_store_cache_read(&production_config_cache, &next);
        if (result == CONFIG_STORE_OK && !edit_setting(&next, key, text))
            result = CONFIG_STORE_INVALID;
    }
    if (result == CONFIG_STORE_OK)
        result = save_config_locked(&next, reset);
    rt_mutex_release(&production_db_lock);
    return result;
}

static void paras(int argc, char **argv) {
    Paras *me = &paras_inst;

    if (argc < 2) {
        paras_cmd_status(me);
        return;
    }

    const char *cmd = argv[1];

    const bool reset = !rt_strcmp(cmd, "reset");
    if ((reset && argc == 2) || (!rt_strcmp(cmd, "set") && argc == 4)) {
        const ConfigStoreResult result = reset ? shell_update(true, RT_NULL, RT_NULL)
                                               : shell_update(false, argv[2], argv[3]);
        if (result == CONFIG_STORE_OK)
            rt_kprintf(reset ? "Defaults saved; record and history reset posted.\n"
                             : "Configuration saved; live update posted.\n");
        else if (result == CONFIG_STORE_BUSY)
            rt_kprintf("Database busy; retry later.\n");
        else if (result == CONFIG_STORE_INVALID)
            rt_kprintf("Invalid key, value or parameter combination.\n");
        else
            rt_kprintf("No trusted config or save failed; check maintenance readback.\n");
    } else if (!rt_strcmp(cmd, "help") || !rt_strcmp(cmd, "?") ||
               !rt_strcmp(cmd, "set") || reset) {
        rt_kprintf("paras                 - status\n");
        rt_kprintf("paras set <key> <val> - smoke warn alarm dmask bmask bright cabinet node\n");
        rt_kprintf("paras reset           - factory defaults, reset record and running history\n");
    }
    else {
        rt_kprintf("Unknown: %s (paras help)\n", cmd);
    }
}
MSH_CMD_EXPORT(paras, Paras <help>);

#endif /* FINSH_USING_MSH && PARAS_USING_MSH */
