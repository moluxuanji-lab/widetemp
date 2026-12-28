/*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author        Version     Notes
 * 2026-01-12     moluxuanji    1.0.0       first version
 */

#include <rtdevice.h>
#include "qpc.h"
#include "paras.h"
#include "canbus.h"
#include "bms.h"
#include "config.h"
#include "signals.h"
#include "events.h"
#include "fire_alarm_eval.h"
#include "bms_codec.h"

#if SW_BASELINE_VER > 255U
#error "SW_BASELINE_VER exceeds BMS 1-byte swVer width"
#endif

typedef char BmsAlarmEnumMatch[
    (FIRE_ALARM_NORM == ALARM_NORM && FIRE_ALARM_L1 == ALARM_L1 && FIRE_ALARM_L2 == ALARM_L2) ? 1 : -1];

Q_DEFINE_THIS_FILE

#define DBG_TAG     "bms"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>
#include "can_rx_diag.h"
#include "bms_detector_cache.h"

#define BMS_MASK_BIT                    (1U << 0)

/*==========================================================================*/
/* CAN 接收统计 */
/*==========================================================================*/
static CanRxDrops bms_drops[CAN_PORT_NUM + 1];

/*==========================================================================*/
/* Active Object 结构 */
/*==========================================================================*/
typedef struct {
    QActive super;
    QTimeEvt tmrInit;                   /* 初始化定时器 */
    QTimeEvt tmrPoll;                   /* 周期请求定时器 */
    QTimeEvt tmrCheck;                  /* 状态检查定时器 */
    QTimeEvt tmrL1;                     /* L1 火警延时定时器 */
    QTimeEvt tmrL2;                     /* L2 火警延时定时器 */
    
    /* 通信状态 */
    rt_tick_t lastRxTick;               /* 最后接收时间戳 */
    uint32_t lastPublishedStatus;       /* 上次发布的状态快照 */

    /* BMS 数据 */
    uint32_t unixTime;                  /* Unix时间戳 */
    int16_t temperature;                /* 温度信息 (℃) */
    uint8_t vendor_id;                  /* 厂家编号 */
    uint8_t software;                   /* 软件版本 */
    
    /* 状态标志 */
    uint8_t isMasked            : 1;    /* 是否被屏蔽 */
    uint8_t isOnline            : 1;    /* 是否在线 */
    uint8_t hasChecksumErr      : 1;    /* 存在校验错误 */
    uint8_t isSettingValid      : 1;    /* 配置有效 */
    uint8_t isInit              : 1;    /* 初始化 */
    uint8_t reserved1           : 3;    /* 保留 */
    
    /* 报警状态 - 实时模式 */
    uint8_t alarmLevel          : 2;    /* 当前确认的报警等级 (AlarmLevel) */
    uint8_t pendingL1           : 1;    /* L1 条件满足，等待确认 */
    uint8_t pendingL2           : 1;    /* L2 条件满足，等待确认 */
    uint8_t reserved2           : 4;    /* 保留 */
    
    /* 发送状态 */
    uint8_t txDetectorIndex     : 3;    /* 当前发送的探测器索引 */
    uint8_t txAnyFltSmoke       : 1;    /* 任一烟雾传感器故障 */
    uint8_t txAnyFltCo          : 1;    /* 任一CO传感器故障 */
    uint8_t txAnyFltTemp        : 1;    /* 任一温度传感器故障 */
    uint8_t txAnyDetOffline     : 1;    /* 任一探测器离线 */
    uint8_t txExtLeak           : 1;    /* 灭火剂泄露 */
    
    uint8_t txIsValveOn         : 1;    /* 阀门状态 */
    uint8_t txFireLevel         : 2;    /* 火警等级 */
    uint8_t reserved3           : 5;    /* 保留 */
    uint8_t txHeartbeat;                /* 心跳计数 */
    
    /* 探测器缓存 */
    BMS_DetCache detCache[DETECTOR_DEF_NUM];
    
    /* 配置参数 */
    struct setting currentSetting;
} BMS;

static BMS BMS_inst;
QActive * const AO_BMS = &BMS_inst.super;

/*==========================================================================*/
/* 状态函数 */
/*==========================================================================*/
static QState BMS_initial(BMS * const me, QEvt const * const e);
static QState BMS_active(BMS * const me, QEvt const * const e);

/*==========================================================================*/
/* CAN 通信 */
/*==========================================================================*/
static void BMS_registerCan(BMS * const me);
static void BMS_processPollTx(BMS * const me);
static inline void BMS_parseTemp(BMS * const me, const uint8_t * const data);
static inline void BMS_parseTime(BMS * const me, const uint8_t * const data);
static void BMS_updateDetectorSummary(BMS * const me);
static void BMS_processRx(BMS * const me, CanRxEvt const * const e);

/*==========================================================================*/
/* 阈值获取 */
/*==========================================================================*/
static int16_t BMS_getTempWarn(BMS const * const me);
static int16_t BMS_getTempAlarm(BMS const * const me);

/*==========================================================================*/
/* 状态管理 */
/*==========================================================================*/
static void BMS_processReset(BMS * const me);
static uint8_t BMS_shouldBeMasked(BMS const * const me);
static void BMS_processMask(BMS * const me);

/*==========================================================================*/
/* 状态发布 */
/*==========================================================================*/
static uint8_t BMS_calcOnlineStatus(BMS * const me, rt_tick_t now);
static uint32_t BMS_packStatus(uint8_t online, uint8_t masked, uint8_t level, uint8_t checksumErr);
static void BMS_publishStatusIfChanged(BMS * const me);

/*==========================================================================*/
/* 火警评估 */
/*==========================================================================*/
static void BMS_evaluateFireCondition(BMS * const me);

/*==========================================================================*/
/* 构造函数 */
/*==========================================================================*/
void BMS_ctor(void) {
    BMS * const me = &BMS_inst;
    
    QActive_ctor(&me->super, Q_STATE_CAST(&BMS_initial));
    
    QTimeEvt_ctorX(&me->tmrInit, &me->super, BMS_INIT_SIG, 0U);
    QTimeEvt_ctorX(&me->tmrPoll, &me->super, BMS_REQ_SIG, 0U);
    QTimeEvt_ctorX(&me->tmrCheck, &me->super, BMS_CHK_SIG, 0U);
    QTimeEvt_ctorX(&me->tmrL1,  &me->super, BMS_L1_SIG, 0U);
    QTimeEvt_ctorX(&me->tmrL2,  &me->super, BMS_L2_SIG, 0U);
}

/*==========================================================================*/
/* 启动函数 */
/*==========================================================================*/
void BMS_start(QPrioSpec const prioSpec,
               QEvt const * * const qSto,
               uint_fast16_t const qLen,
               void * const stkSto,
               uint_fast16_t const stkSize,
               void const * const name)
{
    BMS * const me = &BMS_inst;

    QACTIVE_START(&me->super, prioSpec,
                  qSto, qLen,
                  stkSto, stkSize,
                  (void *)0);

    rt_thread_t thread = (rt_thread_t)&me->super.thread;
    if(thread != RT_NULL){
        rt_strncpy(thread->parent.name, name, RT_NAME_MAX);
    }
}

/*==========================================================================*/
/* 初始状态 */
/*==========================================================================*/
static QState BMS_initial(BMS * const me, QEvt const * const e) {
    RT_UNUSED(e);

    /* 通信状态初始化 */
    me->lastRxTick          = 0U;
    me->lastPublishedStatus = 0xFFFFFFFFU;
    
    /* BMS 数据初始化 */
    me->unixTime            = 0U;
    me->vendor_id           = 0U;
    me->software            = 0U;
    me->temperature         = 0;

    /* 状态标志初始化 */
    me->isMasked            = RT_FALSE;
    me->isOnline            = RT_FALSE;
    me->hasChecksumErr      = RT_FALSE;
    me->isSettingValid      = RT_FALSE;
    me->isInit              = RT_FALSE;
    
    /* 报警状态初始化 */
    me->alarmLevel          = ALARM_NORM;
    me->pendingL1           = 0U;
    me->pendingL2           = 0U;
    
    /* 发送状态初始化 */
    me->txDetectorIndex     = 0U;
    me->txAnyFltSmoke       = 0U;
    me->txAnyFltCo          = 0U;
    me->txAnyFltTemp        = 0U;
    me->txExtLeak           = 0U;
    me->txIsValveOn         = 0U;
    me->txFireLevel         = 0U;
    me->txAnyDetOffline     = 1U;
    me->txHeartbeat         = 0U;

    /* 缓存初始化 */
    rt_memset(me->detCache, 0, sizeof(me->detCache));
    rt_memset(&me->currentSetting, 0, sizeof(me->currentSetting));
    
    /* 订阅信号（按国内及欧洲轨交防火规范，火警状态对外上报锁存至人工手动复位，不订阅 FIRE_CLEAR_SIG） */
    QActive_subscribe(&me->super, SYS_RESET_SIG);
    QActive_subscribe(&me->super, DETECTOR_STATUS_SIG);
    QActive_subscribe(&me->super, DETECTOR_DATA_SIG);
    QActive_subscribe(&me->super, FIRE_LEVEL1_SIG);
    QActive_subscribe(&me->super, FIRE_LEVEL2_SIG);
    QActive_subscribe(&me->super, SYS_VALVE_ON_SIG);
    QActive_subscribe(&me->super, SYS_VALVE_OFF_SIG);
    QActive_subscribe(&me->super, PARAS_SETTING_SIG);
    QActive_subscribe(&me->super, FB_STATE_SIG);
    
    BMS_registerCan(me);

    LOG_D("initialized");
    return Q_TRAN(&BMS_active);
}

/*==========================================================================*/
/* 运行状态 */
/*==========================================================================*/
static QState BMS_active(BMS * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            QTimeEvt_armX(&me->tmrInit, BMS_INIT_MS, 0);
            QTimeEvt_armX(&me->tmrPoll, BMS_REQ_INTERVAL_MS, BMS_REQ_INTERVAL_MS);
            QTimeEvt_armX(&me->tmrCheck, BMS_CHECK_STATUS_MS, BMS_CHECK_STATUS_MS);
            return Q_HANDLED();
        
        case Q_EXIT_SIG:
            QTimeEvt_disarm(&me->tmrPoll);
            QTimeEvt_disarm(&me->tmrCheck);
            return Q_HANDLED();
        
        case BMS_INIT_SIG:
            me->isInit = RT_TRUE;
            return Q_HANDLED();
        
        case PARAS_SETTING_SIG: {
            ParasSettingEvt const * const evt = Q_EVT_CAST(ParasSettingEvt);
            
            me->currentSetting = evt->setting;
            me->isSettingValid = RT_TRUE;

            if ((evt->change_flags == CFG_CHG_ALL) || 
                (evt->change_flags & CFG_CHG_BMS_MASK)) {
                BMS_processMask(me);
            }

            if ((evt->change_flags == CFG_CHG_ALL) ||
                (evt->change_flags & (CFG_CHG_TEMP_WARN | CFG_CHG_TEMP_ALARM))) {
                BMS_evaluateFireCondition(me);
            }
            
            return Q_HANDLED();
        }
        
        case SYS_RESET_SIG:
            BMS_processReset(me);
            return Q_HANDLED();
        
        case BMS_REQ_SIG: 
            BMS_processPollTx(me);
            return Q_HANDLED();
        
        case BMS_CHK_SIG:
            BMS_publishStatusIfChanged(me);
            return Q_HANDLED();
        
        case BMS_L1_SIG: {
            /* 只有当 L1 条件仍然满足时才确认 */
            FireAlarmState alarm = { me->alarmLevel, me->pendingL1, me->pendingL2 };
            bool confirmed = fire_alarm_confirm_l1(&alarm);
            me->alarmLevel = alarm.alarm_level;
            me->pendingL1  = alarm.pending_l1;
            me->pendingL2  = alarm.pending_l2;
            if (confirmed) {
                LOG_W("L1 FIRE(temp:%d)!", (int)me->temperature);
                BMS_publishStatusIfChanged(me);
            }
            return Q_HANDLED();
        }

        case BMS_L2_SIG: {
            /* 只有当 L2 条件仍然满足时才确认 */
            FireAlarmState alarm = { me->alarmLevel, me->pendingL1, me->pendingL2 };
            bool confirmed = fire_alarm_confirm_l2(&alarm);
            me->alarmLevel = alarm.alarm_level;
            me->pendingL1  = alarm.pending_l1;
            me->pendingL2  = alarm.pending_l2;
            if (confirmed) {
                LOG_W("L2 FIRE(temp:%d)!", (int)me->temperature);
                BMS_publishStatusIfChanged(me);
            }
            return Q_HANDLED();
        }
        
        case BMS_RSP_SIG:
            BMS_processRx(me, Q_EVT_CAST(CanRxEvt));
            return Q_HANDLED();
       
        case DETECTOR_STATUS_SIG: {
            DetectorStatusEvt const * const evt = Q_EVT_CAST(DetectorStatusEvt);
            
            if (evt->id >= 1U && evt->id <= DETECTOR_DEF_NUM) {
                uint8_t idx = evt->id - 1U;
                const uint8_t wasFire = me->detCache[idx].isFire;
                bms_detector_status(&me->detCache[idx], evt->masked, evt->online,
                                    evt->alarmLevel, evt->fault);
                if (!wasFire && me->detCache[idx].isFire) {
                    LOG_I("tx det[%u] fire latched", (unsigned)evt->id);
                }
                BMS_updateDetectorSummary(me);
            }
            return Q_HANDLED();
        }
        
        case DETECTOR_DATA_SIG: {
            DetectorDataEvt const * const evt = Q_EVT_CAST(DetectorDataEvt);
            
            if (evt->id >= 1U && evt->id <= DETECTOR_DEF_NUM) {
                uint8_t idx = evt->id - 1U;
                bms_detector_sample(&me->detCache[idx], evt->temperature, evt->co, evt->smoke);
                BMS_updateDetectorSummary(me);
            }
            return Q_HANDLED();
        }
        
        case FB_STATE_SIG: {
            FeedbackEvt const *evt = Q_EVT_CAST(FeedbackEvt);
            uint8_t newLeak = (evt->cylLowPrs[FIRE_CH1] || evt->cylLowPrs[FIRE_CH2]) ? 1U : 0U;
            if (newLeak != me->txExtLeak) {
                LOG_W("tx extLeak %u->%u", (unsigned)me->txExtLeak, (unsigned)newLeak);
                me->txExtLeak = newLeak;
            }
            return Q_HANDLED();
        }
        
        /* 按国内及欧洲轨交防火规范，火警等级锁存至人工手动复位（SYS_RESET_SIG），不随现场信号回落自动清除 */
        case FIRE_LEVEL1_SIG:
            if (me->txFireLevel < ALARM_L1) {
                LOG_W("tx fireLevel %u->%u", (unsigned)me->txFireLevel, (unsigned)ALARM_L1);
                me->txFireLevel = ALARM_L1;
            }
            return Q_HANDLED();
        
        case FIRE_LEVEL2_SIG:
            if (me->txFireLevel != ALARM_L2) {
                LOG_W("tx fireLevel %u->%u", (unsigned)me->txFireLevel, (unsigned)ALARM_L2);
                me->txFireLevel = ALARM_L2;
            }
            return Q_HANDLED();
        
        case SYS_VALVE_ON_SIG:
            me->txIsValveOn = 1U;
            return Q_HANDLED();
        
        case SYS_VALVE_OFF_SIG:
            me->txIsValveOn = 0U;
            return Q_HANDLED();
        
        default:
            return Q_SUPER(&QHsm_top);
    }
}

/*==========================================================================*/
/* CAN 过滤器注册 */
/*==========================================================================*/
static void BMS_registerCan(BMS * const me) {
    if (AO_Canbus == RT_NULL || AO_Canbus->prio == 0U) {
        LOG_E("Canbus not ready");
        return;
    }
    
    CanRegEvt * const evt = Q_NEW(CanRegEvt, CAN_REG_SIG);
    evt->act  = AO_BMS;
    evt->sig  = BMS_RSP_SIG;
    evt->id   = BMS_CAN_ID_TEMP;
    evt->mask = BMS_CAN_ID_TIME;
    evt->mode = CAN_MATCH_EXACT;
    evt->port = CAN_PORT_2;
    QACTIVE_POST(AO_Canbus, &evt->super, &me->super);

    LOG_D("CAN filter registered");
}

/*==========================================================================*/
/* 发送请求 */
/*==========================================================================*/
static void BMS_processPollTx(BMS * const me) {
    if (me->isMasked) return;

    if (AO_Canbus == RT_NULL || AO_Canbus->prio == 0U) {
        LOG_E("Canbus not ready");
        return;
    }

    CanTxEvt * const txEvt = Q_NEW(CanTxEvt, CAN_TX_SIG);

    /* 构建 CAN 帧头 */
    txEvt->port        = CAN_PORT_2;
    txEvt->msg.id      = BMS_CAN_ID_UPLOAD;
    txEvt->msg.ide     = RT_CAN_EXTID;
    txEvt->msg.rtr     = RT_CAN_DTR;
    txEvt->msg.len     = 8U;

    /* 构建数据帧 */
    uint8_t idx = me->txDetectorIndex;
    BmsUploadInput in = {
        .detector_id     = (uint8_t)(idx + 1U),
        .is_init         = me->isInit,
        .any_flt_smoke   = me->txAnyFltSmoke,
        .any_flt_co      = me->txAnyFltCo,
        .any_flt_temp    = me->txAnyFltTemp,
        .is_dv_on        = RT_FALSE,
        .ext_leak        = me->txExtLeak,
        .is_valve_on     = me->txIsValveOn,
        .any_det_offline = me->txAnyDetOffline,
        .fire_level      = me->txFireLevel,
        .sw_baseline_ver = SW_BASELINE_VER,
        .heartbeat       = me->txHeartbeat++,
        .bms_offline     = RT_FALSE,
        .temp_val        = me->detCache[idx].temperature,
        .co_val          = me->detCache[idx].coVal,
        .flt_smoke       = me->detCache[idx].hasFltSmoke,
        .flt_co          = me->detCache[idx].hasFltCo,
        .flt_temp        = me->detCache[idx].hasFltTemp,
        .det_offline     = me->detCache[idx].hasFltComm,
        .det_fire        = me->detCache[idx].isFire,
        .det_no_sample   = me->detCache[idx].masked
    };

    bms_codec_pack_upload(&in, txEvt->msg.data);

    /* 轮询上传下一个探测器数据 */
    me->txDetectorIndex = (me->txDetectorIndex + 1U) % DETECTOR_DEF_NUM;

    QACTIVE_POST(AO_Canbus, &txEvt->super, AO_BMS);

    LOG_D("TX detector=%d", (int)(idx + 1U));
}

/*==========================================================================*/
/* 响应处理 */
/*==========================================================================*/
static inline void BMS_parseTemp(BMS * const me, const uint8_t * const data) {
    const uint8_t vendor_id   = data[1];
    const uint8_t software    = data[2];
    const uint8_t temp_raw    = data[3];
    
    if (temp_raw > 240U) {
        /* 校验正确但温度字段无效：通信仍存活，陈旧样本立即失效。 */
        me->temperature = 0;
        me->pendingL1 = 0U;
        me->pendingL2 = 0U;
        QTimeEvt_disarm(&me->tmrL1);
        QTimeEvt_disarm(&me->tmrL2);
        static rt_uint32_t bad_temp_cnt = 0U;
        if ((bad_temp_cnt & 63U) == 0U) {
            LOG_W("invalid BMS temperature raw=%u", (unsigned)temp_raw);
        }
        bad_temp_cnt++;
        return;
    }
    
    const int16_t temperature = (int16_t)temp_raw - 40;
    static uint8_t info_logged = 0U;
    if (!info_logged || me->vendor_id != vendor_id || me->software != software) {
        info_logged = 1U;
        LOG_I("BMS info: vendor=%u sw=%u t=%d",
              (unsigned)vendor_id, (unsigned)software, (int)temperature);
    }
    
    me->vendor_id   = vendor_id;
    me->software    = software;
    me->temperature = temperature;
    
    LOG_D("TEMP vendor=%u temp=%d", (unsigned)vendor_id, (int)temperature);

    // 发布事件
    BmsDataEvt * const evt = Q_NEW(BmsDataEvt, BMS_DATA_SIG);
    evt->vendor_id   = vendor_id;
    evt->software    = software;
    evt->temperature = temperature;
    QACTIVE_PUBLISH(&evt->super, &me->super);
    
    BMS_evaluateFireCondition(me);
}

static inline void BMS_parseTime(BMS * const me, const uint8_t * const data) {
    uint16_t year   = ((uint16_t)data[0] << 8) | data[1];
    uint8_t  month  = data[2];
    uint8_t  day    = data[3];
    uint8_t  hour   = data[4];
    uint8_t  minute = data[5];
    uint8_t  second = data[6];
    if (year < 1970U || year > 9999U || month < 1U || month > 12U ||
        day < 1U || day > 31U || hour > 23U || minute > 59U || second > 59U) {
        LOG_W("invalid BMS time fields");
        return;
    }
    
    struct tm tm_val = {0};
    tm_val.tm_year = (int)year - 1900;
    tm_val.tm_mon  = (int)month - 1;
    tm_val.tm_mday = (int)day;
    tm_val.tm_hour = (int)hour;
    tm_val.tm_min  = (int)minute;
    tm_val.tm_sec  = (int)second;
    tm_val.tm_isdst = -1;
    
    const time_t raw_time = mktime(&tm_val);
    if (raw_time == (time_t)-1 || (uint64_t)raw_time > UINT32_MAX ||
        tm_val.tm_year != (int)year - 1900 || tm_val.tm_mon != (int)month - 1 ||
        tm_val.tm_mday != (int)day || tm_val.tm_hour != (int)hour ||
        tm_val.tm_min != (int)minute || tm_val.tm_sec != (int)second) {
        LOG_W("invalid or unrepresentable BMS time");
        return;
    }
    me->unixTime = (uint32_t)raw_time;
    
    LOG_D("TIME %04u-%02u-%02u %02u:%02u:%02u -> unix=%u",
          (unsigned)year, (unsigned)month, (unsigned)day,
          (unsigned)hour, (unsigned)minute, (unsigned)second,
          (unsigned)me->unixTime);
    
    BmsTimeEvt * const evt = Q_NEW(BmsTimeEvt, BMS_TIME_SIG);
    evt->unixTime = me->unixTime;
    QACTIVE_PUBLISH(&evt->super, &me->super);
}

static void BMS_processRx(BMS * const me, CanRxEvt const * const e) {
    if (me->isMasked) {
        LOG_D("RX dropped: masked");
        return;
    }
    
    const uint32_t id = e->msg.id;
    if (!BMS_IS_VALID_ID(id)) {
        LOG_W("RX invalid ID 0x%08X", (unsigned)id);
        return;
    }

    if (e->msg.ide != RT_CAN_EXTID || e->msg.rtr != RT_CAN_DTR || e->msg.len != 8U) {
        can_rx_reject(bms_drops, e);
        return;
    }

    const uint8_t * const data = e->msg.data;

    /* 校验和 */
    const uint8_t calcSum = bms_codec_checksum(data, 7U);
    if (!bms_codec_verify_frame(data)) {
        if (!me->hasChecksumErr) {
            me->hasChecksumErr = RT_TRUE;
            LOG_E("checksum err:rx=0x%02X calc=0x%02X", data[7], calcSum);
            BMS_publishStatusIfChanged(me);
        }
        return;
    }
    
    /* 校验通过 */
    if (me->hasChecksumErr) {
        me->hasChecksumErr = RT_FALSE;
        LOG_I("checksum err cleared");
    }
    
    me->lastRxTick = rt_tick_get();
    
    /* 分发处理 */
    switch (id) {
        case BMS_CAN_ID_TEMP: BMS_parseTemp(me, data); break;
        case BMS_CAN_ID_TIME: BMS_parseTime(me, data); break;
        default: break;
    }

    BMS_publishStatusIfChanged(me);
}

/*==========================================================================*/
/* 探测器状态汇总 */
/*==========================================================================*/
static void BMS_updateDetectorSummary(BMS * const me) {
    uint8_t anyFltSmoke   = 0U;
    uint8_t anyFltCo      = 0U;
    uint8_t anyFltTemp    = 0U;
    uint8_t anyDetOffline = 0U;
    
    for (uint8_t i = 0U; i < DETECTOR_DEF_NUM; ++i) {
        BMS_DetCache const * const d = &me->detCache[i];
        
        if (d->hasFltSmoke)  anyFltSmoke   = 1U;
        if (d->hasFltCo)     anyFltCo      = 1U;
        if (d->hasFltTemp)   anyFltTemp    = 1U;
        if (d->hasFltComm)   anyDetOffline = 1U;
        
        if (anyFltSmoke && anyFltCo && anyFltTemp && anyDetOffline) {
            break;
        }
    }
    
    me->txAnyFltSmoke   = anyFltSmoke;
    me->txAnyFltCo      = anyFltCo;
    me->txAnyFltTemp    = anyFltTemp;
    me->txAnyDetOffline = anyDetOffline;
}

/*==========================================================================*/
/* 温度阈值获取 */
/*==========================================================================*/
static int16_t BMS_getTempWarn(BMS const * const me) {
    if (me->isSettingValid) {
        return (int16_t)me->currentSetting.tempWarn;
    }
    return FIRE_LEVEL1_THRESH;
}

static int16_t BMS_getTempAlarm(BMS const * const me) {
    if (me->isSettingValid) {
        return (int16_t)me->currentSetting.tempAlarm;
    }
    return FIRE_LEVEL2_THRESH;
}

/*==========================================================================*/
/* 复位处理 */
/*==========================================================================*/
static void BMS_processReset(BMS * const me) {
    LOG_I("reset");
    /* 停止定时器 */
    QTimeEvt_disarm(&me->tmrL1);
    QTimeEvt_disarm(&me->tmrL2);
    
    /* 清除报警状态 */
    me->alarmLevel = ALARM_NORM;
    me->pendingL1  = 0U;
    me->pendingL2  = 0U;
    
    me->hasChecksumErr = RT_FALSE;
    me->temperature = 0;
    
    // 清除发送缓存
    me->txFireLevel = ALARM_NORM;
    for(uint8_t i = 0; i < DETECTOR_DEF_NUM; i++) {
        me->detCache[i].isFire = 0U;
    }
    
    me->lastPublishedStatus = 0xFFFFFFFFU;
    BMS_publishStatusIfChanged(me);
}

/*==========================================================================*/
/* 屏蔽状态更新 */
/*==========================================================================*/
static uint8_t BMS_shouldBeMasked(BMS const * const me) {
    if (!me->isSettingValid) {
        return me->isMasked;
    }
    
    if (me->currentSetting.bms_mask & BMS_MASK_BIT) {
        /* 火警触发时保持原状态，否则允许屏蔽 */
        if (me->alarmLevel >= ALARM_L1) {
            LOG_W("mask ignored: alm=%u active", (unsigned)me->alarmLevel);
            return me->isMasked;
        }
        return RT_TRUE;
    }
    
    return RT_FALSE;
}

static void BMS_processMask(BMS * const me) {
    uint8_t shouldMask = BMS_shouldBeMasked(me);
    
    if (shouldMask != me->isMasked) {
        if (shouldMask) {
            LOG_W("masked");
            /* 屏蔽时停止定时器并清除 pending */
            QTimeEvt_disarm(&me->tmrL1);
            QTimeEvt_disarm(&me->tmrL2);
            me->pendingL1 = 0U;
            me->pendingL2 = 0U;
        } else {
            LOG_I("unmasked");
        }
        me->isMasked = shouldMask;
        BMS_publishStatusIfChanged(me);
    }
}

/*==========================================================================*/
/* 在线状态更新 */
/*==========================================================================*/
static uint8_t BMS_calcOnlineStatus(BMS * const me, rt_tick_t now) {
    rt_tick_t threshold = rt_tick_from_millisecond(BMS_OFFLINE_TIMEOUT_MS);
    
    uint8_t online = (me->lastRxTick != 0U) && 
                   ((now - me->lastRxTick) <= threshold) ? 1U : 0U;
    
    return online;
}

/*==========================================================================*/
/* 状态打包 */
/*==========================================================================*/
static uint32_t BMS_packStatus(uint8_t masked, uint8_t online, uint8_t level, uint8_t checksumErr) {
    uint32_t status = 0U;
    status |= ((uint32_t)masked      & 1U) << 0U;
    status |= ((uint32_t)online      & 1U) << 1U;
    status |= ((uint32_t)level       & 3U) << 2U;
    status |= ((uint32_t)checksumErr & 1U) << 4U;
    return status;
}

/*==========================================================================*/
/* 状态发布（去重） */
/*==========================================================================*/
static void BMS_publishStatusIfChanged(BMS * const me) {
    rt_tick_t now = rt_tick_get();
    
    /* 在线判定 */
    uint8_t online = BMS_calcOnlineStatus(me, now);
    if (online != me->isOnline) {
        if(online){
            LOG_I("online");
        } else {
            if (me->pendingL1 || me->pendingL2 || me->alarmLevel > ALARM_NORM) {
                LOG_W("offline(clr pend=%u/%u keep alm=%u)",
                      (unsigned)me->pendingL1, (unsigned)me->pendingL2,
                      (unsigned)me->alarmLevel);
            } else {
                LOG_W("offline");
            }
            /* 离线时停止定时器并清除 pending */
            QTimeEvt_disarm(&me->tmrL1);
            QTimeEvt_disarm(&me->tmrL2);
            me->pendingL1 = 0U;
            me->pendingL2 = 0U;
        }
        me->isOnline = online;
    }
    
    uint32_t packed = BMS_packStatus(me->isMasked, online, me->alarmLevel, me->hasChecksumErr);
    if (packed == me->lastPublishedStatus) return;
    me->lastPublishedStatus = packed;

    BmsStatusEvt * const evt = Q_NEW(BmsStatusEvt, BMS_STATUS_SIG);
    evt->online      = me->isOnline;
    evt->masked      = me->isMasked;
    evt->alarmLevel  = me->alarmLevel;
    evt->checksumErr = me->hasChecksumErr;
    QACTIVE_PUBLISH(&evt->super, &me->super);
}

/*==========================================================================*/
/* 火警条件评估 - 实时模式（自动降级） */
/*==========================================================================*/
static void BMS_evaluateFireCondition(BMS * const me) {
    bool enabled = (!me->isMasked && me->isOnline);
    int16_t tempWarn  = BMS_getTempWarn(me);
    int16_t tempAlarm = BMS_getTempAlarm(me);

    FireAlarmState alarm = { me->alarmLevel, me->pendingL1, me->pendingL2 };
    FireAlarmEvalResult res = fire_alarm_eval_sample(&alarm, enabled, me->temperature, tempWarn, tempAlarm);
    me->alarmLevel = alarm.alarm_level;
    me->pendingL1  = alarm.pending_l1;
    me->pendingL2  = alarm.pending_l2;

    if (!enabled) return;

    /* ========== L2 评估 ========== */
    if (res.arm_l2) {
        QTimeEvt_armX(&me->tmrL2, FIRE_LEVEL2_TIME, 0U);
        LOG_I("L2 pending set(temp=%d>=%d)", (int)me->temperature, (int)tempAlarm);
    } else if (res.disarm_l2) {
        QTimeEvt_disarm(&me->tmrL2);
        LOG_I("L2 pending clr(temp=%d<%d)", (int)me->temperature, (int)tempAlarm);
    }
    if (res.prev_level == ALARM_L2 && res.new_level < ALARM_L2) {
        LOG_I("L2 clr(temp=%d<%d)", (int)me->temperature, (int)tempAlarm);
    }

    /* ========== L1 评估 ========== */
    if (res.arm_l1) {
        QTimeEvt_armX(&me->tmrL1, FIRE_LEVEL1_TIME, 0U);
        LOG_I("L1 pending set(temp=%d>=%d)", (int)me->temperature, (int)tempWarn);
    } else if (res.disarm_l1) {
        QTimeEvt_disarm(&me->tmrL1);
        LOG_I("L1 pending clr(temp=%d<%d)", (int)me->temperature, (int)tempWarn);
    }
    if (res.prev_level >= ALARM_L1 && res.new_level == ALARM_NORM) {
        LOG_I("L1 clr(temp=%d<%d)", (int)me->temperature, (int)tempWarn);
    }

    /* 等级变化时强制发布 */
    if (res.level_changed) {
        me->lastPublishedStatus = 0xFFFFFFFFU;
    }
}

/*=================================================
=========================*/
/* MSH 调试命令 */
/*==========================================================================*/
#define BMS_USING_MSH
#if defined(FINSH_USING_MSH) && defined(BMS_USING_MSH)

static const char* BMS_alarmToStr(uint8_t level){
   switch(level){
       case ALARM_NORM: return "NORM";
       case ALARM_L1:   return "L1";
       case ALARM_L2:   return "L2";
       default:         return "?";
   }
}

static void BMS_cmdStatus(void){
   BMS * const me = &BMS_inst;
   rt_tick_t now = rt_tick_get();
   uint8_t online = BMS_calcOnlineStatus(me, now);
   
   time_t t = (time_t)me->unixTime;
   struct tm tm_val;
   localtime_r(&t, &tm_val);
   
   const char *l1, *l2;
   if(me->alarmLevel >= ALARM_L1)  l1 = "FIRE";
   else if(me->pendingL1)          l1 = "PEND";
   else                            l1 = "-";
   
   if(me->alarmLevel >= ALARM_L2)  l2 = "FIRE";
   else if(me->pendingL2)          l2 = "PEND";
   else                            l2 = "-";
   
   rt_kprintf("\n[BMS] Online:%s Masked:%s Alarm:%s ChkErr:%s L1:%s L2:%s\n",
              online ? "Y" : "N", me->isMasked ? "Y" : "N",
              BMS_alarmToStr(me->alarmLevel), me->hasChecksumErr ? "Y" : "N",
              l1, l2);
   rt_kprintf("      Vendor:%u Temp:%dC\n", (unsigned)me->vendor_id, (int)me->temperature);
   rt_kprintf("      Time:%04d-%02d-%02d %02d:%02d:%02d\n",
              tm_val.tm_year + 1900, tm_val.tm_mon + 1, tm_val.tm_mday,
              tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec);
   rt_kprintf("      TX Det:%d Valve:%s Fire:%u Heart:%u Flt:%s%s%s%s\n",
              (int)(me->txDetectorIndex + 1),
              me->txIsValveOn ? "ON" : "-",
              (unsigned)me->txFireLevel,
              (unsigned)me->txHeartbeat,
              me->txAnyFltSmoke ? "S" : "",
              me->txAnyFltCo ? "C" : "",
              me->txAnyFltTemp ? "T" : "",
              me->txAnyDetOffline ? "O" : "");
}

static void bms(int argc, char **argv) {
    BMS * const me = &BMS_inst;
   
    if(argc < 2){
        BMS_cmdStatus();
        return;
    }
   
    const char *cmd = argv[1];
   
    if(rt_strcmp(cmd, "set") == 0){
       if(argc < 3){
           rt_kprintf("bms set <0|1|2>\n");
           return;
       }
       int level = atoi(argv[2]);
       if(level == 0){
           LOG_W("MSH bms reset");
           BMS_processReset(me);
           rt_kprintf("BMS reset\n");
       } else if(level == 1 || level == 2){
           if(me->isMasked){
               rt_kprintf("Error: masked\n");
               return;
           }
           if(level == 1 && me->alarmLevel >= ALARM_L1){
               rt_kprintf("L1 already\n");
               return;
           }
           if(level == 2 && me->alarmLevel >= ALARM_L2){
               rt_kprintf("L2 already\n");
               return;
           }
           me->alarmLevel = (uint8_t)level;
           me->pendingL1 = 0U;
           me->pendingL2 = 0U;
           QTimeEvt_disarm(&me->tmrL1);
           QTimeEvt_disarm(&me->tmrL2);
           me->lastPublishedStatus = 0xFFFFFFFFU;
           LOG_W("L%d FIRE (manual)!", level);
           BMS_publishStatusIfChanged(me);
           rt_kprintf("BMS -> L%d\n", level);
       } else {
           rt_kprintf("0/1/2\n");
       }
   }
   else {
       rt_kprintf("bms [set <0|1|2>]\n");
   }
}
MSH_CMD_EXPORT(bms, BMS debug);

#endif /* FINSH_USING_MSH && BMS_USING_MSH */
