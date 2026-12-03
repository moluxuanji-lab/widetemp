/*
* Copyright (c) 2026 Winner Lince Co., Ltd.
*
* Change Logs:
* Date           Author       	Version		Notes
* 2026-02-06     moluxuanji   	1.0.0		first version
*/

#include <rtdevice.h>
#include <board.h>
#include "qpc.h"
#include "fire.h"
#include "paras.h"
#include "config.h"
#include "signals.h"
#include "events.h"
#include "mid_eth.h"

Q_DEFINE_THIS_FILE

#define DBG_TAG     "fire"
#define DBG_LVL     DBG_LOG
#include <rtdbg.h>

/*===========================================================================*/
/*                              支援通信接口（弱定义）                        */
/*===========================================================================*/
/* 支援消息类型 */
#define FIRE_MSG_REQ_SUPPORT   0x01   /* 请求支援 */
#define FIRE_MSG_ACK_SUPPORT   0x02   /* 确认支援 */
#define FIRE_MSG_NAK_SUPPORT   0x03   /* 拒绝支援 */
#define FIRE_MSG_SUPPORT_DONE  0x04   /* 支援完成 */

/* 内部发送封装 */
static void fire_sendReqSupport(void) {
    LOG_I("TX: Request support");
    mid_udp_write(1, 1);
}

static void fire_sendAck(void) {
    LOG_D("TX: Acknowledge support");
}

static void fire_sendNak(void) {
    LOG_D("TX: Reject support");
}

static void fire_sendSupportDone(void) {
    LOG_D("TX: Support done");
}

/*===========================================================================*/
/*                              时序参数                                      */
/*===========================================================================*/
#define FIRE_FB_CHECK_PERIOD_MS         1000    /* 反馈检测周期 1s */
#define FIRE_VALVE_SPRAY_TIME_S         30      /* 气瓶喷放时长 30s */
#define FIRE_CMD_FB_TIMEOUT_S           10      /* 10s检测判定时间 */
#define FIRE_UNCMD_ACT_TIMEOUT_S        1       /* 无命令动作反馈故障判定 1s */
#define FIRE_UNCMD_PRS_TIMEOUT_S        3       /* 无命令低压信号故障判定 3s */
#define FIRE_RECHECK_NORMAL_MS          180000  /* 正常复检时间 3min */
#define FIRE_RECHECK_IMMEDIATE_MS       100     /* 立即复检 (短延时) */
#define FIRE_RSP_VALVE_DELAY_MS         1000    /* 响应支援阀门延迟 1s */
#define FIRE_RSP_TIMEOUT_MS             40000   /* 响应支援总超时 40s */
#define FIRE_SUPPORT_WAIT_TIMEOUT_MS    15000   /* 等待支援响应超时 15s */
#define FIRE_SUPPORT_EXEC_TIMEOUT_MS    40000   /* 支援执行超时 40s */

/*===========================================================================*/
/*                              气瓶优先级定义                                */
/*===========================================================================*/
typedef enum {
    CYL_PRIORITY_NORMAL = 0,        /* 第1优先: 正常气瓶 */
    CYL_PRIORITY_ACTION_FAULT,      /* 第2优先: 动作故障气瓶 */
    CYL_PRIORITY_UNAVAILABLE        /* 不可用: 压力故障或已空 */
} CylPriority;

/*===========================================================================*/
/*                              气瓶状态定义                                  */
/*===========================================================================*/
typedef enum {
    CYL_STATE_NORMAL = 0,           /* 正常 (第1优先) */
    CYL_STATE_ACTION_FAULT,         /* 动作故障 (第2优先, 仍可用) */
    CYL_STATE_PRS_FAULT,            /* 压力故障 (不可用) */
    CYL_STATE_EMPTY                 /* 已空 (不可用) */
} CylState;

/*===========================================================================*/
/*                              复检时机类型                                  */
/*===========================================================================*/
typedef enum {
    RECHECK_NORMAL = 0,             /* 等待3分钟 */
    RECHECK_IMMEDIATE               /* 立即复检 */
} RecheckType;

/*===========================================================================*/
/*                              响应支援阶段                                  */
/*===========================================================================*/
typedef enum {
    RSP_PHASE_VALVE = 0,            /* 开阀阶段 */
    RSP_PHASE_CYL                   /* 开气瓶阶段 */
} RspPhase;

/*===========================================================================*/
/*                              2级单气瓶支援状态                             */
/*===========================================================================*/
typedef enum {
    L2_SUPPORT_NONE = 0,            /* 无支援请求 */
    L2_SUPPORT_WAITING,             /* 等待支援结果 */
    L2_SUPPORT_SUCCESS,             /* 支援成功 */
    L2_SUPPORT_FAILED               /* 支援失败/超时 */
} L2SupportState;

/*===========================================================================*/
/*                              硬件定义                                      */
/*===========================================================================*/
typedef struct {
    rt_base_t pin;
    rt_uint8_t active;
} ValveHw;

static const ValveHw valve_hw[FIRE_CH_NUM] = {
    [FIRE_CH1] = {GET_PIN(E, 5), PIN_HIGH},
    [FIRE_CH2] = {GET_PIN(E, 6), PIN_HIGH},
};

/*===========================================================================*/
/*                              通道数据结构                                  */
/*===========================================================================*/
typedef struct {
    /* 定时器计数 (4 bytes) */
    uint8_t sprayTimer;             /* 喷放倒计时 30s */
    uint8_t cmdFbTimer;             /* 有命令故障检测计时 10s */
    uint8_t uncmdActTimer;          /* 无命令动作反馈计时 */
    uint8_t uncmdPrsTimer;          /* 无命令低压信号计时 */
    
    /* 状态与故障 (2 bytes) */
    uint8_t state;                  /* CylState: NORMAL/ACTION_FAULT/PRS_FAULT/EMPTY */
    uint8_t fault;                  /* FaultType 位组合 */
    
    /* 布尔标志位域 (1 byte) */
    uint8_t valveCmd             : 1;  /* 阀门命令 (1=开启中) */
    uint8_t valveFb              : 1;  /* 动作反馈 */
    uint8_t cylLowPrs            : 1;  /* 低压反馈 */
    uint8_t fb10sChecked         : 1;  /* 10s检测已完成 */
    uint8_t fb10sLowPrsOk        : 1;  /* 10s检测时出现低压 */
    uint8_t fb10sFbOk            : 1;  /* 10s检测时反馈正常 */
    uint8_t hadFaultBeforeAction : 1;  /* 动作前有故障标记 */
    uint8_t reserved             : 1;  /* 保留位 */
} FireChannel;

/*===========================================================================*/
/*                              Fire AO 结构体                                */
/*===========================================================================*/
typedef struct {
    QActive super;
   
    /* QP定时器 */
    QTimeEvt fbCheckTimer;          /* 1s周期定时器 */
    QTimeEvt recheckTimeEvt;        /* 复检定时器 */
    QTimeEvt phaseTimeEvt;          /* 阶段定时器 */
    QTimeEvt supportTimeEvt;        /* 支援超时定时器 */
   
    /* 通道数据 */
    FireChannel ch[FIRE_CH_NUM];
    
    /* 火警等级 */
    AlarmLevel alarmLevel;                      /* 综合等级 (取所有源最高) */
    AlarmLevel bmsLevel;                        /* BMS等级 */
    AlarmLevel detectorLevel[DETECTOR_DEF_NUM]; /* 每个探测器的等级 */
    
   /* 复检类型 */
   RecheckType recheckType;
   
   /* 2级单气瓶支援状态 */
   L2SupportState l2SupportState;
   
   /* 响应支援阶段 */
   RspPhase rspPhase;
   
} Fire;

static Fire Fire_inst;
QActive * const AO_Fire = &Fire_inst.super;

/*===========================================================================*/
/*                              状态声明                                      */
/*===========================================================================*/
static QState Fire_initial(Fire * const me, QEvt const * const e);
static QState Fire_top(Fire * const me, QEvt const * const e);
static QState Fire_idle(Fire * const me, QEvt const * const e);
static QState Fire_extinguish(Fire * const me, QEvt const * const e);

/* 1级灭火状态 */
static QState Fire_l1(Fire * const me, QEvt const * const e);
static QState Fire_l1_act(Fire * const me, QEvt const * const e);
static QState Fire_l1_recheck(Fire * const me, QEvt const * const e);
static QState Fire_l1_reqSup(Fire * const me, QEvt const * const e);

/* 2级灭火状态 */
static QState Fire_l2(Fire * const me, QEvt const * const e);
static QState Fire_l2_waitSup(Fire * const me, QEvt const * const e);
static QState Fire_l2_act(Fire * const me, QEvt const * const e);
static QState Fire_l2_recheck(Fire * const me, QEvt const * const e);
static QState Fire_l2_reqSup(Fire * const me, QEvt const * const e);

/* 响应支援状态 */
static QState Fire_rspSup(Fire * const me, QEvt const * const e);

/*===========================================================================*/
/*                              辅助函数声明                                  */
/*===========================================================================*/
/* 硬件操作 */
static void hw_valves_init(void);
static inline void hw_valve_set(uint8_t ch, uint8_t on);
static inline uint8_t hw_valve_get(uint8_t ch);

/* 反馈处理 */
static void Fire_processFbState(Fire *me, FeedbackEvt const *e);

/* 火警等级评估 */
static AlarmLevel fire_updateAlarmLevel(Fire * const me, uint8_t detId, AlarmLevel level);

/* 气瓶优先级与选择 */
static inline CylPriority fire_getCylPriority(FireChannel const *ch);
static inline uint8_t fire_isCylAvailable(FireChannel const *ch);
static int8_t fire_selectOneCyl(Fire * const me);
static uint8_t fire_selectTwoCyl(Fire * const me, uint8_t *idx0, uint8_t *idx1);
static uint8_t fire_countAvailableCyl(Fire * const me);
static uint8_t fire_countActiveCyl(Fire * const me);

/* 目标状态选择函数 */
static QStateHandler fire_selectL1Target(Fire * const me);
static QStateHandler fire_selectL2Target(Fire * const me);
static QStateHandler fire_selectL2ActTarget(Fire * const me);

/* 气瓶操作 */
static void fire_openCylinder(Fire * const me, uint8_t idx);
static void fire_closeCylinder(Fire * const me, uint8_t idx);
static void fire_closeAllCylinders(Fire * const me);
static inline void fire_markCylEmpty(Fire * const me, uint8_t idx);

/* 故障检测 */
static void fire_checkCmdFault(Fire * const me, uint8_t idx);
static void fire_checkUncmdFault(Fire * const me, uint8_t idx);

/* 复检与定时器 */
static RecheckType fire_evaluateRecheckType(Fire * const me);
static void fire_startRecheck(Fire * const me, RecheckType type);
static void fire_stopAllTimers(Fire * const me);

/* 通道清除 */
static void fire_softResetChannels(Fire * const me);
static void fire_hardResetChannels(Fire * const me);
static void fire_resetForNewAction(Fire * const me);

/* 灭火逻辑 */
static void fire_startSingleAction(Fire * const me, const char *mode);
static void fire_startDualAction(Fire * const me);
static void fire_handleSprayTimeout(Fire * const me, uint8_t idx);
static void fire_handle10sCheckResult(Fire * const me, uint8_t idx);

/* 状态发布 */
static void Fire_PublishStatus(Fire * const me);
static void Fire_PublishNormal(void);
static void Fire_PublishLevel1(void);
static void Fire_PublishLevel2(void);
static void Fire_PublishReqSupport(void);
static void Fire_PublishExtSupport(void);
/*===========================================================================*/
/*                              接收接口                                     */
/*===========================================================================*/
/**
 * @brief 收到支援消息时调用（由以太网通信模块调用）
 * @param msgType 消息类型 FIRE_MSG_xxx
 */
void Fire_OnSupportMsgReceived(uint8_t msgType) {
    QEvt *evt = NULL;
    if (AO_Fire == RT_NULL || AO_Fire->prio == 0) {
        LOG_E("AO_Fire not ready");
        return;
    }
    switch (msgType) {
        case FIRE_MSG_REQ_SUPPORT:
            LOG_I("RX: Req support");
            evt = Q_NEW(QEvt, ASSIST_REQ_SIG);
            break;
        
        case FIRE_MSG_ACK_SUPPORT:
            LOG_I("RX: Acknowledge support");
            evt = Q_NEW(QEvt, ASSIST_ACK_SIG);
            break;
        
        case FIRE_MSG_NAK_SUPPORT:
            LOG_I("RX: Reject support");
            evt = Q_NEW(QEvt, ASSIST_NAK_SIG);
            break;
        
        case FIRE_MSG_SUPPORT_DONE:
            LOG_I("RX: Support done");
            evt = Q_NEW(QEvt, ASSIST_DONE_SIG);
            break;
        
        default:
            LOG_W("RX: Unknown msgType=%d", msgType);
            return;
    }
    
    if (evt) {
        QACTIVE_POST(AO_Fire, evt, (void*)0);
    }
}

void rx_ind(const uint8_t *buf, rt_ssize_t len) {
    if (len != 17 || !buf) {
        LOG_E("RX: Req support len:%d",len);
        return;
    }
    
    uint8_t sum = (uint8_t)(0x64 + buf[5] + buf[6] + buf[7]);
    if (sum != buf[16]) {
        LOG_E("RX: Req support sum:%d!=%d", buf[16], sum);
        return;
    }
    if (buf[7])
        Fire_OnSupportMsgReceived(FIRE_MSG_REQ_SUPPORT);
}

/*===========================================================================*/
/*                              构造与启动                                    */
/*===========================================================================*/
void Fire_ctor(void) {
   Fire *me = &Fire_inst;
   QActive_ctor(&me->super, Q_STATE_CAST(&Fire_initial));
   
   QTimeEvt_ctorX(&me->fbCheckTimer, &me->super, FIRE_FB_CHECK_SIG, 0U);
   QTimeEvt_ctorX(&me->recheckTimeEvt, &me->super, FIRE_TEMP_RECHECK_SIG, 0U);
   QTimeEvt_ctorX(&me->phaseTimeEvt, &me->super, FIRE_PHASE_TIMEOUT_SIG, 0U);
   QTimeEvt_ctorX(&me->supportTimeEvt, &me->super, FIRE_SUPPORT_TIMEOUT_SIG, 0U);
}

void Fire_start(QPrioSpec const prioSpec,
   QEvt const * * const qSto,
   uint_fast16_t const qLen,
   void * const stkSto,
   uint_fast16_t const stkSize,
   void const * const name)
{
   Fire *me = &Fire_inst;
   QACTIVE_START(&me->super, prioSpec, qSto, qLen, stkSto, stkSize, (void *)0);

   rt_thread_t thread = (rt_thread_t)&me->super.thread;
   if (thread) rt_strncpy(thread->parent.name, name, RT_NAME_MAX);
}

/*===========================================================================*/
/*                              目标状态选择函数                              */
/*===========================================================================*/

/**
* @brief 选择 L1 的目标状态
* @return L1_act (有气瓶) 或 L1_reqSup (无气瓶)
*/
static QStateHandler fire_selectL1Target(Fire * const me) {
   if (fire_countAvailableCyl(me) > 0) {
       return Q_STATE_CAST(&Fire_l1_act);
   }
   LOG_I("L1: No available cylinder, go to reqSup");
   return Q_STATE_CAST(&Fire_l1_reqSup);
}

/**
* @brief 选择 L2 的目标状态
* @return L2_act (双气瓶) / L2_waitSup (单气瓶) / L2_reqSup (无气瓶)
*/
static QStateHandler fire_selectL2Target(Fire * const me) {
   uint8_t activeCount = fire_countActiveCyl(me);
   uint8_t availCount = fire_countAvailableCyl(me);
   
   /* 有气瓶正在喷放（从 L1 升级） */
   if (activeCount > 0) {
       LOG_I("L2: %d cyl active, go to act", activeCount);
       return Q_STATE_CAST(&Fire_l2_act);
   }
   
   /* 双气瓶可用 */
   if (availCount >= 2) {
       LOG_I("L2: Dual cylinder mode");
       return Q_STATE_CAST(&Fire_l2_act);
   }
   
   /* 单气瓶：先请求支援 改为先使用本地单气瓶再请求*/
   if (availCount == 1) {
//       LOG_I("L2: Single cylinder, request support first");
//       me->l2SupportState = L2_SUPPORT_WAITING;
//       return Q_STATE_CAST(&Fire_l2_waitSup);
       LOG_I("L2: Single cylinder, use local first");
       return Q_STATE_CAST(&Fire_l2_act);
   }
   
   /* 无气瓶 */
   LOG_I("L2: No available cylinder, request support");
   return Q_STATE_CAST(&Fire_l2_reqSup);
}

/**
* @brief 选择 L2 act 或 reqSup（用于支援失败后的降级）
* @return L2_act (有气瓶) 或 L2_reqSup (无气瓶)
*/
static QStateHandler fire_selectL2ActTarget(Fire * const me) {
   if (fire_countAvailableCyl(me) > 0) {
       return Q_STATE_CAST(&Fire_l2_act);
   }
   LOG_I("L2: No available cylinder after support failed");
   return Q_STATE_CAST(&Fire_l2_reqSup);
}

/*===========================================================================*/
/*                              状态机实现                                    */
/*===========================================================================*/

/**
* @brief 初始状态
*/
static QState Fire_initial(Fire *me, QEvt const * const e) {
    RT_UNUSED(e);
    
    hw_valves_init();
    
    me->alarmLevel       = ALARM_NORM;
    me->bmsLevel         = ALARM_NORM;
    rt_memset(me->detectorLevel, ALARM_NORM, sizeof(me->detectorLevel));
    
    me->recheckType      = RECHECK_NORMAL;
    me->l2SupportState   = L2_SUPPORT_NONE;
    me->rspPhase         = RSP_PHASE_VALVE;
    
    rt_memset(me->ch, 0, sizeof(me->ch));
   
    QActive_subscribe(&me->super, FB_STATE_SIG);
    QActive_subscribe(&me->super, DETECTOR_STATUS_SIG);
    QActive_subscribe(&me->super, BMS_STATUS_SIG);
    QActive_subscribe(&me->super, CCU_CMD_SIG);
    QActive_subscribe(&me->super, SYS_RESET_SIG);
    
    mid_udp_set_rx_indicate(rx_ind);
    
    LOG_D("initialized");
    return Q_TRAN(&Fire_idle);
}

/**
* @brief 顶层状态 - 处理全局事件
*/
static QState Fire_top(Fire * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            /* 启动1s周期定时器 */
            QTimeEvt_armX(&me->fbCheckTimer, 
                          FIRE_FB_CHECK_PERIOD_MS, 
                          FIRE_FB_CHECK_PERIOD_MS);
            return Q_HANDLED();
       
        case Q_EXIT_SIG:
            QTimeEvt_disarm(&me->fbCheckTimer);
            return Q_HANDLED();
       
        case SYS_RESET_SIG:
            LOG_I("Warm reset");
            fire_closeAllCylinders(me);
            fire_stopAllTimers(me);
            fire_hardResetChannels(me);
            Fire_PublishNormal();
            return Q_TRAN(&Fire_idle);
       
        case FB_STATE_SIG:
            Fire_processFbState(me, Q_EVT_CAST(FeedbackEvt));
            return Q_HANDLED();
       
        default:
            return Q_SUPER(&QHsm_top);
    }
}

/**
* @brief 待机状态
*/
static QState Fire_idle(Fire * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            LOG_D("Enter idle");
            me->l2SupportState   = L2_SUPPORT_NONE;
            fire_softResetChannels(me);
            Fire_PublishStatus(me);
            return Q_HANDLED();
       
        case Q_EXIT_SIG:
            return Q_HANDLED();
       
        case FIRE_FB_CHECK_SIG: {
            /* 待机时只做无命令故障检测 */
            FireChannel *ch = me->ch;
            for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
                if (!ch->valveCmd && ch->state != CYL_STATE_EMPTY) {
                    fire_checkUncmdFault(me, i);
                }
            }
            return Q_HANDLED();
        }
       
        case DETECTOR_STATUS_SIG: {
            DetectorStatusEvt const *det = Q_EVT_CAST(DetectorStatusEvt);
            AlarmLevel level = fire_updateAlarmLevel(me, det->id, (AlarmLevel)det->alarmLevel);
            if (level == ALARM_L2) return Q_TRAN(fire_selectL2Target(me));
            if (level == ALARM_L1) return Q_TRAN(fire_selectL1Target(me));
            return Q_HANDLED();
        }

        case BMS_STATUS_SIG: {
            AlarmLevel level = fire_updateAlarmLevel(me, 0, (AlarmLevel)Q_EVT_CAST(BmsStatusEvt)->alarmLevel);
            if (level == ALARM_L2) return Q_TRAN(fire_selectL2Target(me));
            if (level == ALARM_L1) return Q_TRAN(fire_selectL1Target(me));
            return Q_HANDLED();
        }

       
        case ASSIST_REQ_SIG: {
            /* 检查本地是否有可用气瓶 */
            uint8_t availCount = fire_countAvailableCyl(me);
            if (availCount == 0) {
                LOG_W("No available cylinder, reject support request");
                fire_sendNak();
                return Q_HANDLED();
            }
            LOG_I("Received assist request, %d cyl available", availCount);
            return Q_TRAN(&Fire_rspSup);
        }
       
        case CCU_CMD_SIG: {
            CcuCmdEvt const *cmd = Q_EVT_CAST(CcuCmdEvt);
            if (cmd->fire) {
                LOG_I("Remote L2 command");
                me->alarmLevel = ALARM_L2;
                return Q_TRAN(fire_selectL2Target(me));
            }
            return Q_HANDLED();
        }

        
        default:
            return Q_SUPER(&Fire_top);
    }
}

/**
* @brief 灭火超状态 - 公共处理
*/
static QState Fire_extinguish(Fire * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            return Q_HANDLED();
       
        case Q_EXIT_SIG:
            fire_closeAllCylinders(me);
            fire_stopAllTimers(me);
            return Q_HANDLED();
        
        /* 自己在灭火时，拒绝支援请求 */
        case ASSIST_REQ_SIG:
            LOG_W("Busy in extinguish, reject support request");
            fire_sendNak();
            return Q_HANDLED();
       
        default:
            return Q_SUPER(&Fire_top);
    }
}

/*===========================================================================*/
/*                              1级灭火状态                                   */
/*===========================================================================*/

/**
* @brief 1级灭火超状态
*/
static QState Fire_l1(Fire * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            LOG_D("Enter L1");
            me->alarmLevel = ALARM_L1;
            Fire_PublishLevel1();
            return Q_HANDLED();
       
        case Q_EXIT_SIG:
            return Q_HANDLED();
       
        /* 1级全程检测: 升级到2级 */
        case DETECTOR_STATUS_SIG: {
            DetectorStatusEvt const *det = Q_EVT_CAST(DetectorStatusEvt);
            if (fire_updateAlarmLevel(me, det->id, (AlarmLevel)det->alarmLevel) == ALARM_L2) {
                LOG_I("L1 -> L2 upgrade (detector %d)", det->id);
                return Q_TRAN(fire_selectL2Target(me));
            }
            return Q_HANDLED();
        }

        case BMS_STATUS_SIG: {
            if (fire_updateAlarmLevel(me, 0, (AlarmLevel)Q_EVT_CAST(BmsStatusEvt)->alarmLevel) == ALARM_L2) {
                LOG_I("L1 -> L2 upgrade (bms)");
                return Q_TRAN(fire_selectL2Target(me));
            }
            return Q_HANDLED();
        }

        case CCU_CMD_SIG: {
            CcuCmdEvt const *cmd = Q_EVT_CAST(CcuCmdEvt);
            if (cmd->fire) {
                LOG_I("Remote L2 command");
                me->alarmLevel = ALARM_L2;
                return Q_TRAN(fire_selectL2Target(me));
            }
            return Q_HANDLED();
        }
       
        default:
            return Q_SUPER(&Fire_extinguish);
    }
}

/**
* @brief 1级灭火动作状态 (单气瓶模式)
* @note 进入此状态时已保证有可用气瓶
*/
static QState Fire_l1_act(Fire * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            LOG_D("Enter L1_act");
            fire_startSingleAction(me, "L1");
            Fire_PublishStatus(me);
            return Q_HANDLED();
        
        case Q_EXIT_SIG:
            return Q_HANDLED();
        
        case FIRE_FB_CHECK_SIG: {
            uint8_t activeCount = 0;
            FireChannel *ch = me->ch;
            
            for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
                if (!ch->valveCmd) {
                    /* 未开启气瓶的无命令故障检测 */
                    if (ch->state != CYL_STATE_EMPTY) {
                        fire_checkUncmdFault(me, i);
                    }
                    continue;
                }
                
                /* 开启中的气瓶 */
                activeCount++;
                
                /* 有命令故障检测 (10s判定) */
                fire_checkCmdFault(me, i);
                
                /* 10s检测完成后处理（只执行一次） */
                if (ch->fb10sChecked && ch->cmdFbTimer == FIRE_CMD_FB_TIMEOUT_S) {
                    fire_handle10sCheckResult(me, i);
                    ch->cmdFbTimer++;  /* 防止重复处理 */
                }
                
                /* 独立30s喷放倒计时 */
                if (ch->sprayTimer > 0 && --ch->sprayTimer == 0) {
                    fire_handleSprayTimeout(me, i);
                    activeCount--;
                }
            }
            
            /* 检查是否所有活动气瓶都已完成 */
            if (activeCount == 0) {
                if (me->recheckType != RECHECK_IMMEDIATE) {
                    me->recheckType = fire_evaluateRecheckType(me);
                }
                return Q_TRAN(&Fire_l1_recheck);
            }
            
            Fire_PublishStatus(me);
            return Q_HANDLED();
        }
        
        default:
            return Q_SUPER(&Fire_l1);
    }
}

/**
* @brief 处理1级模式10s检测结果 - 异常时尝试切换气瓶
*/
static void fire_handle10sCheckResult(Fire * const me, uint8_t idx) {
    FireChannel *ch = &me->ch[idx];
   
    /* 检查是否异常 */
    uint8_t abnormal = !ch->fb10sLowPrsOk | !ch->fb10sFbOk;
   
    if (!abnormal) return;
   
    if (!ch->fb10sLowPrsOk) {
        LOG_W("L1 CH%d: 10s no low pressure", idx);
    }
    if (!ch->fb10sFbOk) {
        LOG_W("L1 CH%d: 10s feedback abnormal", idx);
    }
   
    /* 尝试切换到另一个可用气瓶 */
    uint8_t other = idx ^ 1;  /* 0->1, 1->0 */
    FireChannel *otherCh = &me->ch[other];
   
    if (fire_isCylAvailable(otherCh) && !otherCh->valveCmd) {
        LOG_I("L1: CH%d abnormal, switch to CH%d", idx, other);
       
        /* 记录另一气瓶动作前是否有故障 */
        otherCh->hadFaultBeforeAction = (otherCh->state == CYL_STATE_ACTION_FAULT);
       
        /* 不关闭当前气瓶，让它继续喷放，同时开启另一个 */
        fire_openCylinder(me, other);
    } else {
        LOG_W("L1: CH%d abnormal, no backup available", idx);
    }
   
    /* 标记需要立即复检 */
    me->recheckType = RECHECK_IMMEDIATE;
}

/**
* @brief 1级灭火复检状态
*/
static QState Fire_l1_recheck(Fire * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            LOG_I("Enter L1_recheck, type=%s", 
                  me->recheckType == RECHECK_IMMEDIATE ? "immediate" : "3min");
           
            fire_closeAllCylinders(me);
            fire_startRecheck(me, me->recheckType);
            Fire_PublishStatus(me);
            return Q_HANDLED();
       
        case Q_EXIT_SIG:
            QTimeEvt_disarm(&me->recheckTimeEvt);
            return Q_HANDLED();
       
        case FIRE_TEMP_RECHECK_SIG:
            LOG_I("L1 recheck trigger, alarmLevel=%d", me->alarmLevel);
           
            if (me->alarmLevel >= ALARM_L1) {
                /* 仍有火警 */
                fire_resetForNewAction(me);
                return Q_TRAN(fire_selectL1Target(me));
            }
            LOG_I("L1: Alarm cleared, success");
            return Q_TRAN(&Fire_idle);
       
        default:
            return Q_SUPER(&Fire_l1);
    }
}

/**
* @brief 1级灭火请求支援状态
* @note 进入此状态时本地气瓶已全部耗尽
*/
static QState Fire_l1_reqSup(Fire * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            LOG_I("Enter L1_reqSup");
            fire_closeAllCylinders(me);

            /* 发送支援请求 */
            fire_sendReqSupport();
           
            Fire_PublishReqSupport();
            Fire_PublishStatus(me);
            return Q_HANDLED();
       
        case Q_EXIT_SIG:
            Fire_PublishExtSupport();
            return Q_HANDLED();
       
        /* 收到支援完成，本地无资源，直接回idle */
        case ASSIST_DONE_SIG:
            LOG_I("L1_reqSup: Support done, return to idle");
            return Q_TRAN(&Fire_idle);
       
        default:
            return Q_SUPER(&Fire_l1);
    }
}

/*===========================================================================*/
/*                              2级灭火状态                                   */
/*===========================================================================*/

/**
* @brief 2级灭火超状态
*/
static QState Fire_l2(Fire * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            LOG_I("Enter L2");
            me->alarmLevel = ALARM_L2;
            Fire_PublishLevel2();
            return Q_HANDLED();
       
        case Q_EXIT_SIG:
            return Q_HANDLED();
       
        /* 2级是最高级别，只更新数值不触发转换 */
        case DETECTOR_STATUS_SIG: {
            DetectorStatusEvt const *det = Q_EVT_CAST(DetectorStatusEvt);
            fire_updateAlarmLevel(me, det->id, (AlarmLevel)det->alarmLevel);
            return Q_HANDLED();
        }

        case BMS_STATUS_SIG:
            fire_updateAlarmLevel(me, 0, (AlarmLevel)Q_EVT_CAST(BmsStatusEvt)->alarmLevel);
            return Q_HANDLED();

        default:
            return Q_SUPER(&Fire_extinguish);
   }
}

/**
* @brief 2级灭火等待支援状态 (单气瓶情况)
* @note 流程: 发送请求 -> 等待ACK(15s) -> 等待DONE(40s) -> 复检
*/
static QState Fire_l2_waitSup(Fire * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            LOG_I("Enter L2_waitSup");
            me->l2SupportState = L2_SUPPORT_WAITING;

            /* 启动支援响应超时 */
            QTimeEvt_armX(&me->supportTimeEvt, FIRE_SUPPORT_WAIT_TIMEOUT_MS, 0U);
           
            /* 发送支援请求 */
            fire_sendReqSupport();
           
            Fire_PublishReqSupport();
            Fire_PublishStatus(me);
            return Q_HANDLED();
       
        case Q_EXIT_SIG:
            QTimeEvt_disarm(&me->supportTimeEvt);
            return Q_HANDLED();
       
        case ASSIST_ACK_SIG:
            /* 支援方响应，切换到执行超时 */
            LOG_I("L2_waitSup: Support acknowledged, waiting for done (%ds timeout)", 
                    FIRE_SUPPORT_EXEC_TIMEOUT_MS / 1000);
            me->l2SupportState = L2_SUPPORT_SUCCESS;
            QTimeEvt_disarm(&me->supportTimeEvt);
            QTimeEvt_armX(&me->supportTimeEvt, FIRE_SUPPORT_EXEC_TIMEOUT_MS, 0U);
            Fire_PublishStatus(me);
            return Q_HANDLED();
       
        case ASSIST_DONE_SIG:
            /* 支援完成，进入复检 */
            LOG_I("L2_waitSup: Support done, go to recheck");
            me->recheckType = RECHECK_NORMAL;
            return Q_TRAN(&Fire_l2_recheck);
       
        case FIRE_SUPPORT_TIMEOUT_SIG:
            if (me->l2SupportState == L2_SUPPORT_WAITING) {
                LOG_W("L2_waitSup: No ACK (%ds), fallback to single cylinder", 
                        FIRE_SUPPORT_WAIT_TIMEOUT_MS / 1000);
            } else {
                LOG_W("L2_waitSup: Execution timeout (%ds), fallback to single cylinder", 
                        FIRE_SUPPORT_EXEC_TIMEOUT_MS / 1000);
            }
            me->l2SupportState = L2_SUPPORT_FAILED;
            return Q_TRAN(fire_selectL2ActTarget(me));
       
        case ASSIST_NAK_SIG:
            LOG_W("L2_waitSup: Support rejected, fallback to single cylinder");
            me->l2SupportState = L2_SUPPORT_FAILED;
            return Q_TRAN(fire_selectL2ActTarget(me));
       
        default:
            return Q_SUPER(&Fire_l2);
    }
}

/**
* @brief 2级灭火动作状态
* @note 进入此状态时已保证有可用气瓶（或有正在喷放的气瓶）
*/
static QState Fire_l2_act(Fire * const me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG: {
            LOG_I("Enter L2_act");
            
            uint8_t activeCount = fire_countActiveCyl(me);
            uint8_t availCount = fire_countAvailableCyl(me);
            
            LOG_D("L2_act: active=%d, avail=%d", activeCount, availCount);
            
            if (activeCount > 0) {
                /* 从 L1 升级或重入，已有气瓶在喷放 */
                LOG_I("L2: %d cyl already active", activeCount);
                
                if (activeCount == 1 && availCount >= 1) {
                    /* 尝试开启第二个气瓶形成双气瓶模式 */
                    int8_t cylIdx = fire_selectOneCyl(me);
                    if (cylIdx >= 0) {
                        LOG_I("L2: Open additional CH%d", cylIdx);
                        fire_openCylinder(me, (uint8_t)cylIdx);
                    }
                }
            } else if (availCount >= 2) {
                /* 正常双气瓶模式 */
                fire_startDualAction(me);
            } else if (availCount == 1) {
                /* 单气瓶模式 (支援失败后的降级) */
                fire_startSingleAction(me, "L2 degraded");
            }
            
            Fire_PublishStatus(me);
            return Q_HANDLED();
        }
        
        case Q_EXIT_SIG:
            return Q_HANDLED();
        
        case FIRE_FB_CHECK_SIG: {
            uint8_t activeCount = 0;
            FireChannel *ch = me->ch;
            
            for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
                if (!ch->valveCmd) {
                    /* 未开启气瓶的无命令故障检测 */
                    if (ch->state != CYL_STATE_EMPTY) {
                        fire_checkUncmdFault(me, i);
                    }
                    continue;
                }
                
                /* 开启中的气瓶 */
                activeCount++;
                
                /* 有命令故障检测 (10s判定) */
                fire_checkCmdFault(me, i);
                
                /* 10s检测完成时处理（只执行一次） */
                if (ch->fb10sChecked && ch->cmdFbTimer == FIRE_CMD_FB_TIMEOUT_S) {
                    ch->cmdFbTimer++;  /* 防止重复处理 */
                    
                    /* L2模式: 10s无低压只记录，不关闭，继续喷放 */
                    if (!ch->fb10sLowPrsOk) {
                        LOG_W("L2: CH%d no low prs after 10s, continue spray anyway", i);
                        me->recheckType = RECHECK_IMMEDIATE;
                    }
                }
                
                /* 独立30s喷放倒计时 */
                if (ch->sprayTimer > 0 && --ch->sprayTimer == 0) {
                    fire_handleSprayTimeout(me, i);
                    activeCount--;
                }
            }
            
            /* 检查是否所有活动气瓶都已完成 */
            if (activeCount == 0) {
                if (me->recheckType != RECHECK_IMMEDIATE) {
                    me->recheckType = fire_evaluateRecheckType(me);
                }
                return Q_TRAN(&Fire_l2_recheck);
            }
            
            Fire_PublishStatus(me);
            return Q_HANDLED();
        }
        
        default:
            return Q_SUPER(&Fire_l2);
    }
}

/**
* @brief 2级灭火复检状态
*/
static QState Fire_l2_recheck(Fire * const me, QEvt const * const e) {
   switch (e->sig) {
       case Q_ENTRY_SIG:
           LOG_I("Enter L2_recheck, type=%s", 
                 me->recheckType == RECHECK_IMMEDIATE ? "immediate" : "3min");
           
           fire_closeAllCylinders(me);
           fire_startRecheck(me, me->recheckType);
           Fire_PublishStatus(me);
           return Q_HANDLED();
       
       case Q_EXIT_SIG:
           QTimeEvt_disarm(&me->recheckTimeEvt);
           return Q_HANDLED();
       
       case FIRE_TEMP_RECHECK_SIG:
           LOG_I("L2 recheck trigger, alarmLevel=%d", me->alarmLevel);
           
           if (me->alarmLevel >= ALARM_L1) {
               /* 仍有火警 */
               fire_resetForNewAction(me);
               return Q_TRAN(fire_selectL2Target(me));
           }
           LOG_I("L2: Alarm cleared, success");
           return Q_TRAN(&Fire_idle);
       
       default:
           return Q_SUPER(&Fire_l2);
   }
}

/**
* @brief 2级灭火请求支援状态
* @note 进入此状态时本地气瓶已全部耗尽
*/
static QState Fire_l2_reqSup(Fire * const me, QEvt const * const e) {
   switch (e->sig) {
       case Q_ENTRY_SIG:
           LOG_I("Enter L2_reqSup");
           fire_closeAllCylinders(me);

           /* 发送支援请求 */
           fire_sendReqSupport();
           
           Fire_PublishReqSupport();
           Fire_PublishStatus(me);
           return Q_HANDLED();
       
        case Q_EXIT_SIG:
            return Q_HANDLED();
       
       /* 收到支援完成，本地无资源，直接回idle */
       case ASSIST_DONE_SIG:
           LOG_I("L2_reqSup: Support done, return to idle");
           return Q_TRAN(&Fire_idle);
       
       default:
           return Q_SUPER(&Fire_l2);
   }
}

/**
* @brief 响应支援状态
*/
static QState Fire_rspSup(Fire * const me, QEvt const * const e) {
   switch (e->sig) {
       case Q_ENTRY_SIG:
           LOG_I("Enter rspSup");
           me->rspPhase = RSP_PHASE_VALVE;
           
           /* 发送支援确认 */
           fire_sendAck();
           
           /* 启动1s阶段延时 */
           QTimeEvt_armX(&me->phaseTimeEvt, FIRE_RSP_VALVE_DELAY_MS, 0U);
           
           Fire_PublishStatus(me);
           return Q_HANDLED();
       
       case Q_EXIT_SIG:
            LOG_I("Exit rspSup");
            fire_closeAllCylinders(me);
            QTimeEvt_disarm(&me->phaseTimeEvt);
            QTimeEvt_disarm(&me->supportTimeEvt);
            return Q_HANDLED();
       
        /* 响应支援中也拒绝新的支援请求 */
        case ASSIST_REQ_SIG:
           LOG_W("Already responding support, reject new request");
           fire_sendNak();
           return Q_HANDLED();
       
       case FIRE_PHASE_TIMEOUT_SIG: {
           LOG_I("RspSup: Phase timeout, open cylinders");
           me->rspPhase = RSP_PHASE_CYL;
           
           /* 开所有可用气瓶 */
           FireChannel *ch = me->ch;
           for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
               if (fire_isCylAvailable(ch)) {
                   fire_openCylinder(me, i);
               }
           }
           
           /* 启动总超时 */
           QTimeEvt_armX(&me->supportTimeEvt, FIRE_RSP_TIMEOUT_MS, 0U);
           
           Fire_PublishStatus(me);
           return Q_HANDLED();
       }
       
       case FIRE_FB_CHECK_SIG: {
           /* 阀门阶段只发布状态 */
           if (me->rspPhase != RSP_PHASE_CYL) {
               Fire_PublishStatus(me);
               return Q_HANDLED();
           }
           
           uint8_t activeCount = 0;
           FireChannel *ch = me->ch;
           
           for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
               if (!ch->valveCmd) continue;
               
               /* 开启中的气瓶 */
               activeCount++;
               
               /* 有命令故障检测 */
               fire_checkCmdFault(me, i);
               
               /* 独立30s喷放倒计时 */
               if (ch->sprayTimer > 0 && --ch->sprayTimer == 0) {
                   LOG_I("RspSup CH%d: 30s timeout, close", i);
                   fire_closeCylinder(me, i);
                   fire_markCylEmpty(me, i);
                   activeCount--;
               }
           }
           
           /* 所有气瓶完成 */
           if (activeCount == 0) {
               LOG_I("RspSup: All cylinders done");
               fire_sendSupportDone();
               return Q_TRAN(&Fire_idle);
           }
           
           Fire_PublishStatus(me);
           return Q_HANDLED();
       }
       
       case FIRE_SUPPORT_TIMEOUT_SIG:
           LOG_I("RspSup: Total timeout (%ds), complete", FIRE_RSP_TIMEOUT_MS / 1000);
           fire_sendSupportDone();
           return Q_TRAN(&Fire_idle);
       
       /* 响应支援期间：更新报警等级，但不触发转换 */
       case DETECTOR_STATUS_SIG: {
           DetectorStatusEvt const *det = Q_EVT_CAST(DetectorStatusEvt);
           AlarmLevel level = fire_updateAlarmLevel(me, det->id, (AlarmLevel)det->alarmLevel);
           if (level >= ALARM_L1) {
               LOG_W("RspSup: Local alarm %d (det %d)", level, det->id);
           }
           return Q_HANDLED();
       }
       
       case BMS_STATUS_SIG: {
           AlarmLevel level = fire_updateAlarmLevel(me, 0, (AlarmLevel)Q_EVT_CAST(BmsStatusEvt)->alarmLevel);
           if (level >= ALARM_L1) {
               LOG_W("RspSup: Local alarm %d (BMS)", level);
           }
           return Q_HANDLED();
       }
       
       default:
           return Q_SUPER(&Fire_extinguish);
   }
}

/*===========================================================================*/
/*                              辅助函数实现                                  */
/*===========================================================================*/
/**
* @brief 硬件初始化
*/
static void hw_valves_init(void) {
    const ValveHw *hw = valve_hw;
    for (uint8_t i = 0; i < FIRE_CH_NUM; i++, hw++) {
        rt_pin_mode(hw->pin, PIN_MODE_OUTPUT);
        rt_pin_write(hw->pin, !hw->active);
    }
}

/**
* @brief 设置阀门状态
*/
static inline void hw_valve_set(uint8_t ch, uint8_t on) {
   const ValveHw *hw = &valve_hw[ch];
   rt_pin_write(hw->pin, on ? hw->active : !hw->active);
}

/**
* @brief 获取阀门状态
*/
static inline uint8_t hw_valve_get(uint8_t ch) {
   const ValveHw *hw = &valve_hw[ch];
   return rt_pin_read(hw->pin) == hw->active;
}

/**
* @brief 处理反馈状态更新
*/
static void Fire_processFbState(Fire *me, FeedbackEvt const *e) {
   FireChannel *ch = me->ch;
   for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
       ch->valveFb = e->valveFb[i];
       ch->cylLowPrs = e->cylLowPrs[i];
   }
}

/**
 * @brief 更新报警等级（统一入口）
 * @param detId 探测器ID 1~8，如果为0表示更新BMS
 * @param level 报警等级
 * @return 综合后的最高等级
 */
static AlarmLevel fire_updateAlarmLevel(Fire * const me, uint8_t detId, AlarmLevel level) {
    AlarmLevel oldCombined = me->alarmLevel;
    
    if (detId == 0) {
        /* 更新 BMS */
        me->bmsLevel = level;
    } else if (detId <= DETECTOR_DEF_NUM) {
        /* 更新探测器 */
        me->detectorLevel[detId - 1] = level;
    } else {
        LOG_W("Invalid detector id: %d (valid: 1-%d)", detId, DETECTOR_DEF_NUM);
        return me->alarmLevel;
    }
    
    /* 一次遍历：取探测器最高等级，同时与BMS比较 */
    AlarmLevel maxLevel = me->bmsLevel;
    for (uint8_t i = 0; i < DETECTOR_DEF_NUM; i++) {
        if (me->detectorLevel[i] > maxLevel) {
            maxLevel = me->detectorLevel[i];
        }
    }
    me->alarmLevel = maxLevel;
    
    /* 仅在等级变化时打印 */
    if (oldCombined != me->alarmLevel) {
        LOG_I("Alarm: %d->%d (src=%s%d)", 
              oldCombined, me->alarmLevel, 
              detId ? "Det" : "BMS", detId ? detId : 0);
        /* 从火警降到正常时发布 */
        if (oldCombined >= ALARM_L1 && me->alarmLevel == ALARM_NORM) {
            Fire_PublishNormal();
        }
    }
    
    return me->alarmLevel;
}

/**
* @brief 获取气瓶优先级
*/
static inline CylPriority fire_getCylPriority(FireChannel const *ch) {
   if (ch->state >= CYL_STATE_PRS_FAULT) {
       return CYL_PRIORITY_UNAVAILABLE;
   }
   if (ch->state == CYL_STATE_ACTION_FAULT) {
       return CYL_PRIORITY_ACTION_FAULT;
   }
   return CYL_PRIORITY_NORMAL;
}

/**
* @brief 判断气瓶是否可用
*/
static inline uint8_t fire_isCylAvailable(FireChannel const *ch) {
   return ch->state < CYL_STATE_PRS_FAULT;
}

/**
* @brief 选择一个可用气瓶 (按优先级, 排除已开启的)
*/
static int8_t fire_selectOneCyl(Fire * const me) {
   int8_t faultCyl = -1;
   
   FireChannel *ch = me->ch;
   for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
       if (ch->valveCmd) continue;  /* 跳过已开启的 */
       
       CylPriority prio = fire_getCylPriority(ch);
       
       if (prio == CYL_PRIORITY_NORMAL) {
           return (int8_t)i;
       }
       if (prio == CYL_PRIORITY_ACTION_FAULT && faultCyl < 0) {
           faultCyl = (int8_t)i;
       }
   }
   
   return faultCyl;
}

/**
* @brief 选择两个可用气瓶 (按优先级)
*/
static uint8_t fire_selectTwoCyl(Fire * const me, uint8_t *idx0, uint8_t *idx1) {
   uint8_t count = 0;
   uint8_t selected[2];
   
   FireChannel *ch = me->ch;
   /* 第一轮: 选择正常气瓶 */
   for (uint8_t i = 0; i < FIRE_CH_NUM && count < 2; i++, ch++) {
       if (!ch->valveCmd && fire_getCylPriority(ch) == CYL_PRIORITY_NORMAL) {
           selected[count++] = i;
       }
   }
   
   /* 第二轮: 选择动作故障气瓶 */
   ch = me->ch;
   for (uint8_t i = 0; i < FIRE_CH_NUM && count < 2; i++, ch++) {
       if (!ch->valveCmd && fire_getCylPriority(ch) == CYL_PRIORITY_ACTION_FAULT) {
           selected[count++] = i;
       }
   }
   
   if (count > 0) *idx0 = selected[0];
   if (count > 1) *idx1 = selected[1];
   
   return count;
}

/**
* @brief 统计可用气瓶数量 (未开启且可用)
*/
static uint8_t fire_countAvailableCyl(Fire * const me) {
   uint8_t count = 0;
   FireChannel *ch = me->ch;
   for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
       count += (!ch->valveCmd && fire_isCylAvailable(ch));
   }
   return count;
}

/**
* @brief 统计正在喷放的气瓶数量
*/
static uint8_t fire_countActiveCyl(Fire * const me) {
   uint8_t count = 0;
   FireChannel *ch = me->ch;
   for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
       count += ch->valveCmd;
   }
   return count;
}

/**
* @brief 开启气瓶
*/
static void fire_openCylinder(Fire * const me, uint8_t idx) {
    FireChannel *ch = &me->ch[idx];
   
    if (!fire_isCylAvailable(ch)) return;
   
    ch->hadFaultBeforeAction = (ch->state == CYL_STATE_ACTION_FAULT);
   
    hw_valve_set(idx, 1);
    ch->valveCmd = 1;
    ch->sprayTimer = FIRE_VALVE_SPRAY_TIME_S;
    ch->cmdFbTimer = 0;
    ch->fb10sChecked = 0;
    ch->fb10sLowPrsOk = 0;
    ch->fb10sFbOk = 0;
   
    /* 发布阀门打开信号 */
    FireValveEvt *evt = Q_NEW(FireValveEvt, FIRE_VALVE_ON_SIG);
    if (evt) {
        evt->ch = idx;
        QACTIVE_PUBLISH(&evt->super, &me->super);
    }
    
    LOG_I("Open cyl %d (hadFault=%d), timer=%ds", 
         idx, ch->hadFaultBeforeAction, ch->sprayTimer);
}

/**
* @brief 关闭气瓶
*/
static void fire_closeCylinder(Fire * const me, uint8_t idx) {
    FireChannel *ch = &me->ch[idx];
   
    hw_valve_set(idx, 0);
    ch->valveCmd = 0;
    ch->sprayTimer = 0;
    ch->cmdFbTimer = 0;
   
    FireValveEvt *evt = Q_NEW(FireValveEvt, FIRE_VALVE_OFF_SIG);
    if (evt) {
        evt->ch = idx;
        QACTIVE_PUBLISH(&evt->super, &me->super);
    }
    LOG_I("Close cyl %d", idx);
}

/**
* @brief 关闭所有气瓶
*/
static void fire_closeAllCylinders(Fire * const me) {
   FireChannel *ch = me->ch;
   for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
       if (ch->valveCmd) {
           fire_closeCylinder(me, i);
       }
   }
}

/**
* @brief 标记气瓶为已空
*/
static inline void fire_markCylEmpty(Fire * const me, uint8_t idx) {
   me->ch[idx].state = CYL_STATE_EMPTY;
   LOG_I("Cyl %d marked EMPTY", idx);
}

/**
* @brief 有命令故障检测 (10s判定)
*/
static void fire_checkCmdFault(Fire * const me, uint8_t idx) {
   FireChannel *ch = &me->ch[idx];
   
   if (!ch->valveCmd) return;
   
   uint8_t timer = ch->cmdFbTimer;
   
   if (timer < FIRE_CMD_FB_TIMEOUT_S) {
       ch->cmdFbTimer = ++timer;
       ch->fb10sLowPrsOk |= ch->cylLowPrs;
       ch->fb10sFbOk |= ch->valveFb;
       
       if (timer == FIRE_CMD_FB_TIMEOUT_S) {
           ch->fb10sChecked = 1;
           
           uint8_t fb = ch->fb10sFbOk;
           uint8_t prs = ch->fb10sLowPrsOk;
           
           LOG_I("CH%d: 10s check done (fb=%d, prs=%d)", idx, fb, prs);
           
           if (!fb && !prs) {
               ch->fault |= FAULT_CMD_NO_ACT;
               LOG_W("CH%d: CMD_NO_ACT fault", idx);
           } else if (!fb && prs) {
               ch->fault |= FAULT_ACT_SENSOR;
               LOG_W("CH%d: ACT_SENSOR fault", idx);
           } else if (fb && !prs) {
               ch->fault |= FAULT_PRS_SENSOR;
               LOG_W("CH%d: PRS_SENSOR fault", idx);
           }
       }
   }
}

/**
* @brief 无命令故障检测
*/
static void fire_checkUncmdFault(Fire * const me, uint8_t idx) {
   FireChannel *ch = &me->ch[idx];
   
   uint8_t oldFault = ch->fault;
   CylState oldState = ch->state;
   
   /* 动作反馈检测 */
   if (ch->valveFb) {
       if (ch->uncmdActTimer < FIRE_UNCMD_ACT_TIMEOUT_S) {
           ch->uncmdActTimer++;
           if (ch->uncmdActTimer >= FIRE_UNCMD_ACT_TIMEOUT_S) {
               ch->fault |= FAULT_UNCMD_ACT_FB;
           }
       }
   } else {
       ch->uncmdActTimer = 0;
       ch->fault &= ~FAULT_UNCMD_ACT_FB;
   }
   
   /* 低压信号检测 */
   if (ch->cylLowPrs) {
       if (ch->uncmdPrsTimer < FIRE_UNCMD_PRS_TIMEOUT_S) {
           ch->uncmdPrsTimer++;
           if (ch->uncmdPrsTimer >= FIRE_UNCMD_PRS_TIMEOUT_S) {
               ch->fault |= FAULT_UNCMD_PRS_FB;
           }
       }
   } else {
       ch->uncmdPrsTimer = 0;
       ch->fault &= ~FAULT_UNCMD_PRS_FB;
   }
   
   /* 状态更新 */
   if (ch->fault != oldFault) {
       if (ch->fault & FAULT_UNCMD_PRS_FB) {
           ch->state = CYL_STATE_PRS_FAULT;
       } else if (ch->fault & FAULT_UNCMD_ACT_FB) {
           ch->state = CYL_STATE_ACTION_FAULT;
       } else {
           ch->state = CYL_STATE_NORMAL;
       }
       
       uint8_t faultSet = ch->fault & ~oldFault;
       uint8_t faultClr = oldFault & ~ch->fault;
       
       if (faultSet & FAULT_UNCMD_ACT_FB) {
           LOG_W("CH%d:UNCMD_ACT_FB fault, state=ACTION_FAULT", idx);
       }
       if (faultSet & FAULT_UNCMD_PRS_FB) {
           LOG_W("CH%d:UNCMD_PRS_FB fault, state=PRS_FAULT", idx);
       }
       if (faultClr & FAULT_UNCMD_ACT_FB) {
           LOG_I("CH%d:Action fault cleared", idx);
       }
       if (faultClr & FAULT_UNCMD_PRS_FB) {
           LOG_I("CH%d:Pressure fault cleared", idx);
       }
       if (ch->state != oldState && ch->state == CYL_STATE_NORMAL) {
           LOG_I("CH%d:State restored to NORMAL", idx);
       }
       if (ch->state != oldState && ch->state == CYL_STATE_ACTION_FAULT && 
           oldState == CYL_STATE_PRS_FAULT) {
           LOG_I("CH%d:State restored to ACTION_FAULT", idx);
       }
        Fire_PublishStatus(me);
   }
}

/**
* @brief 评估复检时机
*/
static RecheckType fire_evaluateRecheckType(Fire * const me) {
   FireChannel *ch = me->ch;
   for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
       if (ch->state != CYL_STATE_EMPTY) continue;
       
       if (ch->hadFaultBeforeAction) {
           LOG_I("Recheck:CH%d had fault before action", i);
           return RECHECK_IMMEDIATE;
       }
       
       if (!ch->fb10sFbOk) {
           LOG_I("Recheck:CH%d feedback abnormal in 10s", i);
           return RECHECK_IMMEDIATE;
       }
       
       if (!ch->fb10sLowPrsOk) {
           LOG_I("Recheck:CH%d no low pressure in 10s", i);
           return RECHECK_IMMEDIATE;
       }
   }
   
   return RECHECK_NORMAL;
}

/**
* @brief 启动复检定时器
*/
static void fire_startRecheck(Fire * const me, RecheckType type) {
   uint32_t delay = (type == RECHECK_IMMEDIATE) ? 
                     FIRE_RECHECK_IMMEDIATE_MS : 
                     FIRE_RECHECK_NORMAL_MS;
   
   QTimeEvt_armX(&me->recheckTimeEvt, delay, 0U);
   
   LOG_I("Start recheck timer: %dms(%s)", delay, 
         type == RECHECK_IMMEDIATE ? "immediate" : "normal");
}

/**
* @brief 停止所有定时器
*/
static void fire_stopAllTimers(Fire * const me) {
   QTimeEvt_disarm(&me->recheckTimeEvt);
   QTimeEvt_disarm(&me->phaseTimeEvt);
   QTimeEvt_disarm(&me->supportTimeEvt);
}

/**
 * @brief 软重置 - 保留气瓶物理状态（用于正常流程结束）
 */
static void fire_softResetChannels(Fire * const me) {
    FireChannel *ch = me->ch;
    for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
        ch->valveCmd = 0;
        ch->sprayTimer = 0;
        ch->cmdFbTimer = 0;
        ch->fb10sChecked = 0;
        ch->fb10sLowPrsOk = 0;
        ch->fb10sFbOk = 0;
        ch->hadFaultBeforeAction = 0;
        ch->uncmdActTimer = 0;
        ch->uncmdPrsTimer = 0;
    }
}

/**
 * @brief 硬重置 - 全部清零（用于系统初始化或手动复位）
 */
static void fire_hardResetChannels(Fire * const me) {
    rt_memset(me->ch, 0, sizeof(me->ch));
}

/**
* @brief 重置通道数据用于新一轮动作
*/
static void fire_resetForNewAction(Fire * const me) {
   FireChannel *ch = me->ch;
   for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
       ch->valveCmd = 0;
       ch->sprayTimer = 0;
       ch->cmdFbTimer = 0;
       ch->fb10sChecked = 0;
       ch->fb10sLowPrsOk = 0;
       ch->fb10sFbOk = 0;
       ch->hadFaultBeforeAction = 0;
   }
   me->recheckType = RECHECK_NORMAL;
}

/**
* @brief 处理喷放30s超时
*/
static void fire_handleSprayTimeout(Fire * const me, uint8_t idx) {
   FireChannel *ch = &me->ch[idx];
   
   LOG_I("CH%d:30s spray done(fb10s=%d/%d)", 
         idx, ch->fb10sLowPrsOk, ch->fb10sFbOk);
   
   fire_closeCylinder(me, idx);
   
   if (!ch->fb10sLowPrsOk) {
       LOG_W("CH%d:No low prs after 30s", idx);
   }
   fire_markCylEmpty(me, idx);
}

/**
* @brief 启动单气瓶动作 (L1/L2降级模式通用)
*/
static void fire_startSingleAction(Fire * const me, const char *mode) {
   me->recheckType = RECHECK_NORMAL;
   
   int8_t cylIdx = fire_selectOneCyl(me);
   
   if (cylIdx >= 0) {
       LOG_I("%s:Select CH%d(single mode)", mode, cylIdx);
       fire_openCylinder(me, (uint8_t)cylIdx);
   } else {
       LOG_W("%s:No available cylinder", mode);
   }
}

/**
* @brief 启动双气瓶动作 (L2模式)
*/
static void fire_startDualAction(Fire * const me) {
   me->recheckType = RECHECK_NORMAL;
   
   uint8_t idx0 = 0, idx1 = 0;
   uint8_t count = fire_selectTwoCyl(me, &idx0, &idx1);
   
   if (count >= 2) {
       LOG_I("L2:Open CH%d and CH%d(dual mode)", idx0, idx1);
       fire_openCylinder(me, idx0);
       fire_openCylinder(me, idx1);
   } else if (count == 1) {
       LOG_I("L2:Only CH%d available(degraded single mode)", idx0);
       fire_openCylinder(me, idx0);
   } else {
       LOG_W("L2:No available cylinder");
   }
}

/*===========================================================================*/
/*                              状态发布函数                                  */
/*===========================================================================*/

static void Fire_PublishStatus(Fire * const me) {
    FireStatusEvt *evt = Q_NEW(FireStatusEvt, FIRE_STATUS_SIG);
    if (!evt) return;
   
    FireChannel *ch = me->ch;
    for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
        evt->cylState[i] = ch->state;
        evt->cylValveCmd[i] = ch->valveCmd;
        evt->cylFault[i] = ch->fault;
    }
   
    QACTIVE_PUBLISH(&evt->super, &me->super);
}

static void Fire_PublishNormal(void) {
    QEvt *evt = Q_NEW(QEvt, FIRE_CLEAR_SIG);
    if (evt) QACTIVE_PUBLISH(evt, AO_Fire);
}

static void Fire_PublishLevel1(void) {
    QEvt *evt = Q_NEW(QEvt, FIRE_LEVEL1_SIG);
    if (evt) QACTIVE_PUBLISH(evt, AO_Fire);
}

static void Fire_PublishLevel2(void) {
    QEvt *evt = Q_NEW(QEvt, FIRE_LEVEL2_SIG);
    if (evt) QACTIVE_PUBLISH(evt, AO_Fire);
}

static void Fire_PublishReqSupport(void) {
    QEvt *evt = Q_NEW(QEvt, FIRE_REQ_SUPPORT_SIG);
    if (evt) QACTIVE_PUBLISH(evt, AO_Fire);
}
static void Fire_PublishExtSupport(void) {
    QEvt *evt = Q_NEW(QEvt, FIRE_EXT_SUPPORT_SIG);
    if (evt) QACTIVE_PUBLISH(evt, AO_Fire);
}

/*===========================================================================*/
/*                              MSH 测试命令                                  */
/*===========================================================================*/
#define FIRE_USING_MSH
#if defined(FINSH_USING_MSH) && defined(FIRE_USING_MSH)

static const char * const alarm_str[] = {"NORM", "L1", "L2"};
static const char * const cyl_state_str[] = {"NORM", "ACT_FLT", "PRS_FLT", "EMPTY"};
static const char * const cyl_prio_str[] = {"1st(NORM)", "2nd(ACT)", "N/A"};

static const char* fire_alarmStr(AlarmLevel level) {
    return (level <= ALARM_L2) ? alarm_str[level] : "???";
}

static const char* fire_cylStateStr(CylState state) {
    return (state <= CYL_STATE_EMPTY) ? cyl_state_str[state] : "???";
}

static const char* fire_stateStr(QStateHandler state) {
    static const struct { QStateHandler fn; const char *name; } state_map[] = {
        {Q_STATE_CAST(&Fire_idle),       "idle"},
        {Q_STATE_CAST(&Fire_l1),         "l1"},
        {Q_STATE_CAST(&Fire_l1_act),     "l1_act"},
        {Q_STATE_CAST(&Fire_l1_recheck), "l1_recheck"},
        {Q_STATE_CAST(&Fire_l1_reqSup),  "l1_reqSup"},
        {Q_STATE_CAST(&Fire_l2),         "l2"},
        {Q_STATE_CAST(&Fire_l2_waitSup), "l2_waitSup"},
        {Q_STATE_CAST(&Fire_l2_act),     "l2_act"},
        {Q_STATE_CAST(&Fire_l2_recheck), "l2_recheck"},
        {Q_STATE_CAST(&Fire_l2_reqSup),  "l2_reqSup"},
        {Q_STATE_CAST(&Fire_rspSup),     "rspSup"},
        {Q_STATE_CAST(&Fire_extinguish), "extinguish"},
        {Q_STATE_CAST(&Fire_top),        "top"},
        {NULL, "unknown"}
    };
    
    for (uint8_t i = 0; state_map[i].fn != NULL; i++) {
        if (state_map[i].fn == state) return state_map[i].name;
    }
    return "unknown";
}

static const char* fire_cylPrioStr(CylPriority prio) {
    return (prio <= CYL_PRIORITY_UNAVAILABLE) ? cyl_prio_str[prio] : "???";
}

static void fire_show_status(void) {
    Fire *me = &Fire_inst;
    
    rt_kprintf("\n[Fire Status]\n");
    rt_kprintf("  State: %s  Alarm: %s  Recheck: %s\n", 
               fire_stateStr(me->super.super.state.fun),
               fire_alarmStr(me->alarmLevel),
               me->recheckType == RECHECK_IMMEDIATE ? "IMM" : "3min");
    
    rt_kprintf("\n[Channels]\n");
    rt_kprintf(" CH | State    | Prio     | Cmd | Spray | 10s\n");
    rt_kprintf("----+----------+----------+-----+-------+---------\n");
    
    FireChannel *ch = me->ch;
    for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
        rt_kprintf(" %d  | %-8s | %-8s |  %d  | %2ds   | %d/%d/%d/%d\n",
                   i,
                   fire_cylStateStr(ch->state),
                   fire_cylPrioStr(fire_getCylPriority(ch)),
                   ch->valveCmd,
                   ch->sprayTimer,
                   ch->fb10sChecked, ch->fb10sLowPrsOk, ch->fb10sFbOk, ch->hadFaultBeforeAction);
    }
    rt_kprintf("  (10s: chk/prs/fb/had)\n");
    
    rt_kprintf("\n[Faults]\n");
    ch = me->ch;
    for (uint8_t i = 0; i < FIRE_CH_NUM; i++, ch++) {
        rt_kprintf("  CH%d: 0x%02X", i, ch->fault);
        if (ch->fault != FAULT_NONE) {
            rt_kprintf(" [");
            if (ch->fault & FAULT_UNCMD_ACT_FB)  rt_kprintf("UNCMD_ACT ");
            if (ch->fault & FAULT_UNCMD_PRS_FB)  rt_kprintf("UNCMD_PRS ");
            if (ch->fault & FAULT_CMD_NO_ACT)    rt_kprintf("CMD_NO_ACT ");
            if (ch->fault & FAULT_ACT_SENSOR)    rt_kprintf("ACT_SENSOR ");
            if (ch->fault & FAULT_PRS_SENSOR)    rt_kprintf("PRS_SENSOR ");
            rt_kprintf("]");
        }
        rt_kprintf("\n");
    }
    
    rt_kprintf("\n[Valves]\n");
    rt_kprintf("  CH0: %s  CH1: %s\n",
               hw_valve_get(0) ? "ON" : "OFF",
               hw_valve_get(1) ? "ON" : "OFF");
}

static void fire_set_cyl_state(uint8_t ch, CylState state) {
    if (ch < FIRE_CH_NUM) {
        Fire_inst.ch[ch].state = state;
        rt_kprintf("SET: CH%d state=%s\n", ch, fire_cylStateStr(state));
    }
}

static void fire_set_feedback(uint8_t ch, uint8_t valveFb, uint8_t cylLowPrs) {
    if (ch < FIRE_CH_NUM) {
        Fire_inst.ch[ch].valveFb = valveFb;
        Fire_inst.ch[ch].cylLowPrs = cylLowPrs;
    }
}

static void fire_cmd_help(void) {
    rt_kprintf("\nFire Commands:\n");
    rt_kprintf("  fire              - Show status\n");
    rt_kprintf("  fire cyl <ch> <s> - Set cyl state (s: n/a/p/e)\n");
    rt_kprintf("  fire fb <ch> <f> <p> - Set feedback\n");
    rt_kprintf("  fire assist/ack/nak/done - Support simulation\n");
    rt_kprintf("  fire req          - Send request support\n");
}

static void fire(int argc, char **argv) {
    if (argc < 2) {
        fire_show_status();
        return;
    }
    
    const char *cmd = argv[1];
    
    if (rt_strcmp(cmd, "help") == 0 || rt_strcmp(cmd, "?") == 0) {
        fire_cmd_help();
        return;
    }
    
    if (rt_strcmp(cmd, "cyl") == 0) {
        if (argc < 4) {
            rt_kprintf("Usage: fire cyl <ch> <n|a|p|e>\n");
            return;
        }
        int ch = atoi(argv[2]);
        if (ch < 0 || ch >= FIRE_CH_NUM) {
            rt_kprintf("Invalid ch: %d (0-%d)\n", ch, FIRE_CH_NUM - 1);
            return;
        }
        char c = argv[3][0] | 0x20;
        CylState s;
        switch (c) {
            case 'n': s = CYL_STATE_NORMAL; break;
            case 'a': s = CYL_STATE_ACTION_FAULT; break;
            case 'p': s = CYL_STATE_PRS_FAULT; break;
            case 'e': s = CYL_STATE_EMPTY; break;
            default:
                rt_kprintf("Invalid state: %c (n/a/p/e)\n", argv[3][0]);
                return;
        }
        fire_set_cyl_state(ch, s);
        return;
    }
    
    if (rt_strcmp(cmd, "fb") == 0) {
        if (argc < 5) {
            rt_kprintf("Usage: fire fb <ch> <fb> <prs>\n");
            return;
        }
        int ch = atoi(argv[2]);
        if (ch < 0 || ch >= FIRE_CH_NUM) {
            rt_kprintf("Invalid ch: %d (0-%d)\n", ch, FIRE_CH_NUM - 1);
            return;
        }
        fire_set_feedback(ch, atoi(argv[3]), atoi(argv[4]));
        return;
    }
    
    if (rt_strcmp(cmd, "req") == 0) {
        fire_sendReqSupport();
        rt_kprintf("Send request support\n");
        return;
    }
    
    if (rt_strcmp(cmd, "assist") == 0) {
        QEvt *evt = Q_NEW(QEvt, ASSIST_REQ_SIG);
        if (evt) {
            QACTIVE_POST(AO_Fire, evt, (void*)0);
            rt_kprintf("ASSIST_REQ_SIG\n");
        }
        return;
    }
    
    if (rt_strcmp(cmd, "ack") == 0) {
        QEvt *evt = Q_NEW(QEvt, ASSIST_ACK_SIG);
        if (evt) {
            QACTIVE_POST(AO_Fire, evt, (void*)0);
            rt_kprintf("ASSIST_ACK_SIG\n");
        }
        return;
    }
    
    if (rt_strcmp(cmd, "nak") == 0) {
        QEvt *evt = Q_NEW(QEvt, ASSIST_NAK_SIG);
        if (evt) {
            QACTIVE_POST(AO_Fire, evt, (void*)0);
            rt_kprintf("ASSIST_NAK_SIG\n");
        }
        return;
    }
    
    if (rt_strcmp(cmd, "done") == 0) {
        QEvt *evt = Q_NEW(QEvt, ASSIST_DONE_SIG);
        if (evt) {
            QACTIVE_POST(AO_Fire, evt, (void*)0);
            rt_kprintf("ASSIST_DONE_SIG\n");
        }
        return;
    }
    
    rt_kprintf("Unknown: %s (fire help)\n", cmd);
}
MSH_CMD_EXPORT(fire, Fire module <help>);

#endif /* FINSH_USING_MSH && FIRE_USING_MSH */
