 /*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */

#include <rtdevice.h>
#include <board.h>
#include "qpc.h"
#include "logstore.h"
#include "config.h"
#include "signals.h"
#include "events.h"

Q_DEFINE_THIS_FILE

#define DBG_TAG     "logstore"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>

#define LOGSTORE_DATA_TAG "Data"

typedef struct {
    QActive super;
    QTimeEvt store;
    int16_t detector_temp[DETECTOR_DEF_NUM];
    uint16_t detector_smoke[DETECTOR_DEF_NUM];
    int16_t bms_temp;
    /* 上次存储的数据（用于变化检测） */
    int16_t last_bms_temp;
    int16_t last_detector_temp[DETECTOR_DEF_NUM];
    uint16_t last_detector_smoke[DETECTOR_DEF_NUM];
} LogStore;

static LogStore LogStore_inst;
QActive * const AO_LogStore = &LogStore_inst.super;

static QState logStore_initial(LogStore *me, QEvt const * const e);
static QState logStore_active(LogStore *me, QEvt const * const e);

static void process_log_store(LogStore *me);
static void system_time_maintain(uint32_t bms_ts);
    
void LogStore_ctor(void) {
    LogStore *me = &LogStore_inst;
    QActive_ctor(&me->super, Q_STATE_CAST(&logStore_initial));
    QTimeEvt_ctorX(&me->store, &me->super, LOG_STORE_SIG,  0U);
}

void LogStore_start(QPrioSpec const prioSpec,
    QEvt const * * const qSto,
    uint_fast16_t const qLen,
    void * const stkSto,
    uint_fast16_t const stkSize,
    void const * const name)
{
    LogStore *me = &LogStore_inst;

    QACTIVE_START(&me->super, prioSpec,
                  qSto, qLen,
                  stkSto, stkSize,
                  (void *)0);

    rt_thread_t thread = (rt_thread_t)&me->super.thread;
    if (thread != RT_NULL) {
        rt_strncpy(thread->parent.name, name, RT_NAME_MAX);
    }
}

static QState logStore_initial(LogStore *me, QEvt const * const e) {
    RT_UNUSED(e);
    
    rt_memset(me->detector_temp, 0, sizeof(me->detector_temp));
    rt_memset(me->detector_smoke, 0, sizeof(me->detector_smoke));
    me->bms_temp = 0;
    
    rt_memset(me->last_detector_temp, 0, sizeof(me->last_detector_temp));
    rt_memset(me->last_detector_smoke, 0, sizeof(me->last_detector_smoke));
    me->last_bms_temp = 0;
    
    QActive_subscribe(&me->super, DETECTOR_DATA_SIG);
    QActive_subscribe(&me->super, BMS_DATA_SIG);
    QActive_subscribe(&me->super, BMS_TIME_SIG);
    
    system_time_maintain(0);
    LOG_D("initialized");
    return Q_TRAN(&logStore_active);
}

static QState logStore_active(LogStore *me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            QTimeEvt_armX(&me->store, LOG_DEF_STORE_MS, LOG_DEF_STORE_MS);
            return Q_HANDLED();
        
        case Q_EXIT_SIG:
            QTimeEvt_disarm(&me->store);
            return Q_HANDLED();
        
        case DETECTOR_DATA_SIG: {
            DetectorDataEvt const * evt = Q_EVT_CAST(DetectorDataEvt);
            if (evt->id>0u && evt->id<=DETECTOR_DEF_NUM) {
                me->detector_temp[evt->id - 1] = evt->temperature;
                me->detector_smoke[evt->id - 1] = evt->smoke;
            } else {
                LOG_W("det id bad %u",(unsigned int)evt->id);
            }
            return Q_HANDLED();
        }
        
        case BMS_DATA_SIG:{
            BmsDataEvt const * evt = Q_EVT_CAST(BmsDataEvt);
            me->bms_temp = evt->temperature;
            LOG_D("bms t=%d", (int)evt->temperature);
            return Q_HANDLED();
        }
        case BMS_TIME_SIG: {
            BmsTimeEvt const * evt = Q_EVT_CAST(BmsTimeEvt);
            system_time_maintain(evt->unixTime);
            return Q_HANDLED();
        }
        
        case LOG_STORE_SIG:
            process_log_store(me);
            return Q_HANDLED();
        
        default:
            return Q_SUPER(&QHsm_top);
    }
}

static uint8_t check_data_changed(LogStore *me) {
   if (me->bms_temp != me->last_bms_temp) {
       return 1U;
   }
   
   if (rt_memcmp(me->detector_temp, me->last_detector_temp, sizeof(me->detector_temp)) != 0) {
       return 1U;
   }
   
   if (rt_memcmp(me->detector_smoke, me->last_detector_smoke, sizeof(me->detector_smoke)) != 0) {
       return 1U;
   }
   
   return 0U;
}

static void process_log_store(LogStore *me) {
    if (!check_data_changed(me)) return;
    
    char line[256];
    char *p = line;
    char * const end = line + sizeof(line) - 3;
 

    time_t now = time(RT_NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);

    int n = rt_snprintf(p, (rt_size_t)(end - p),
                        "%04d-%02d-%02d %02d:%02d:%02d",
                        tm_now.tm_year + 1900,
                        tm_now.tm_mon + 1,
                        tm_now.tm_mday,
                        tm_now.tm_hour,
                        tm_now.tm_min,
                        tm_now.tm_sec);
   if (n > 0) p += n;

   for (uint8_t i = 0U; i < DETECTOR_DEF_NUM && p < end; i++) {
       n = rt_snprintf(p, (rt_size_t)(end - p),
                       ",%d,%u",
                       (int)me->detector_temp[i],
                       (unsigned)me->detector_smoke[i]);
       if (n > 0) p += n;
   }
   
   if (p < end) {
       n = rt_snprintf(p, (rt_size_t)(end - p), ",%d", (int)me->bms_temp);
       if (n > 0) p += n;
   }
   
   *p++ = '\r';
   *p++ = '\n';
   *p   = '\0';

   LOG_D("csv len=%d", (int)(p - line));
   /* newline must stay RT_FALSE because `line` already ends with "\r\n".
    * Routed via ulog_output("Data"); keep runtime ulog filters from suppressing INFO/"Data". */
   ulog_output(LOG_LVL_INFO, LOGSTORE_DATA_TAG, RT_FALSE, "%s", line);
   
   /* 更新快照 */
   rt_memcpy(me->last_detector_temp, me->detector_temp, sizeof(me->detector_temp));
   rt_memcpy(me->last_detector_smoke, me->detector_smoke, sizeof(me->detector_smoke));
   me->last_bms_temp = me->bms_temp;
}

static void system_time_maintain(uint32_t bms_ts) {
    time_t now = time(RT_NULL);

    if (now < (time_t)RTC_DEF_UNIX_TS) {
        struct timeval tv;
        tv.tv_sec = (time_t)RTC_DEF_UNIX_TS;
        tv.tv_usec = 0;
        if (settimeofday(&tv, RT_NULL) != 0) {
            LOG_W("rtc set fail");
        } else {
            LOG_I("rtc init");
        }
        return;
    }

    if (bms_ts == 0) {
        return;
    }

    if (bms_ts < RTC_DEF_UNIX_TS) {
        static rt_tick_t last_bad_ts_tick = 0U;
        static uint8_t bad_ts_logged = 0U;
        rt_tick_t tick_now = rt_tick_get();
        if (!bad_ts_logged || (tick_now - last_bad_ts_tick) >= rt_tick_from_millisecond(3600000U)) {
            bad_ts_logged = 1U;
            last_bad_ts_tick = tick_now;
            LOG_W("bms ts rejected: %lu < %lu",
                  (unsigned long)bms_ts, (unsigned long)RTC_DEF_UNIX_TS);
        }
        return;
    }

    if ((now < (time_t)(bms_ts - RTC_SYNC_THRESHOLD)) ||
       (now > (time_t)(bms_ts + RTC_SYNC_THRESHOLD))) {
        struct timeval tv;
        tv.tv_sec  = (time_t)bms_ts;
        tv.tv_usec = 0;
        if (settimeofday(&tv, RT_NULL) != 0) {
            LOG_W("rtc set fail");
        } else {
            LOG_I("rtc %ld->%lu",(long)now,(unsigned long)bms_ts);
        }
    }
}

//#define LOGSTORE_USING_MSH
#if defined(FINSH_USING_MSH) && defined(LOGSTORE_USING_MSH)

static void logstore(int argc, char **argv){
    RT_UNUSED(argc);
    RT_UNUSED(argv);
   
    LogStore *me = &LogStore_inst;
   
    time_t now = time(RT_NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
   
    rt_kprintf(" Interval: %u ms\n", (unsigned)LOG_DEF_STORE_MS);
    rt_kprintf(" RTC: %04d-%02d-%02d %02d:%02d:%02d\n",
                tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
                tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
    rt_kprintf(" BMS Temp: %d C\n", (int)me->bms_temp);
   
    /* ID */
    rt_kprintf(" ID   |");
    for(int i = 0; i < DETECTOR_DEF_NUM; i++) rt_kprintf("%4d", i + 1);
    rt_kprintf("\n");
   
    /* Temp */
    rt_kprintf(" Temp |");
    for(int i = 0; i < DETECTOR_DEF_NUM; i++) rt_kprintf("%4d", (int)me->detector_temp[i]);
    rt_kprintf("\n");
   
    /* Smoke */
    rt_kprintf(" Smoke|");
    for(int i = 0; i < DETECTOR_DEF_NUM; i++) rt_kprintf("%4u", (unsigned)me->detector_smoke[i]);
    rt_kprintf("\n");
}
MSH_CMD_EXPORT(logstore, show logstore status);

#endif /* FINSH_USING_MSH && LOGSTORE_USING_MSH */
