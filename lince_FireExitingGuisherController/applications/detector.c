/*
* Copyright (c) 2026 Winner Lince Co., Ltd.
*
* Change Logs:
* Date           Author       	Version		Notes
* 2026-01-12     moluxuanji   	1.0.0		first version
*/

#include <rtdevice.h>
#include "qpc.h"
#include "detector.h"
#include "installed_detectors.h"
#include "canbus.h"
#include "paras.h"
#include "config.h"
#include "signals.h"
#include "events.h"
#include "fire_alarm_eval.h"
#include "status_logic.h"

typedef char DetectorAlarmEnumMatch[
    (FIRE_ALARM_NORM == ALARM_NORM && FIRE_ALARM_L1 == ALARM_L1 && FIRE_ALARM_L2 == ALARM_L2) ? 1 : -1];

Q_DEFINE_THIS_FILE

#define DBG_TAG     "detector"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>
#include "can_rx_diag.h"

#define DETECTOR_OFFLINE_MS             (DETECTOR_REQ_INTERVAL_MS * DETECTOR_DEF_NUM * 3U)

#include "modbus_detector_telemetry.h"

typedef char DetectorModbusCountIsRepresentable[
    (DETECTOR_DEF_NUM > 0 && DETECTOR_DEF_NUM <= MODBUS_DETECTOR_MAX) ? 1 : -1];
static uint8_t installed_count = DETECTOR_DEF_NUM;
static ModbusDetectorState modbus_detectors[DETECTOR_DEF_NUM];

void Detector_getModbusSnapshot(ModbusDetectorSnapshot *snapshot)
{
   ModbusDetectorState observations[DETECTOR_DEF_NUM];
   rt_base_t level = rt_hw_interrupt_disable();
   rt_tick_t now = rt_tick_get();
   unsigned count = installed_count;
   rt_memcpy(observations, modbus_detectors, sizeof(observations));
   rt_hw_interrupt_enable(level);

   /* A confirmed alarm blocks masking. Keep that slot visible until reset. */
   for (unsigned i = count; i < DETECTOR_DEF_NUM; ++i) {
       if (!observations[i].masked)
           count = i + 1;
   }
   modbus_detector_snapshot(observations, count, now,
                            rt_tick_from_millisecond(DETECTOR_OFFLINE_MS), snapshot);
}

/**
* @brief 单个探测器的运行数据
*/
static CanRxDrops detector_drops[CAN_PORT_NUM + 1];

typedef struct {
   /* 定时器 */
   QTimeEvt tmrL1;                      /* L1 火警确认定时器 */
   QTimeEvt tmrL2;                      /* L2 火警确认定时器 */
   
   /* 通信时间戳 */
   rt_tick_t lastRxTickPort1;           /* Port1 上次收包时间 (0=从未收到) */
   rt_tick_t lastRxTickPort2;           /* Port2 上次收包时间 (0=从未收到) */
   
   /* 状态快照 (用于去重发布) */
   uint32_t lastPublishedStatus;
   
   /* 传感器数据 */
   int16_t  temperature;                /* 温度 (℃) */
   uint16_t smoke;                      /* 烟雾值（mg/m3） */
   uint16_t co;                         /* CO（PPM） */
   uint8_t  sensorFault        : 5;     /* 探头上报的传感器故障字节 */
   
   /* 状态标志 */
   uint8_t  isBusBroken        : 1;     /* 总线开路：每次发布由端口活跃度重算覆盖 */
   uint8_t  res                : 2;     /* 保留 */
   
   uint8_t isOnline            : 1;     /* 在线状态 (任一端口有效即在线) */
   uint8_t isMasked            : 1;     /* 屏蔽状态 */
   
   /* 报警状态 - 实时模式 */
   uint8_t alarmLevel          : 2;     /* 当前确认的报警等级 (AlarmLevel) */
   uint8_t pendingL1           : 1;     /* L1 条件满足，等待确认 */
   uint8_t pendingL2           : 1;     /* L2 条件满足，等待确认 */
   
   uint8_t nextTxPort          : 1;     /* 下次发送端口 (0=Port1, 1=Port2) */
   uint8_t smokeHigh           : 1;     /* 烟雾是否已超过预警阈值 */
} Detector_Data;

/**
* @brief Detector AO 主结构体
*/
typedef struct {
   QActive super;
   
   QTimeEvt tmrPoll;                   /* 周期轮询定时器 */
   QTimeEvt tmrCheck;                  /* 周期状态检查定时器 */
   
   /* 探测器数据数组 */
   Detector_Data detectors[DETECTOR_DEF_NUM];
   
   /* 轮询状态 */
   uint8_t  pollIndex;                 /* 当前轮询索引 */
   uint8_t  isAwaitingAck   : 1;       /* 是否等待回包 */
   uint8_t  hasRetried      : 1;       /* 是否已重发过 */
   
   /* 配置 */
   uint8_t isSettingValid   : 1;       /* 配置是否有效 */
   uint8_t allMaskedLogged  : 1;       /* 是否已记录全部屏蔽告警 */
   uint8_t  reservedBits    : 4;
   struct setting currentSetting;      /* 当前配置 */
} Detector;

static Detector Detector_inst;
QActive * const AO_Detector = &Detector_inst.super;

/*==========================================================================*/
/* 状态函数 */
/*==========================================================================*/
static QState Detector_initial(Detector * const me, QEvt const * const e);
static QState Detector_active(Detector * const me, QEvt const * const e);

/*==========================================================================*/
/* CAN 通信 */
/*==========================================================================*/
static void Detector_registerCan(Detector * const me);
static void Detector_processPollTx(Detector * const me);
static void Detector_processRx(Detector * const me, CanRxEvt const * const e);

/*==========================================================================*/
/* 阈值获取 */
/*==========================================================================*/
static int16_t Detector_getTempWarn(Detector const * const me);
static int16_t Detector_getTempAlarm(Detector const * const me);
static uint16_t Detector_getSmokePre(Detector const * const me);

/*==========================================================================*/
/* 状态管理 */
/*==========================================================================*/
static void Detector_processReset(Detector * const me, uint8_t id);
static void Detector_processCheck(Detector * const me);
static uint8_t Detector_shouldBeMasked(Detector * const me, uint8_t idx);
static void Detector_processMask(Detector * const me, uint8_t idx);

/*==========================================================================*/
/* 状态发布 */
/*==========================================================================*/
static uint8_t Detector_calcPortOkMask(Detector_Data const * const d, rt_tick_t now);
static uint32_t Detector_packStatus(uint8_t masked, uint8_t online, uint8_t level, 
                                   uint8_t senFault, uint8_t busBroken);
static void Detector_publishStatusIfChanged(Detector * const me, uint8_t idx);

/*==========================================================================*/
/* 火警评估 */
/*==========================================================================*/
static void Detector_evaluateFireCondition(Detector * const me, uint8_t idx);

/*==========================================================================*/
/* AO 构造与启动 */
/*==========================================================================*/
void Detector_ctor(void){
   Detector * const me = &Detector_inst;
   
   QActive_ctor(&me->super, Q_STATE_CAST(&Detector_initial));
   
   /* 每个探头的 L1/L2 定时器 (使用偏移 sig 区分) */
   for(uint8_t i = 0U; i < DETECTOR_DEF_NUM; ++i){
       QTimeEvt_ctorX(&me->detectors[i].tmrL1, &me->super, 
                      (enum_t)(DETECTOR_L1_SIG + i), 0U);
       QTimeEvt_ctorX(&me->detectors[i].tmrL2, &me->super, 
                      (enum_t)(DETECTOR_L2_SIG + i), 0U);
   }
   
   /* 周期定时器 */
   QTimeEvt_ctorX(&me->tmrPoll,  &me->super, DETECTOR_REQ_SIG, 0U);
   QTimeEvt_ctorX(&me->tmrCheck, &me->super, DETECTOR_CHK_SIG, 0U);
}

void Detector_start(QPrioSpec const prioSpec,
                   QEvt const * * const qSto,
                   uint_fast16_t const qLen,
                   void * const stkSto,
                   uint_fast16_t const stkSize,
                   void const * const name)
{
   Detector * const me = &Detector_inst;
   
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
/* 状态函数 */
/*==========================================================================*/
static QState Detector_initial(Detector * const me, QEvt const * const e){
   RT_UNUSED(e);
   
   /* 轮询状态初始化 */
   me->pollIndex      = 0U;
   me->isAwaitingAck  = RT_FALSE;
   me->hasRetried     = RT_FALSE;
   me->isSettingValid = RT_FALSE;
   me->allMaskedLogged = 0U;
   
   /* 探测器数据初始化 */
   for(uint8_t i = 0U; i < DETECTOR_DEF_NUM; ++i){
       Detector_Data * const d = &me->detectors[i];
       
       d->lastRxTickPort1     = 0U;
       d->lastRxTickPort2     = 0U;
       d->lastPublishedStatus = 0xFFFFFFFFU;  /* 强制首次发布 */
       
       d->temperature      = 0;
       d->smoke            = 0U;
       d->co               = 0U;
       d->sensorFault      = 0U;
       
       d->isOnline         = 0U;
       d->isMasked         = 0U;
       d->alarmLevel       = ALARM_NORM;
       d->pendingL1        = 0U;
       d->pendingL2        = 0U;
       d->nextTxPort       = 0U;
       d->smokeHigh        = 0U;
       d->isBusBroken      = 0U;   /* 未观测到任何端口之前不算总线开路 */
   }
   
   QActive_subscribe(&me->super, PARAS_SETTING_SIG);
   QActive_subscribe(&me->super, SYS_RESET_SIG);
   
   Detector_registerCan(me);
   
   LOG_D("initialized");
   
   return Q_TRAN(&Detector_active);
}

static QState Detector_active(Detector * const me, QEvt const * const e){
   switch(e->sig){
       case Q_ENTRY_SIG:
           QTimeEvt_armX(&me->tmrPoll,  DETECTOR_REQ_INTERVAL_MS, DETECTOR_REQ_INTERVAL_MS);
           QTimeEvt_armX(&me->tmrCheck, DETECTOR_CHECK_STATUS_MS, DETECTOR_CHECK_STATUS_MS);
           return Q_HANDLED();
           
       case Q_EXIT_SIG:
           QTimeEvt_disarm(&me->tmrPoll);
           QTimeEvt_disarm(&me->tmrCheck);
           return Q_HANDLED();

       case PARAS_SETTING_SIG: {
           ParasSettingEvt const * evt = Q_EVT_CAST(ParasSettingEvt);
           me->currentSetting = evt->setting;
           me->isSettingValid = RT_TRUE;
           
           if((evt->change_flags == CFG_CHG_ALL) ||
              (evt->change_flags & CFG_CHG_DET_MASK)){
               for(uint8_t i = 0U; i < DETECTOR_DEF_NUM; ++i){
                   Detector_processMask(me, i);
               }
               rt_base_t level = rt_hw_interrupt_disable();
               installed_count = (uint8_t)installed_detectors(me->currentSetting.detector_count);
               rt_hw_interrupt_enable(level);
           }
           
           if((evt->change_flags == CFG_CHG_ALL) ||
              (evt->change_flags & (CFG_CHG_TEMP_WARN | CFG_CHG_TEMP_ALARM | CFG_CHG_SMOKE_PRE))){
               for(uint8_t i = 0U; i < DETECTOR_DEF_NUM; ++i){
                   Detector_evaluateFireCondition(me, i);
               }
           }
           return Q_HANDLED();
       }
       
       case SYS_RESET_SIG:
           LOG_W("MSH det reset id=all");
       Detector_processReset(me, 0); // 0:复位所有探测器
           return Q_HANDLED();
       
       case DETECTOR_REQ_SIG:
           Detector_processPollTx(me);
           return Q_HANDLED();
           
       case DETECTOR_RSP_SIG:
           Detector_processRx(me, Q_EVT_CAST(CanRxEvt));
           return Q_HANDLED();
       
       case DETECTOR_CHK_SIG:
           Detector_processCheck(me);
           return Q_HANDLED();

       default:
           /* L1 确认超时信号处理 */
           if(e->sig >= DETECTOR_L1_SIG && 
              e->sig < (enum_t)(DETECTOR_L1_SIG + DETECTOR_DEF_NUM)){
               uint8_t idx = (uint8_t)(e->sig - DETECTOR_L1_SIG);
               Detector_Data * const d = &me->detectors[idx];
               
               /* 只有当 L1 条件仍然满足时才确认 */
               FireAlarmState alarm = { d->alarmLevel, d->pendingL1, d->pendingL2 };
               bool confirmed = fire_alarm_confirm_l1(&alarm);
               d->alarmLevel = alarm.alarm_level;
               d->pendingL1  = alarm.pending_l1;
               d->pendingL2  = alarm.pending_l2;
               if (confirmed) {
                   LOG_W("[%d]L1 FIRE(t=%d s=%u co=%u f=0x%02X)!",
                         (int)(idx + 1), (int)d->temperature,
                         (unsigned)d->smoke, (unsigned)d->co,
                         (unsigned)d->sensorFault);
                   Detector_publishStatusIfChanged(me, idx);
               }
               return Q_HANDLED();
           }
           /* L2 确认超时信号处理 */
           else if(e->sig >= DETECTOR_L2_SIG && 
                   e->sig < (enum_t)(DETECTOR_L2_SIG + DETECTOR_DEF_NUM)){
               uint8_t idx = (uint8_t)(e->sig - DETECTOR_L2_SIG);
               Detector_Data * const d = &me->detectors[idx];
               
               /* 只有当 L2 条件仍然满足时才确认 */
               FireAlarmState alarm = { d->alarmLevel, d->pendingL1, d->pendingL2 };
               bool confirmed = fire_alarm_confirm_l2(&alarm);
               d->alarmLevel = alarm.alarm_level;
               d->pendingL1  = alarm.pending_l1;
               d->pendingL2  = alarm.pending_l2;
               if (confirmed) {
                   LOG_W("[%d]L2 FIRE(t=%d s=%u co=%u f=0x%02X)!",
                         (int)(idx + 1), (int)d->temperature,
                         (unsigned)d->smoke, (unsigned)d->co,
                         (unsigned)d->sensorFault);
                   Detector_publishStatusIfChanged(me, idx);
               }
               return Q_HANDLED();
           }
           else return Q_SUPER(&QHsm_top);
   }
}

/*==========================================================================*/
/* CAN 通信 */
/*==========================================================================*/
static void Detector_registerCan(Detector * const me){
   if(AO_Canbus == RT_NULL || AO_Canbus->prio == 0U){
       LOG_E("canbus not ready");
       return;
   }
   
   CanRegEvt * const evt = Q_NEW(CanRegEvt, CAN_REG_SIG);
   evt->act  = AO_Detector;
   evt->sig  = DETECTOR_RSP_SIG;
   evt->id   = CAN_ID_DETECTOR_RSP(1);
   evt->mask = CAN_ID_DETECTOR_RSP(DETECTOR_DEF_NUM);
   evt->mode = CAN_MATCH_RANGE;
   evt->port = CAN_PORT_ALL;
   QACTIVE_POST(AO_Canbus, &evt->super, &me->super);
   
   LOG_D("can reg done");
}

static void Detector_processPollTx(Detector * const me){
   uint8_t idx = me->pollIndex;
   uint8_t isRetry = RT_FALSE;
   
   if(!me->isAwaitingAck || me->detectors[idx].isMasked){
       /* 无等待 或 当前探头被屏蔽：推进到下一个 */
       idx = (uint8_t)((idx + 1U) % DETECTOR_DEF_NUM);
       me->isAwaitingAck = RT_FALSE;
       me->hasRetried    = RT_FALSE;
   } else if(!me->hasRetried){
       /* 第一次超时：重发（翻转端口） */
       me->hasRetried = RT_TRUE;
       isRetry = RT_TRUE;
   } else {
       /* 第二次超时：放弃，推进 */
       LOG_D("[%d]timeout", (int)(idx + 1));
       idx = (uint8_t)((idx + 1U) % DETECTOR_DEF_NUM);
       me->isAwaitingAck = RT_FALSE;
       me->hasRetried    = RT_FALSE;
   }
   
   /* === 跳过屏蔽探头 === */
   for(uint8_t i = 0U; i < DETECTOR_DEF_NUM; ++i){
       if(!me->detectors[idx].isMasked) break;
       idx = (uint8_t)((idx + 1U) % DETECTOR_DEF_NUM);
   }
   
   /* 全部屏蔽 */
   if(me->detectors[idx].isMasked){
       if(!me->allMaskedLogged){
           me->allMaskedLogged = 1U;
           LOG_W("all detectors masked");
       }
       return;
   }
   if(me->allMaskedLogged){
       me->allMaskedLogged = 0U;
       LOG_I("detector poll resumed");
   }
   
   me->pollIndex = idx;
   
   /* 发送 CAN 请求 */
   if(AO_Canbus == RT_NULL || AO_Canbus->prio == 0U){
       LOG_E("canbus not ready");
       return;
   }
   CanTxEvt * const tx = Q_NEW(CanTxEvt, CAN_TX_SIG);
   Detector_Data * const d = &me->detectors[idx];
   if(isRetry){
       /* 重发时翻转端口 (利用冗余链路) */
       d->nextTxPort = (uint8_t)!d->nextTxPort;
       LOG_D("[%d] retry on port%d", (int)(idx + 1), d->nextTxPort ? 2 : 1);
   }
   
   tx->port        = d->nextTxPort ? CAN_PORT_2 : CAN_PORT_1;
   tx->msg.id      = CAN_ID_DETECTOR_REQ(idx + 1);
   tx->msg.ide     = RT_CAN_EXTID;
   tx->msg.rtr     = RT_CAN_DTR;
   tx->msg.len     = 8U;
   tx->msg.data[0] = idx + 1U;
   tx->msg.data[1] = 0xFFU;
   rt_memset(&tx->msg.data[2], 0, 6);
   
   QACTIVE_POST(AO_Canbus, &tx->super, AO_Detector);
   
   me->isAwaitingAck = RT_TRUE;
   
   LOG_D("[%d] tx port%d%s", (int)(idx + 1), d->nextTxPort ? 2 : 1, isRetry ? " (retry)" : "");
}

static void Detector_processRx(Detector * const me, CanRxEvt const * const e){
   if(!IS_DETECTOR_RSP_ID(e->msg.id)){
       LOG_D("rx bad id 0x%08X", (unsigned)e->msg.id);
       return;
   }
   
   if (e->msg.ide != RT_CAN_EXTID || e->msg.rtr != RT_CAN_DTR ||
       e->msg.len < 7U || e->msg.len > 8U) {
       can_rx_reject(detector_drops, e);
       return;
   }

   if (e->port != CAN_PORT_1 && e->port != CAN_PORT_2) {
       can_rx_reject_port(detector_drops, e);
       return;
   }

   uint8_t detectorId = GET_DETECTOR_ID_FROM_RSP(e->msg.id);
   if(detectorId < 1U || detectorId > DETECTOR_DEF_NUM){
       LOG_D("rx invalid id=%d", (int)detectorId);
       return;
   }
   
   uint8_t idx = (uint8_t)(detectorId - 1U);
   Detector_Data * const d = &me->detectors[idx];
   
   if(d->isMasked){
       LOG_D("[%d]rx drop: masked", (int)detectorId);
       return;
   }
   
   /* 更新端口时间戳 */
   rt_tick_t now = rt_tick_get();
   if(e->port == CAN_PORT_1){
       d->lastRxTickPort1 = now;
   } else {
       d->lastRxTickPort2 = now;
   }
   
   /* 保存旧值用于变化检测 */
   int16_t  oldTemp  = d->temperature;
   uint16_t oldSmoke = d->smoke;
   uint16_t oldCo    = d->co;
   uint8_t oldSensorFault = d->sensorFault;
   
   /* 解析协议数据 */
   const uint8_t *data = (const uint8_t *)e->msg.data;
   
   uint16_t rawTemp    = (uint16_t)(((uint16_t)data[3] << 3) | ((uint16_t)data[4] >> 5));
   rawTemp &= 0x07FFU;
   
   uint16_t rawCo      = (uint16_t)(((uint16_t)data[4] << 6) | ((uint16_t)data[5] >> 2));
   rawCo &= 0x07FFU;
   
   uint16_t rawSmoke   = (uint16_t)(((uint16_t)data[5] << 7) | ((uint16_t)data[6] >> 1));
   rawSmoke &= 0x01FFU;
   
   int16_t  newTemp    = (int16_t)((rawTemp / 10U) - 40);
   uint16_t newCo      = (uint16_t)rawCo;
   uint16_t newSmoke   = (uint16_t)(((uint32_t)rawSmoke * 101U) / 100U);
   
   d->temperature  = newTemp;
   d->smoke        = newSmoke;
   d->co           = newCo;
   d->sensorFault = (uint8_t)((data[0] >> 3) & 0x1FU);

   const ModbusDetectorReading reading = {
       newTemp, newSmoke, newCo, d->sensorFault
   };
   rt_base_t level = rt_hw_interrupt_disable();
   modbus_detector_note_reply(&modbus_detectors[idx], e->port == CAN_PORT_2, now, &reading);
   rt_hw_interrupt_enable(level);
   
   /* 收到当前等待的探头回包：结束等待 */
   if(idx == me->pollIndex){
       me->isAwaitingAck = RT_FALSE;
       me->hasRetried    = RT_FALSE;
   }
   
   LOG_D("[%d]rx port%d t=%d s=%u co=%u f=0x%02X",
     (int)detectorId,
     (int)(e->port == CAN_PORT_2 ? 2 : 1),
     (int)newTemp,
     (unsigned)newSmoke,
     (unsigned)newCo,
     (unsigned)d->sensorFault);
   
   /* 首个有效样本必须发布，即使数值恰好等于清空后的 0。 */
   if((newTemp != oldTemp) || (newSmoke != oldSmoke) || (newCo != oldCo) || !d->isOnline){
       DetectorDataEvt * const evt = Q_NEW(DetectorDataEvt, DETECTOR_DATA_SIG);
       evt->id          = detectorId;
       evt->temperature = newTemp;
       evt->smoke       = newSmoke;
       evt->co          = newCo;
       QACTIVE_PUBLISH(&evt->super, &me->super);
   }
   
   // 探测器内的传感器自检状态变化
   if(oldSensorFault != d->sensorFault){
       if(d->sensorFault){
           LOG_W("[%d]sensor fault: 0x%02X", (int)(idx + 1), (unsigned)d->sensorFault);
       } else {
           LOG_I("[%d]sensor fault cleared", (int)(idx + 1));
       }
   }
   
   /* 先评估火警条件，再发布状态 */
   Detector_evaluateFireCondition(me, idx);
   Detector_publishStatusIfChanged(me, idx);
}

/*==========================================================================*/
/* 阈值获取 */
/*==========================================================================*/
static int16_t Detector_getTempWarn(Detector const * const me){
   if(me->isSettingValid){
       return (int16_t)me->currentSetting.tempWarn;
   }
   return FIRE_LEVEL1_THRESH;
}

static int16_t Detector_getTempAlarm(Detector const * const me){
   if(me->isSettingValid){
       return (int16_t)me->currentSetting.tempAlarm;
   }
   return FIRE_LEVEL2_THRESH;
}

static uint16_t Detector_getSmokePre(Detector const * const me){
   if(me->isSettingValid){
       return me->currentSetting.smokepre;
   }
   return FIRE_SMOKE_THRESH;
}

/*==========================================================================*/
/* 状态管理 */
/*==========================================================================*/
static void Detector_resetOne(Detector * const me, uint8_t idx){
   Detector_Data * const d = &me->detectors[idx];
   
   /* 停止定时器 */
   QTimeEvt_disarm(&d->tmrL1);
   QTimeEvt_disarm(&d->tmrL2);
   
   /* 清除报警状态 */
   d->alarmLevel = ALARM_NORM;
   d->pendingL1  = 0U;
   d->pendingL2  = 0U;
   
   /* 清除数据 */
   d->temperature  = 0;
   d->smoke        = 0U;
   d->co           = 0U;
   d->sensorFault  = 0U;
   d->smokeHigh    = 0U;

   {
       rt_base_t level = rt_hw_interrupt_disable();
       modbus_detector_invalidate(&modbus_detectors[idx]);
       rt_hw_interrupt_enable(level);
   }
   
   /* Apply any exclusion deferred by a confirmed alarm. */
   Detector_processMask(me, idx);
   /* 强制下次发布 */
   d->lastPublishedStatus = 0xFFFFFFFFU;
   Detector_publishStatusIfChanged(me, idx);
   
   LOG_I("[%d]reset", (int)(idx + 1));
}

static void Detector_processReset(Detector * const me, uint8_t id){
   if(id == 0U){
       LOG_I("reset all");
       for(uint8_t i = 0U; i < DETECTOR_DEF_NUM; ++i){
           Detector_resetOne(me, i);
       }
       return;
   }
   
   if(id > DETECTOR_DEF_NUM){
       LOG_W("reset invalid id=%d", (int)id);
       return;
   }
   
   Detector_resetOne(me, (uint8_t)(id - 1U));
}

static void Detector_processCheck(Detector * const me){
   for(uint8_t i = 0U; i < DETECTOR_DEF_NUM; ++i){
       Detector_publishStatusIfChanged(me, i);
   }

   {
       rt_tick_t maxAge = rt_tick_from_millisecond(DETECTOR_OFFLINE_MS);
       rt_base_t level = rt_hw_interrupt_disable();
       rt_tick_t now = rt_tick_get();
       for(uint8_t i = 0U; i < DETECTOR_DEF_NUM; ++i){
           modbus_detector_expire(&modbus_detectors[i], now, maxAge);
       }
       rt_hw_interrupt_enable(level);
   }
}

static uint8_t Detector_shouldBeMasked(Detector * const me, uint8_t idx){
   Detector_Data * const d = &me->detectors[idx];
   
   if(!me->isSettingValid){
       return d->isMasked;
   }
   
   const int newMasked = detector_excluded(me->currentSetting.detector_count,
                                           me->currentSetting.detector_mask, idx);
   
   if(newMasked){
       /* 火警确认时保持原状态，否则允许屏蔽 */
       if(d->alarmLevel >= ALARM_L1){
           LOG_W("[%d]mask ignored: alm=%u active", (int)(idx + 1), (unsigned)d->alarmLevel);
           return d->isMasked;
       }
       return RT_TRUE;
   }
   
   return RT_FALSE;
}

static void Detector_processMask(Detector * const me, uint8_t idx){
   Detector_Data * const d = &me->detectors[idx];
   uint8_t shouldMask = Detector_shouldBeMasked(me, idx);
   
   if(shouldMask != d->isMasked){
       if(shouldMask){
           LOG_W("[%d] masked", (int)(idx + 1));
           /* Re-enabling a slot must wait for a new frame. */
           d->lastRxTickPort1 = d->lastRxTickPort2 = 0U;
           d->temperature = 0;
           d->smoke = d->co = 0U;
           d->sensorFault = 0U;
           /* 屏蔽时停止定时器并清除 pending */
           QTimeEvt_disarm(&d->tmrL1);
           QTimeEvt_disarm(&d->tmrL2);
           d->pendingL1 = 0U;
           d->pendingL2 = 0U;
           d->smokeHigh = 0U;
       } else {
           LOG_I("[%d] unmasked", (int)(idx + 1));
       }
       d->isMasked = shouldMask;
       {
           rt_base_t level = rt_hw_interrupt_disable();
           modbus_detector_set_masked(&modbus_detectors[idx], shouldMask);
           rt_hw_interrupt_enable(level);
       }
       Detector_publishStatusIfChanged(me, idx);
   }
}

/*==========================================================================*/
/* 状态发布 */
/*==========================================================================*/
/**
* @brief 计算端口有效掩码
* @return bit0=Port1 OK, bit1=Port2 OK
*/
static uint8_t Detector_calcPortOkMask(Detector_Data const * const d, rt_tick_t now){
   rt_tick_t threshold = rt_tick_from_millisecond(DETECTOR_OFFLINE_MS);
   
   uint8_t p1Ok = (d->lastRxTickPort1 != 0U) && 
                  ((now - d->lastRxTickPort1) <= threshold) ? 1U : 0U;
   uint8_t p2Ok = (d->lastRxTickPort2 != 0U) && 
                  ((now - d->lastRxTickPort2) <= threshold) ? 1U : 0U;
   
   return (uint8_t)(p1Ok | (p2Ok << 1));
}

/**
* @brief 打包状态为32位快照 (用于去重发布)
* 
* bit layout:
*   [0]     masked
*   [1]     online
*   [2:3]   alarmLevel
*   [4:11]  sensorFault
*   [12]    busBroken
*/
static uint32_t Detector_packStatus(uint8_t masked, uint8_t online, uint8_t level, 
                                   uint8_t senFault, uint8_t busBroken)
{
   uint32_t status = 0U;
   status |= ((uint32_t)masked      & 0x1U)  << 0U;
   status |= ((uint32_t)online      & 0x1U)  << 1U;
   status |= ((uint32_t)level       & 0x3U)  << 2U;
   status |= ((uint32_t)senFault    & 0xFFU) << 4U;
   status |= ((uint32_t)busBroken   & 0x1U)  << 12U;
   return status;
}

/**
* @brief 状态变化时发布事件
*/
static void Detector_publishStatusIfChanged(Detector * const me, uint8_t idx){
   Detector_Data * const d = &me->detectors[idx];
   rt_tick_t now = rt_tick_get();
   
   uint8_t portOkMask = Detector_calcPortOkMask(d, now);
   uint8_t online    = (portOkMask != 0U) ? RT_TRUE : RT_FALSE;
   uint8_t busBroken = status_logic_bus_broken(portOkMask);

   /* 在线/断路判定 */
   if(online != d->isOnline){
       if(online){
           if(busBroken){
               LOG_W("[%d]online port=0x%X(bus broken)", (int)(idx + 1), (unsigned)portOkMask);
           } else {
               LOG_I("[%d]online port=0x%X", (int)(idx + 1), (unsigned)portOkMask);
           }
       } else {
           if(d->pendingL1 || d->pendingL2 || d->alarmLevel > ALARM_NORM){
               LOG_W("[%d]offline(clr pend=%u/%u keep alm=%u)",
                     (int)(idx + 1), (unsigned)d->pendingL1,
                     (unsigned)d->pendingL2, (unsigned)d->alarmLevel);
           } else {
               LOG_W("[%d]offline", (int)(idx + 1));
           }
           /* 离线时停止定时器并清除 pending，但保留已确认的报警等级 */
           QTimeEvt_disarm(&d->tmrL1);
           QTimeEvt_disarm(&d->tmrL2);
           d->pendingL1 = 0U;
           d->pendingL2 = 0U;
           d->smokeHigh = 0U;
       }
       d->isOnline = online;
   }
   else if(online && busBroken != d->isBusBroken){
       if(busBroken){
           LOG_W("[%d]bus broken port=0x%02X", (int)(idx + 1), (unsigned)portOkMask);
       } else {
           LOG_I("[%d]bus restored", (int)(idx + 1));
       }
   }
   /* 断路标志始终跟随端口观测重算，屏蔽/离线槽位不会被旧值污染 */
   d->isBusBroken = busBroken;

   uint32_t packed = Detector_packStatus(d->isMasked, online, d->alarmLevel, d->sensorFault, busBroken);
   if(packed == d->lastPublishedStatus) return;
   d->lastPublishedStatus = packed;
   
   /* 发布状态事件 */
   DetectorStatusEvt * const evt = Q_NEW(DetectorStatusEvt, DETECTOR_STATUS_SIG);
   evt->id         = (uint8_t)(idx + 1U);
   evt->online     = d->isOnline;
   evt->masked     = d->isMasked;
   evt->busBroken  = busBroken;
   evt->fault      = d->sensorFault;
   evt->alarmLevel = d->alarmLevel;
   QACTIVE_PUBLISH(&evt->super, &me->super);
}

/*==========================================================================*/
/* 火警评估 - 实时模式（自动降级） */
/*==========================================================================*/

/**
* @brief 评估火警条件
* 
* 实时模式（自动降级）：
* - 温度达到阈值 → 启动确认定时器 → 超时后确认报警
* - 温度低于阈值 → 取消 pending，并清除已确认的报警等级
*/
static void Detector_evaluateFireCondition(Detector * const me, uint8_t idx){
    if(idx >= DETECTOR_DEF_NUM) return;

    Detector_Data * const d = &me->detectors[idx];
    bool enabled = (!d->isMasked && d->isOnline);
    int16_t tempWarn  = Detector_getTempWarn(me);
    int16_t tempAlarm = Detector_getTempAlarm(me);

    FireAlarmState alarm = { d->alarmLevel, d->pendingL1, d->pendingL2 };
    FireAlarmEvalResult res = fire_alarm_eval_sample(&alarm, enabled, d->temperature, tempWarn, tempAlarm);
    d->alarmLevel = alarm.alarm_level;
    d->pendingL1  = alarm.pending_l1;
    d->pendingL2  = alarm.pending_l2;

    if (!enabled) return;

    uint16_t smokePre = Detector_getSmokePre(me);
    if(!d->smokeHigh && d->smoke >= smokePre){
        d->smokeHigh = 1U;
        LOG_W("[%d]smoke high(%u>=%u)", (int)(idx + 1), (unsigned)d->smoke, (unsigned)smokePre);
    } else if(d->smokeHigh && d->smoke < smokePre){
        d->smokeHigh = 0U;
        LOG_I("[%d]smoke norm(%u<%u)", (int)(idx + 1), (unsigned)d->smoke, (unsigned)smokePre);
    }

    /* ========== L2 评估 ========== */
    if (res.arm_l2) {
        QTimeEvt_armX(&d->tmrL2, FIRE_LEVEL2_TIME, 0U);
        LOG_I("[%d]L2 pending set(temp=%d>=%d)", (int)(idx + 1), (int)d->temperature, (int)tempAlarm);
    } else if (res.disarm_l2) {
        QTimeEvt_disarm(&d->tmrL2);
        LOG_I("[%d]L2 pending clr(temp=%d<%d)", (int)(idx + 1), (int)d->temperature, (int)tempAlarm);
    }
    if (res.prev_level == ALARM_L2 && res.new_level < ALARM_L2) {
        LOG_I("[%d]L2->L1(temp=%d<%d)", (int)(idx + 1), (int)d->temperature, (int)tempAlarm);
    }

    /* ========== L1 评估 ========== */
    if (res.arm_l1) {
        QTimeEvt_armX(&d->tmrL1, FIRE_LEVEL1_TIME, 0U);
        LOG_I("[%d]L1 pending set(temp=%d>=%d)", (int)(idx + 1), (int)d->temperature, (int)tempWarn);
    } else if (res.disarm_l1) {
        QTimeEvt_disarm(&d->tmrL1);
        LOG_I("[%d]L1 pending clr(temp=%d<%d)", (int)(idx + 1), (int)d->temperature, (int)tempWarn);
    }
    if (res.prev_level >= ALARM_L1 && res.new_level == ALARM_NORM) {
        LOG_I("[%d]L1->NORM(temp=%d<%d)", (int)(idx + 1), (int)d->temperature, (int)tempWarn);
    }

    /* ========== 等级变化时强制发布 ========== */
    if (res.level_changed) {
        d->lastPublishedStatus = 0xFFFFFFFFU;
    }
}

/*==========================================================================*/
/* MSH 调试命令 */
/*==========================================================================*/
#define DETECTOR_USING_MSH
#if defined(FINSH_USING_MSH) && defined(DETECTOR_USING_MSH)

static const char* Detector_alarmLevelToStr(AlarmLevel level){
   switch(level){
       case ALARM_NORM:     return "NORM";
       case ALARM_L1:       return "L1";
       case ALARM_L2:       return "L2";
       default:             return "?";
   }
}

static const char* Detector_faultToStr(uint8_t fault, char *buf, size_t len){
   if(fault == 0){
       return "-";
   }
   size_t pos = 0;
   if((fault & 0x01) && pos < len - 1) buf[pos++] = 'V';
   if((fault & 0x02) && pos < len - 1) buf[pos++] = 'S';
   if((fault & 0x04) && pos < len - 1) buf[pos++] = 'C';
   if((fault & 0x08) && pos < len - 1) buf[pos++] = 'T';
   if((fault & 0x10) && pos < len - 1) buf[pos++] = 'H';
   buf[pos] = '\0';
   return buf;
}

static void Detector_cmdStatus(void) {
    Detector * const me = &Detector_inst;
    rt_tick_t now = rt_tick_get();
    char fbuf[8];
    
    rt_kprintf("\n[Detector] Poll:%d Await:%s Retry:%s\n",
               (int)(me->pollIndex + 1),
               me->isAwaitingAck ? "Y" : "N",
               me->hasRetried ? "Y" : "N");
    
    rt_kprintf("ID  ST  MSK BUS ALM   TEMP SMOKE   CO FAULT P1 P2 L1   L2\n");
    rt_kprintf("--- --- --- --- ---- ----- ----- ---- ----- -- -- ---- ----\n");
    
    for(int i = 0; i < DETECTOR_DEF_NUM; i++){
        Detector_Data * const d = &me->detectors[i];
        uint8_t portOk = Detector_calcPortOkMask(d, now);
        
        const char *st  = d->isOnline ? "ON" : "OFF";
        const char *msk = d->isMasked ? "Y" : "-";
        const char *bus = (d->isOnline && d->isBusBroken) ? "X" : "-";
        const char *p1  = (portOk & 1U) ? "+" : "-";
        const char *p2  = (portOk & 2U) ? "+" : "-";
        
        const char *l1, *l2;
        if(d->alarmLevel >= ALARM_L1)  l1 = "FIRE";
        else if(d->pendingL1)          l1 = "PEND";
        else                           l1 = "-";
        
        if(d->alarmLevel >= ALARM_L2)  l2 = "FIRE";
        else if(d->pendingL2)          l2 = "PEND";
        else                           l2 = "-";
        
        rt_kprintf("%3d %-3s %-3s %-3s %-4s %5d %5u %4u %-5s %-2s %-2s %-4s %-4s\n",
                   i + 1,
                   st,
                   msk,
                   bus,
                   Detector_alarmLevelToStr(d->alarmLevel),
                   (int)d->temperature,
                   (unsigned)d->smoke,
                   (unsigned)d->co,
                   Detector_faultToStr(d->sensorFault, fbuf, sizeof(fbuf)),
                   p1, p2,
                   l1, l2);
    }
}

static void Detector_cmdSet(int argc, char **argv){
   if(argc < 3){
       rt_kprintf("Usage:det set <id|all> <0|1|2>  (0=reset, 1=L1, 2=L2)\n");
       return;
   }
   
   Detector * const me = &Detector_inst;
   uint8_t id;
   int level;
   
   if(rt_strcmp(argv[2], "all") == 0){
       if(argc < 4){
           rt_kprintf("Usage:det set all <0|1|2>\n");
           return;
       }
       level = atoi(argv[3]);
       if(level != 0){
           rt_kprintf("Err:'all' only supports 0 (reset)\n");
           return;
       }
       LOG_W("MSH det reset id=all");
       Detector_processReset(me, 0);
       rt_kprintf("All detectors reset\n");
       return;
   }
   
   id = (uint8_t)atoi(argv[2]);
   if(id < 1 || id > DETECTOR_DEF_NUM){
       rt_kprintf("Err:id invalid %d\n", DETECTOR_DEF_NUM);
       return;
   }
   
   if(argc < 4){
       rt_kprintf("Usage:det set <id> <0|1|2>\n");
       return;
   }
   level = atoi(argv[3]);
   
   uint8_t idx = (uint8_t)(id - 1);
   Detector_Data * const d = &me->detectors[idx];
   
   if (level == 0) {
       /* Reset */
       LOG_W("MSH det reset id=%u", (unsigned)id);
       Detector_processReset(me, id);
       rt_kprintf("[%d] reset\n", id);
       return;
   }
   
   /* 检查屏蔽状态 */
   if(d->isMasked){
       rt_kprintf("Err:[%d] is masked\n", id);
       return;
   }
   
   if(level == 1){
       if(d->alarmLevel >= ALARM_L1){
           rt_kprintf("[%d] L1 already\n", id);
           return;
       }
       d->alarmLevel = ALARM_L1;
       d->pendingL1 = 0U;
       QTimeEvt_disarm(&d->tmrL1);
       LOG_W("[%d] L1 FIRE (manual)!", (int)id);
       rt_kprintf("[%d] -> L1\n", id);
   } 
   else if(level == 2){
       if(d->alarmLevel >= ALARM_L2){
           rt_kprintf("[%d] L2 already\n", id);
           return;
       }
       d->alarmLevel = ALARM_L2;
       d->pendingL2 = 0U;
       QTimeEvt_disarm(&d->tmrL2);
       d->pendingL1 = 0U;
       QTimeEvt_disarm(&d->tmrL1);
       LOG_W("[%d] L2 FIRE (manual)!", (int)id);
       rt_kprintf("[%d] -> L2\n", id);
   }
   else {
       rt_kprintf("Err: level 0/1/2\n");
       return;
   }
   
   d->lastPublishedStatus = 0xFFFFFFFFU;
   Detector_publishStatusIfChanged(me, idx);
}

static void Detector_cmdHelp(void){
   rt_kprintf("\n");
   rt_kprintf("Detector Commands:\n");
   rt_kprintf("  det                        - show status\n");
   rt_kprintf("  det set <id|all> <0|1|2>   - 0=reset 1=L1 2=L2\n");
   rt_kprintf("  det help                   - this help\n");
   rt_kprintf("\n");
   rt_kprintf("Columns:\n");
   rt_kprintf("  ST:ON/OFF  MSK:Y/-  BUS:X/-  ALM:NORM/L1/L2\n");
   rt_kprintf("  P1/P2:+/-  L1/L2:-/PEND/FIRE\n");
   rt_kprintf("  FAULT: V=VOC S=SMOKE C=CO T=TEMP H=H2\n");
}

static void det(int argc, char **argv){
   if(argc < 2){
       Detector_cmdStatus();
       return;
   }
   
   const char *cmd = argv[1];
   
   if(rt_strcmp(cmd, "set") == 0){
       Detector_cmdSet(argc, argv);
   }
   else if(rt_strcmp(cmd, "help") == 0 || rt_strcmp(cmd, "?") == 0){
       Detector_cmdHelp();
   }
   else {
       rt_kprintf("Unknown: %s (det help)\n", cmd);
   }
}
MSH_CMD_EXPORT(det, Detector debug <help>);

#endif /* FINSH_USING_MSH && DETECTOR_USING_MSH */
