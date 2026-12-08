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
#ifdef WIDETEMP_MODBUS_BENCH
#include "modbus_uptime_protocol.h"
#endif

Q_DEFINE_THIS_FILE

#define DBG_TAG     "paras"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>
#ifdef WIDETEMP_CONFIG_STARTUP_READ
#include "config_store_flashdb.h"
static bool production_config_loaded;
#ifdef WIDETEMP_CONFIG_PRODUCTION_CANDIDATE
static struct rt_mutex production_db_lock;
static bool production_config_ready;
static ConfigStoreCache production_config_cache = { .result = CONFIG_STORE_IO_ERROR };
#endif
#endif

/* ========================= KV keys ========================= */
#define KV_FIRST_NAME                   "kv_first"
#define KV_RECORD_BLOB_NAME             "kv_blob_record"
#define KV_RUNNING_BLOB_NAME            "kv_blob_running"
#define KV_SETTING_BLOB_NAME            "kv_blob_setting"
#if defined(WIDETEMP_MODBUS_BENCH) && defined(WIDETEMP_MODBUS_CONFIG_WRITE_BENCH)
/* A separate key preserves the old record and remains invisible to release builds. */
#include "config_store_flashdb.h"
#define KV_BENCH_POSITION_NAME          "bench_mb_node"
static struct rt_mutex bench_db_lock;
static volatile uint8_t bench_saved_node;
#ifdef WIDETEMP_MODBUS_CONFIG_FULL_BENCH
static ConfigStoreCache bench_whole_cache = { .result = CONFIG_STORE_IO_ERROR };
static bool bench_using_whole_config;
#endif
#endif

/* ========================= flash worker cfg ========================= */
#define PARAS_FLASH_TH_NAME             "pflash"
#define PARAS_FLASH_TH_STACK            2048
#define PARAS_FLASH_TH_PRIO             25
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
} Paras;

static Paras paras_inst;
QActive * const AO_Paras = &paras_inst.super;

static struct fdb_default_kv_node default_kv_set[] = {
   {KV_FIRST_NAME, "0"},
};

/* ========================= fdb helpers ========================= */
static rt_err_t fdb_write_kv_blob(Paras *me, const char *key, const void *buf, size_t len) {
   struct fdb_blob blob;

#if defined(WIDETEMP_MODBUS_BENCH) && defined(WIDETEMP_MODBUS_CONFIG_WRITE_BENCH)
   rt_mutex_take(&bench_db_lock, RT_WAITING_FOREVER);
#elif defined(WIDETEMP_CONFIG_PRODUCTION_CANDIDATE)
   if (rt_mutex_take(&production_db_lock, RT_WAITING_FOREVER) != RT_EOK)
       return -RT_ERROR;
#endif
   const fdb_err_t status = fdb_kv_set_blob(&me->db, key, fdb_blob_make(&blob, buf, len));
#if defined(WIDETEMP_MODBUS_BENCH) && defined(WIDETEMP_MODBUS_CONFIG_WRITE_BENCH)
   rt_mutex_release(&bench_db_lock);
#elif defined(WIDETEMP_CONFIG_PRODUCTION_CANDIDATE)
   rt_mutex_release(&production_db_lock);
#endif
   if (status != FDB_NO_ERR) {
       LOG_E("wr %s", key);
       return -RT_ERROR;
   }
   return RT_EOK;
}

static size_t fdb_read_kv_blob(Paras *me, const char *key, void *buf, size_t len) {
   struct fdb_blob blob;
   size_t rlen = fdb_kv_get_blob(&me->db, key, fdb_blob_make(&blob, buf, len));
   if (rlen != len) {
       LOG_W("rd %s exp=%u got=%u", key, (unsigned)len, (unsigned)rlen);
   }
   return rlen;
}

#if defined(WIDETEMP_MODBUS_BENCH) && defined(WIDETEMP_MODBUS_CONFIG_WRITE_BENCH)
ConfigStoreResult paras_config_store_load(ConfigStore *out)
{
    if (rt_mutex_take(&bench_db_lock, 0) != RT_EOK)
        return CONFIG_STORE_BUSY;
#ifdef WIDETEMP_MODBUS_CONFIG_FULL_BENCH
    /* The socket must not crawl the external FlashDB for absent keys. */
    const ConfigStoreResult result = config_store_cache_read(&bench_whole_cache, out);
#else
    const ConfigStoreResult result = config_store_flashdb_load(&paras_inst.db, out);
#endif
    rt_mutex_release(&bench_db_lock);
    return result;
}

ConfigStoreResult paras_config_store_save(const ConfigStore *next)
{
    if (rt_mutex_take(&bench_db_lock, 0) != RT_EOK)
        return CONFIG_STORE_BUSY;
#ifdef WIDETEMP_MODBUS_CONFIG_FULL_BENCH
    if (bench_whole_cache.result != CONFIG_STORE_OK) {
        const ConfigStoreResult unavailable = bench_whole_cache.result;
        rt_mutex_release(&bench_db_lock);
        return unavailable;
    }
#endif
    const ConfigStoreResult result = config_store_flashdb_save(&paras_inst.db, next);
#ifdef WIDETEMP_MODBUS_CONFIG_FULL_BENCH
    /* Save returns OK only after verification; no publication to the live AO. */
    config_store_cache_commit(&bench_whole_cache, result, next);
#endif
    rt_mutex_release(&bench_db_lock);
    return result;
}

static uint8_t read_bench_node(Paras *me)
{
    struct fdb_blob blob;
    uint8_t record[2] = {0, 0};
    const size_t len = fdb_kv_get_blob(&me->db, KV_BENCH_POSITION_NAME,
                                      fdb_blob_make(&blob, record, sizeof(record)));
    return len == 1 && (record[0] == 'A' || record[0] == 'B') ? record[0] : 0;
}

uint8_t paras_modbus_config_saved_node(void)
{
    return bench_saved_node;
}

uint8_t paras_modbus_config_store_node(uint8_t node)
{
    struct fdb_blob blob;
    uint8_t result = 4;
    if (node != 'A' && node != 'B')
        return result;
    if (rt_mutex_take(&bench_db_lock, 0) != RT_EOK)
        return 6;
    /* Avoid repeat writes when a transport response was lost. */
    const uint8_t current = read_bench_node(&paras_inst);
    if (current == node ||
        (fdb_kv_set_blob(&paras_inst.db, KV_BENCH_POSITION_NAME,
                        fdb_blob_make(&blob, &node, sizeof(node))) == FDB_NO_ERR &&
         read_bench_node(&paras_inst) == node)) {
        bench_saved_node = node;
        result = 0;
    }
    rt_mutex_release(&bench_db_lock);
    /* Never update the active network or restart in this handler. */
    return result;
}
#endif

#ifdef WIDETEMP_CONFIG_PRODUCTION_CANDIDATE
ConfigStoreResult paras_production_config_read(ConfigStore *out)
{
    if (!production_config_ready)
        return CONFIG_STORE_IO_ERROR;
    if (rt_mutex_take(&production_db_lock, 0) != RT_EOK)
        return CONFIG_STORE_BUSY;
    const ConfigStoreResult result = config_store_cache_read(&production_config_cache, out);
    rt_mutex_release(&production_db_lock);
    return result;
}

ConfigStoreResult paras_production_config_write(const ConfigStore *next)
{
    if (!production_config_ready)
        return CONFIG_STORE_IO_ERROR;
    if (rt_mutex_take(&production_db_lock, 0) != RT_EOK)
        return CONFIG_STORE_BUSY;
    ConfigStoreResult result = production_config_cache.result;
    if (result == CONFIG_STORE_OK) {
        result = config_store_flashdb_save_domain(&paras_inst.db, CONFIG_STORE_FLASHDB_PRODUCTION, next);
        config_store_cache_commit(&production_config_cache, result, next);
    }
    rt_mutex_release(&production_db_lock);
    return result;
}
#endif

static rt_err_t write_legacy_setting(Paras *me, const struct setting *setting)
{
#ifdef WIDETEMP_CONFIG_STARTUP_READ
    /* An isolated read candidate must not persist its overlay to fallback keys. */
    if (production_config_loaded)
        return RT_EOK;
#endif
#ifdef WIDETEMP_MODBUS_CONFIG_FULL_BENCH
    /* Never let an overlay get persisted into the release firmware's fallback. */
    if (bench_using_whole_config)
        return RT_EOK;
#endif
    return fdb_write_kv_blob(me, KV_SETTING_BLOB_NAME, setting, sizeof(*setting));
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
static struct setting wr_setting;

static void paras_flash_thread_entry(void *parameter) {
   Paras *me = (Paras *)parameter;
   rt_uint32_t recved;

   while(1) {
       if (rt_event_recv(paras_evt,
                        (PFLAG_RECORD|PFLAG_RUNNING|PFLAG_SETTING|PFLAG_RESET_ALL),
                        RT_EVENT_FLAG_OR|RT_EVENT_FLAG_CLEAR,
                        RT_WAITING_FOREVER,
                        &recved) != RT_EOK) {
           continue;
       }

       rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
       struct record  l_record = wr_record;
       struct running l_running = wr_running;
       struct setting l_setting = wr_setting;
       rt_mutex_release(paras_wlock);

        if (recved & PFLAG_RESET_ALL) {
            fdb_write_kv_blob(me, KV_RECORD_BLOB_NAME,  &l_record,  sizeof(l_record));
            fdb_write_kv_blob(me, KV_RUNNING_BLOB_NAME, &l_running, sizeof(l_running));
            write_legacy_setting(me, &l_setting);
           continue;
       }

       if (recved & PFLAG_RECORD) {
            fdb_write_kv_blob(me, KV_RECORD_BLOB_NAME, &l_record, sizeof(l_record));
       }
       if (recved & PFLAG_SETTING) {
            write_legacy_setting(me, &l_setting);
       }
       if (recved & PFLAG_RUNNING) {
            fdb_write_kv_blob(me, KV_RUNNING_BLOB_NAME, &l_running, sizeof(l_running));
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
   rt_mutex_release(paras_wlock);

   rt_event_send(paras_evt, PFLAG_RECORD);
}

static void paras_flash_post_running(Paras *me) {
   rt_mutex_take(paras_wlock, RT_WAITING_FOREVER);
   wr_running = me->running;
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
   wr_running = me->running;
   wr_setting = me->setting;
   rt_mutex_release(paras_wlock);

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

static uint16_t paras_apply_setting(Paras *me, const struct setting *new_cfg, uint16_t flags) {
    uint16_t applied = CFG_CHG_NONE;
    
    if (flags & CFG_CHG_SMOKE_PRE) {
        if (new_cfg->smokepre >= 1 && new_cfg->smokepre <= 520) {
            me->setting.smokepre = new_cfg->smokepre;
            applied |= CFG_CHG_SMOKE_PRE;
            LOG_I("smokepre->%u", new_cfg->smokepre);
        } else {
            LOG_W("smokepre %u out of range", new_cfg->smokepre);
        }
    }
    
    if (flags & CFG_CHG_TEMP_WARN) {
        if (new_cfg->tempWarn >= 1 && new_cfg->tempWarn <= 200) {
            me->setting.tempWarn = new_cfg->tempWarn;
            applied |= CFG_CHG_TEMP_WARN;
            LOG_I("tempWarn->%u", new_cfg->tempWarn);
        } else {
            LOG_W("tempWarn %u out of range", new_cfg->tempWarn);
        }
    }
    
    if (flags & CFG_CHG_TEMP_ALARM) {
        if (new_cfg->tempAlarm >= 1 && new_cfg->tempAlarm <= 200) {
            if (new_cfg->tempAlarm > me->setting.tempWarn) {
                me->setting.tempAlarm = new_cfg->tempAlarm;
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
        me->setting.detector_mask = new_cfg->detector_mask;
        applied |= CFG_CHG_DET_MASK;
        LOG_I("detector_mask->0x%08X", (unsigned)new_cfg->detector_mask);
    }
    
    if (flags & CFG_CHG_BMS_MASK) {
        me->setting.bms_mask = new_cfg->bms_mask;
        applied |= CFG_CHG_BMS_MASK;
        LOG_I("bms_mask->0x%08X", (unsigned)new_cfg->bms_mask);
    }
    
    if (flags & CFG_CHG_CAB_NO) {
        if (new_cfg->cabinet_id >= 1 && new_cfg->cabinet_id <= 3) {
            me->setting.cabinet_id = new_cfg->cabinet_id;
            applied |= CFG_CHG_CAB_NO;
            LOG_I("cabinet_id->%u", new_cfg->cabinet_id);
        } else {
            LOG_W("cabinet_id %u out of range", new_cfg->cabinet_id);
        }
    }
    
    if (flags & CFG_CHG_BRIGHT) {
        uint8_t br = new_cfg->bright;
        if(br > 100U) br = 100U;
        me->setting.bright = br;
        applied |= CFG_CHG_BRIGHT;
        LOG_I("bright->%u%%", br);
    }
    
    if (flags & CFG_CHG_NODE) {
        uint8_t n = new_cfg->node;
        if (n == 'A' || n == 'B') {
            me->setting.node = n;
            applied |= CFG_CHG_NODE;
            LOG_I("node->%c", n);
        } else {
            LOG_W("invalid node: 0x%02X", n);
        }
    }
    
    return applied;
}

static void paras_pub_setting_change(Paras *me, uint16_t change_flags) {
#ifdef WIDETEMP_MODBUS_BENCH
    if (change_flags & CFG_CHG_NODE)
        modbus_note_configured_node(me->setting.node);
#endif
    ParasSettingEvt *evt = Q_NEW(ParasSettingEvt, PARAS_SETTING_SIG);
    if (evt != RT_NULL) {
        evt->setting = me->setting;
        evt->change_flags = change_flags;
        QF_PUBLISH(&evt->super, &me->super);
        LOG_D("Config published, changes=0x%04X", change_flags);
    }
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

    me->setting.smokepre        = FIRE_SMOKE_THRESH;
    me->setting.tempWarn        = FIRE_LEVEL1_THRESH;
    me->setting.tempAlarm       = FIRE_LEVEL2_THRESH;
    me->setting.detector_mask   = 0;
    me->setting.bms_mask        = 0;
    me->setting.cabinet_id      = 1;
    me->setting.bright          = LED_BRIGHT_DEFAULT;
    me->setting.node            = 'A';
    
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
            paras_reset_default(me);
            paras_flash_post_reset_all(me);
            paras_pub_setting_change(me, CFG_CHG_ALL);
            return Q_HANDLED();

        case PARAS_SET_REQ_SIG: {
            ParasSetEvt const *evt = Q_EVT_CAST(ParasSetEvt);
            uint16_t request_flags = evt->change_flags;
            if (request_flags == 0) {
                request_flags = setting_diff(&me->setting, &evt->setting);
            }
            
            if (request_flags == CFG_CHG_NONE) {
                LOG_D("no change");
                return Q_HANDLED();
            }
            
            uint16_t applied = paras_apply_setting(me, &evt->setting, request_flags);
            
            if (applied != CFG_CHG_NONE) {
                paras_flash_post_setting(me);
                paras_pub_setting_change(me, applied);
            }
            
            if (evt->reply_to != RT_NULL && evt->reply_to->prio != 0) {
                ParasSetRspEvt *rsp = Q_NEW(ParasSetRspEvt, PARAS_SET_RSP_SIG);
                if (rsp != RT_NULL) {
                    rsp->success = (applied != CFG_CHG_NONE);
                    rsp->applied_flags = applied;
                    QACTIVE_POST(evt->reply_to, &rsp->super, &me->super);
                }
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

int db_paras_init(void) {
    Paras *me = &paras_inst;
    
#if defined(WIDETEMP_MODBUS_BENCH) && defined(WIDETEMP_MODBUS_CONFIG_WRITE_BENCH)
    if (rt_mutex_init(&bench_db_lock, "mbcfg", RT_IPC_FLAG_PRIO) != RT_EOK)
        return -RT_ERROR;
#elif defined(WIDETEMP_CONFIG_PRODUCTION_CANDIDATE)
    if (rt_mutex_init(&production_db_lock, "pcfg", RT_IPC_FLAG_PRIO) != RT_EOK)
        return -RT_ERROR;
#endif
    struct fdb_default_kv defkv;
    defkv.kvs = default_kv_set;
    defkv.num = sizeof(default_kv_set)/sizeof(default_kv_set[0]);
    RT_ASSERT(fdb_kvdb_init(&me->db, "db_paras", PARAS_PART_NAME, &defkv, RT_NULL) == FDB_NO_ERR);
    
    const char *first = fdb_kv_get(&me->db, KV_FIRST_NAME);
    if (first == RT_NULL||atoi(first) == 0) {
        fdb_kv_set(&me->db, KV_FIRST_NAME, "1");
        paras_reset_default(me);
        fdb_write_kv_blob(me, KV_RECORD_BLOB_NAME,  &me->record,  sizeof(me->record));
        fdb_write_kv_blob(me, KV_RUNNING_BLOB_NAME, &me->running, sizeof(me->running));
        fdb_write_kv_blob(me, KV_SETTING_BLOB_NAME, &me->setting, sizeof(me->setting));
    } else {
        fdb_read_kv_blob(me, KV_RECORD_BLOB_NAME, &me->record, sizeof(me->record));
        fdb_read_kv_blob(me, KV_RUNNING_BLOB_NAME, &me->running, sizeof(me->running));
        fdb_read_kv_blob(me, KV_SETTING_BLOB_NAME, &me->setting, sizeof(me->setting));

        LOG_I("name=%s local=%s",
            me->record.name, me->record.local);

        LOG_I("reboot=%u rt=%lu ft=%lu",
            (unsigned)me->running.reboot_times,
            (unsigned long)me->running.run_time,
            (unsigned long)me->running.fault_time);

        LOG_I("sp=%u tw=%u ta=%u dmsk=%u bmsk=%u",
            (unsigned)me->setting.smokepre,
            (unsigned)me->setting.tempWarn,(unsigned)me->setting.tempAlarm,
            (unsigned)me->setting.detector_mask,(unsigned)me->setting.bms_mask);
    }
    
#if defined(WIDETEMP_MODBUS_BENCH) && defined(WIDETEMP_MODBUS_CONFIG_WRITE_BENCH)
    if (me->setting.node != 'A' && me->setting.node != 'B')
        me->setting.node = MODBUS_CONFIG_DEFAULT_NODE;
    bench_saved_node = read_bench_node(me);
    if (bench_saved_node != 0)
        me->setting.node = bench_saved_node;
#ifdef WIDETEMP_MODBUS_CONFIG_FULL_BENCH
    /* At boot, logical A/B configuration keys still take precedence only when
     * no verified whole-configuration record exists. Never migrate by writing. */
    bool present = false;
    ConfigStore staged;
    struct setting *p = &me->setting;
    const ConfigStoreResult load_result = config_store_flashdb_load_present(&me->db, &staged, &present);
    if (load_result == CONFIG_STORE_OK && present) {
        bench_using_whole_config = true;
        p->node = (uint8_t)staged.node;
        p->smokepre = staged.smoke;
        p->tempWarn = (uint8_t)staged.warn;
        p->tempAlarm = (uint8_t)staged.alarm;
        p->detector_mask = staged.mask_lo;
        p->bms_mask = (uint8_t)staged.bms_mask;
        p->cabinet_id = (uint8_t)staged.cabinet;
        p->bright = (uint8_t)staged.brightness;
    }
    const ConfigStore fallback = {p->node, p->smokepre, p->tempWarn, p->tempAlarm,
        (uint16_t)(p->detector_mask >> 16), (uint16_t)p->detector_mask, p->bms_mask, p->cabinet_id, p->bright};
    config_store_cache_seed(&bench_whole_cache, load_result, present, &staged, &fallback);
    bench_saved_node = p->node;
#endif
#endif
#ifdef WIDETEMP_CONFIG_STARTUP_READ
    ConfigStore stored;
    bool present = false;
    const ConfigStoreResult status = config_store_flashdb_load_domain(
        &me->db, CONFIG_STORE_FLASHDB_PRODUCTION, &stored, &present);
    if (status == CONFIG_STORE_OK && present) {
        production_config_loaded = true;
        me->setting.node = (uint8_t)stored.node;
        me->setting.smokepre = stored.smoke;
        me->setting.tempWarn = (uint8_t)stored.warn;
        me->setting.tempAlarm = (uint8_t)stored.alarm;
        me->setting.detector_mask = stored.mask_lo;
        me->setting.bms_mask = (uint8_t)stored.bms_mask;
        me->setting.cabinet_id = (uint8_t)stored.cabinet;
        me->setting.bright = (uint8_t)stored.brightness;
        LOG_I("production configuration loaded");
    } else if (status != CONFIG_STORE_OK) {
        LOG_W("production configuration unavailable: %d", (int)status);
    }
#ifdef WIDETEMP_CONFIG_PRODUCTION_CANDIDATE
    const ConfigStore active = {
        me->setting.node, me->setting.smokepre, me->setting.tempWarn, me->setting.tempAlarm,
        (uint16_t)(me->setting.detector_mask >> 16), (uint16_t)me->setting.detector_mask,
        me->setting.bms_mask, me->setting.cabinet_id, me->setting.bright
    };
    config_store_cache_seed(&production_config_cache, status, present, &stored, &active);
    production_config_ready = true;
#endif
#endif
    wr_record   = me->record;
    wr_running  = me->running;
    wr_setting  = me->setting;
    
    return RT_EOK;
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
   fmt_time(me->running.run_time, run_str, sizeof(run_str));
   fmt_time(me->running.fault_time, flt_str, sizeof(flt_str));
   
   rt_uint32_t rate = (me->running.run_time > 0) ? 
       (rt_uint32_t)((me->running.fault_time * 10000ULL) / me->running.run_time) : 0;
   
   rt_kprintf("\n[Paras] %s @ %s\n", me->record.name, me->record.local);
   rt_kprintf("Node:%c Cab:%u Reboot:%u Bright:%u%%\n",
              me->setting.node ? (char)me->setting.node : '?',
              (unsigned)me->setting.cabinet_id,
              (unsigned)me->running.reboot_times,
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

static void paras_cmd_set(Paras *me, int argc, char **argv) {
    if (argc < 4) {
        rt_kprintf("Usage: paras set <key> <val>\n"
                   "  smoke warn alarm dmask bmask bright cabinet node\n");
        return;
    }
    
    if (AO_Paras == RT_NULL || AO_Paras->prio == 0) {
        rt_kprintf("AO not ready\n");
        return;
    }
    
    ParasSetEvt *evt = Q_NEW(ParasSetEvt, PARAS_SET_REQ_SIG);
    if (evt == RT_NULL) return;
    
    evt->setting = me->setting;
    evt->change_flags = 0;
    evt->reply_to = RT_NULL;
    
    const char *key = argv[2];
    uint32_t val = strtoul(argv[3], RT_NULL, 0);
    
    if      (rt_strcmp(key, "smoke") == 0)   { evt->setting.smokepre = (uint16_t)val; evt->change_flags = CFG_CHG_SMOKE_PRE; }
    else if (rt_strcmp(key, "warn") == 0)    { evt->setting.tempWarn = (uint8_t)val;  evt->change_flags = CFG_CHG_TEMP_WARN; }
    else if (rt_strcmp(key, "alarm") == 0)   { evt->setting.tempAlarm = (uint8_t)val; evt->change_flags = CFG_CHG_TEMP_ALARM; }
    else if (rt_strcmp(key, "dmask") == 0)   { evt->setting.detector_mask = val;      evt->change_flags = CFG_CHG_DET_MASK; }
    else if (rt_strcmp(key, "bmask") == 0)   { evt->setting.bms_mask = val;           evt->change_flags = CFG_CHG_BMS_MASK; }
    else if (rt_strcmp(key, "bright") == 0)  { evt->setting.bright = (uint8_t)val;    evt->change_flags = CFG_CHG_BRIGHT; }
    else if (rt_strcmp(key, "cabinet") == 0) { evt->setting.cabinet_id = (uint8_t)val; evt->change_flags = CFG_CHG_CAB_NO; }
    else if (rt_strcmp(key, "node") == 0) {
        char ch = argv[3][0];
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (ch == 'A' || ch == 'B') {
            evt->setting.node = (uint8_t)ch;
            evt->change_flags = CFG_CHG_NODE;
        } else {
            rt_kprintf("node: A or B\n");
            QF_gc(&evt->super);
            return;
        }
    }
    else {
        rt_kprintf("Unknown: %s\n", key);
        QF_gc(&evt->super);
        return;
    }
    
    rt_kprintf("%s -> %s\n", key, argv[3]);
    QACTIVE_POST(AO_Paras, &evt->super, RT_NULL);
}

static void paras(int argc, char **argv) {
    Paras *me = &paras_inst;
    
    if (argc < 2) {
        paras_cmd_status(me);
        return;
    }
    
    const char *cmd = argv[1];
    
    if (rt_strcmp(cmd, "set") == 0) {
        paras_cmd_set(me, argc, argv);
    }
    else if (rt_strcmp(cmd, "reset") == 0) {
        if (AO_Paras && AO_Paras->prio) {
            QEvt *evt = Q_NEW(QEvt, PARAS_RESET_SIG);
            if (evt) QACTIVE_POST(AO_Paras, evt, RT_NULL);
            rt_kprintf("Reset sent\n");
        }
    }
    else if (rt_strcmp(cmd, "help") == 0 || rt_strcmp(cmd, "?") == 0) {
        rt_kprintf("paras               - status\n"
                   "paras set <k> <v>   - modify\n"
                   "paras reset         - factory reset\n");
    }
    else {
        rt_kprintf("Unknown: %s\n", cmd);
    }
}
MSH_CMD_EXPORT(paras, Paras <help>);

#endif /* FINSH_USING_MSH && PARAS_USING_MSH */
