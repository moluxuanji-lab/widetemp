/*
 * Copyright (c) 2025 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author        Version     Notes
 * 2026-01-12     moluxuanji    1.0.0       first version
 */

#include <rtdevice.h>
#include <board.h>
#include "qpc.h"
#include "led.h"
#include "status.h"
#include "config.h"
#include "signals.h"
#include "events.h"
#include "modbus_uptime_protocol.h"

Q_DEFINE_THIS_FILE

#define DBG_TAG     "status"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>

typedef struct {
    QActive super;
    uint32_t detector_fault;
    uint32_t detector_masked_bits;
    uint32_t detector_online_bits;
    uint32_t detector_bus_open_bits;
    uint8_t fire_fault[FIRE_CH_NUM];
    
    /* 状态 */
    uint8_t bms_offline     : 1;    /* BMS 离线 */
    uint8_t bms_checksumErr : 1;    /* BMS 校验错误 */
    uint8_t bms_masked      : 1;    /* BMS 被屏蔽 */
    uint8_t alarm_l1        : 1;    /* 一级火警锁存位（人工复位前保持） */
    uint8_t alarm_l2        : 1;    /* 二级火警锁存位（人工复位前保持） */
    uint8_t reserved        : 3;
    uint8_t valve_on_bits;          /* 各通道阀门状态位 */
    uint8_t sys_fault;
} Status;

static Status Status_inst;
QActive * const AO_Status = &Status_inst.super;

/*==========================================================================*/
/* 状态声明 */
/*==========================================================================*/
static QState Status_initial(Status *me, QEvt const * const e);
static QState Status_active(Status *me, QEvt const * const e);

/*==========================================================================*/
/* 私有函数声明 */
/*==========================================================================*/
static void Status_led_ctr(uint8_t chx, uint16_t onT, uint16_t offT);
static void Status_sys_reset(Status *me);
static void status_update_modbus_snapshot(Status const *me);

/* 单字原子的 Modbus 运行状态/故障快照（供维护口 Modbus 服务读取） */
static volatile uint32_t modbus_diagnostic_state;

uint32_t status_modbus_diagnostic_state(void) {
    return modbus_diagnostic_state;
}

/*==========================================================================*/
/* 构造函数 */
/*==========================================================================*/
void Status_ctor(void) {
    Status *me = &Status_inst;
    QActive_ctor(&me->super, Q_STATE_CAST(&Status_initial));
}

void Status_start(QPrioSpec const prioSpec,
    QEvt const * * const qSto,
    uint_fast16_t const qLen,
    void * const stkSto,
    uint_fast16_t const stkSize,
    void const * const name)
{
    Status *me = &Status_inst;
    QACTIVE_START(&me->super, prioSpec,
                  qSto, qLen,
                  stkSto, stkSize,
                  (void *)0);
    
    rt_thread_t thread = (rt_thread_t)&me->super.thread;
    if (thread != RT_NULL) {
        rt_strncpy(thread->parent.name, name, RT_NAME_MAX);
    }
}

/*==========================================================================*/
/* 初始状态 */
/*==========================================================================*/
static QState Status_initial(Status *me, QEvt const * const e) {
    RT_UNUSED(e);
    
    me->detector_fault          = 0;
    me->detector_masked_bits    = 0;
    me->detector_online_bits    = 0;
    me->detector_bus_open_bits  = 0;
    rt_memset(me->fire_fault, 0, sizeof(me->fire_fault));
    me->bms_offline             = 1;
    me->bms_checksumErr         = 0;
    me->bms_masked              = 0;
    me->alarm_l1                = 0;
    me->alarm_l2                = 0;
    me->valve_on_bits           = 0;
    me->sys_fault               = 0;
    
    Status_led_ctr(POWER_LED, 1000, 0);
    Status_led_ctr(RUN_LED, 500, 500);
    Status_led_ctr(NET_LED, 1000, 0);
    Status_led_ctr(ETH_LED, 1000, 0);
    
    QActive_subscribe(&me->super, DETECTOR_STATUS_SIG);
    QActive_subscribe(&me->super, BMS_STATUS_SIG);
    QActive_subscribe(&me->super, FIRE_LEVEL1_SIG);
    QActive_subscribe(&me->super, FIRE_LEVEL2_SIG);
    QActive_subscribe(&me->super, FIRE_VALVE_ON_SIG);
    QActive_subscribe(&me->super, FIRE_VALVE_OFF_SIG);
    QActive_subscribe(&me->super, FIRE_STATUS_SIG);
    QActive_subscribe(&me->super, FB_STATE_SIG);
    QActive_subscribe(&me->super, BTN_CODE_SIG);
    
    status_update_modbus_snapshot(me);
    return Q_TRAN(&Status_active);
}

/* 探测器故障 */
static uint8_t detector_is_fault(DetectorStatusEvt const *evt) {
    if(evt->masked) return RT_FALSE;
    if(!evt->online) return RT_TRUE;
    if(evt->busBroken) return RT_TRUE;
    if(evt->fault != 0U) return RT_TRUE;
    return RT_FALSE;
}

/* 单条探测器状态到达时更新 bitmask */
static void status_update_detector(Status *me, DetectorStatusEvt const *evt) {
    uint32_t bit;

    if (evt->id < 1U || evt->id > DETECTOR_DEF_NUM) return;

    bit = (1UL << ((uint32_t)evt->id - 1UL));

    if (evt->masked) me->detector_masked_bits |= bit;
    else me->detector_masked_bits &= ~bit;

    if (detector_is_fault(evt)) me->detector_fault |= bit;
    else me->detector_fault &= ~bit;
    
    if (evt->online) me->detector_online_bits |= bit;
    else me->detector_online_bits &= ~bit;
    
    if (evt->busBroken) me->detector_bus_open_bits |= bit;
    else me->detector_bus_open_bits &= ~bit;
}

/* 检查是否有任一通道灭火故障 */
static uint8_t status_has_fire_fault(Status const *me) {
    for (uint8_t ch = 0; ch < FIRE_CH_NUM; ch++) {
        if (me->fire_fault[ch] != 0) return 1U;
    }
    return 0U;
}

/* 评估系统总故障：0无/1有 */
static uint8_t status_eval_sys_fault(Status const *me) {
    uint32_t det_eff = me->detector_fault & ~me->detector_masked_bits;
    
    /* BMS 故障 */
    uint8_t bms_fault = me->bms_offline;
    uint8_t bms_eff = me->bms_masked ? 0U : bms_fault;
    
    /* 灭火故障 */
    uint8_t fire_eff = status_has_fire_fault(me);

    return (det_eff || fire_eff || bms_eff) ? 1U : 0U;
}

static void status_update_modbus_snapshot(Status const *me) {
    uint8_t all_fire_fault = 0;
    for (uint8_t ch = 0; ch < FIRE_CH_NUM; ch++) {
        all_fire_fault |= me->fire_fault[ch];
    }

    const uint16_t valve_on = (me->valve_on_bits != 0U) ? 1U : 0U;
    const uint16_t bus_open = (me->detector_bus_open_bits != 0U) ? 1U : 0U;
    const uint16_t fault_pressure =
        (all_fire_fault & (FAULT_UNCMD_PRS_FB | FAULT_PRS_SENSOR)) ? 1U : 0U;
    const uint16_t act_err =
        (all_fire_fault & (FAULT_CMD_NO_ACT | FAULT_ACT_SENSOR | FAULT_PRS_SENSOR)) ? 1U : 0U;
    const uint16_t fault_fb =
        (all_fire_fault & (FAULT_UNCMD_ACT_FB | FAULT_ACT_SENSOR)) ? 1U : 0U;

    /* 0x0040 状态位：bit15=有效，bit0=一级报警，bit1=二级报警，bit2=阀门开启。
     * 按国内及欧洲轨交防火规范，alarm_l1/alarm_l2 锁存至人工手动复位。 */
    const uint16_t status = MODBUS_CCU_SNAPSHOT_VALID |
                            ((uint16_t)me->alarm_l1 << 0) |
                            ((uint16_t)me->alarm_l2 << 1) |
                            (valve_on << 2);
    /* 0x0041 故障位：bit15=有效，bit0..4=总线开路/BMS超时/压力/动作/反馈故障；
     * bit5..8 原为 6A/CCU 故障位，已移除 6A 通信，恒为 0。 */
    const uint16_t faults = MODBUS_CCU_SNAPSHOT_VALID |
                            (bus_open << 0) |
                            ((uint16_t)me->bms_offline << 1) |
                            (fault_pressure << 2) |
                            (act_err << 3) |
                            (fault_fb << 4);
    modbus_diagnostic_state = ((uint32_t)status << 16) | faults;
}

/* 统一重算 + 去重发布 */
static void status_recalc(Status *me) {
    uint8_t now = status_eval_sys_fault(me);

    if (now == me->sys_fault) return;
    
    if (now) {
        Status_led_ctr(ERR_LED, 1000, 0);
        LOG_W("System fault");
    } else {
        Status_led_ctr(ERR_LED, 0, 1000);
        LOG_I("System fault cleared");
    }
    
    me->sys_fault = now;

    SysFaultEvt *evt = Q_NEW(SysFaultEvt, SYS_FAULT_SIG);
    if (evt) {
        evt->fault_code = now;
        QACTIVE_PUBLISH(&evt->super, &me->super);
    }
}

/*==========================================================================*/
/* 活动状态 */
/*==========================================================================*/
static QState Status_active(Status *me, QEvt const * const e) {
    switch(e->sig) {
        case BTN_CODE_SIG:{
            BtnEvt const *evt = Q_EVT_CAST(BtnEvt);
            if(evt->code != BUTTON_LONG){
                return Q_HANDLED();
            }
            if(AO_Led != RT_NULL && AO_Led->prio != 0){
                QEvt *evt = Q_NEW(QEvt, LED_CLOSE_SIG);
                if(evt != RT_NULL){
                    QACTIVE_POST(AO_Led, evt, AO_Status);
                }
            }
            LOG_W("System reset by button");
            rt_thread_mdelay(100);
            rt_hw_cpu_reset();
            return Q_HANDLED();
        }
        
        case DETECTOR_STATUS_SIG: {
            DetectorStatusEvt const *evt = Q_EVT_CAST(DetectorStatusEvt);
            status_update_detector(me, evt);
            if(me->detector_online_bits != 0){
                Status_led_ctr(CONDETECT_LED, 500, 500);
            } else {
                Status_led_ctr(CONDETECT_LED, 0, 1000);
            }
            status_recalc(me);
            status_update_modbus_snapshot(me);
            return Q_HANDLED();
        }
        
        case BMS_STATUS_SIG: {
            BmsStatusEvt const *evt = Q_EVT_CAST(BmsStatusEvt);
            
            if(evt->online) Status_led_ctr(CONBMS_LED, 500, 500);
            else Status_led_ctr(CONBMS_LED, 0, 1000);
            
            me->bms_offline = !evt->online;
            me->bms_checksumErr = evt->checksumErr;
            me->bms_masked = evt->masked;
            status_recalc(me);
            status_update_modbus_snapshot(me);
            return Q_HANDLED();
        }

        /* 按国内及欧洲轨交防火规范，火警状态与面板火警灯必须锁存至人工手动复位，
         * 不订阅 FIRE_CLEAR_SIG，不允许因现场探测信号回落自动消除火警。 */
        case FIRE_LEVEL1_SIG:
            me->alarm_l1 = 1;
            Status_led_ctr(FIRE_LED, 1000, 0);
            status_update_modbus_snapshot(me);
            return Q_HANDLED();
        
        case FIRE_LEVEL2_SIG:
            me->alarm_l2 = 1;
            Status_led_ctr(FIRE_LED, 1000, 0);
            status_update_modbus_snapshot(me);
            return Q_HANDLED();
        
        case FIRE_VALVE_ON_SIG: {
            FireValveEvt const *evt = Q_EVT_CAST(FireValveEvt);
            uint8_t old_bits = me->valve_on_bits;
            me->valve_on_bits |= (1U << evt->ch);
    
            Status_led_ctr(ACT_LED, 1000, 0);
    
            if (old_bits == 0 && me->valve_on_bits != 0) {
                QEvt *sysEvt = Q_NEW(QEvt, SYS_VALVE_ON_SIG);
                if (sysEvt) QACTIVE_PUBLISH(sysEvt, &me->super);
            }
            status_update_modbus_snapshot(me);
            return Q_HANDLED();
        }
        
        case FIRE_VALVE_OFF_SIG: {
            FireValveEvt const *evt = Q_EVT_CAST(FireValveEvt);
            me->valve_on_bits &= ~(1U << evt->ch);
            
            if (me->valve_on_bits == 0) {
                Status_led_ctr(ACT_LED, 0, 1000);
                QEvt *sysEvt = Q_NEW(QEvt, SYS_VALVE_OFF_SIG);
                if (sysEvt) QACTIVE_PUBLISH(sysEvt, &me->super);
            }
            status_update_modbus_snapshot(me);
            return Q_HANDLED();
        }
        
        case FIRE_STATUS_SIG: {
            FireStatusEvt const *evt = Q_EVT_CAST(FireStatusEvt);
            for (uint8_t ch = 0; ch < FIRE_CH_NUM; ch++) {
                me->fire_fault[ch] = evt->cylFault[ch];
            }
            status_recalc(me);
            status_update_modbus_snapshot(me);
            return Q_HANDLED();
        }
        
        case FB_STATE_SIG: {
            FeedbackEvt const *evt = Q_EVT_CAST(FeedbackEvt);
            if(evt->cylLowPrs[FIRE_CH1] || evt->cylLowPrs[FIRE_CH2]) Status_led_ctr(MAINTAIN_LED, 1000, 0);
            else Status_led_ctr(MAINTAIN_LED, 0, 1000);
            return Q_HANDLED();
        }
        
        case STATUS_RESET_REQ_SIG:
            Status_sys_reset(me);
            return Q_HANDLED();
        
        default: 
            return Q_SUPER(&QHsm_top);
    }
}

static void Status_led_ctr(uint8_t chx, uint16_t onT, uint16_t offT) {
    if (AO_Led == RT_NULL || AO_Led->prio == 0) {
        LOG_E("AO_Led not ready");
        return;
    }
    
    LedCtrlEvt *evt = Q_NEW(LedCtrlEvt, LED_CTRL_SIG);
    if (evt != RT_NULL) {
        evt->chx = chx;
        evt->onTime_ms = onT;
        evt->offTime_ms = offT;
        QACTIVE_POST(AO_Led, &evt->super, AO_Status);
    }
}

static void Status_sys_reset(Status *me) {
    LOG_I("System reset");
    me->alarm_l1 = 0;
    me->alarm_l2 = 0;
    QEvt *evt = Q_NEW(QEvt, SYS_RESET_SIG);
    if (evt) QACTIVE_PUBLISH(evt, &me->super);
    Status_led_ctr(FIRE_LED, 0, 1000);
    status_update_modbus_snapshot(me);
}

/*==========================================================================*/
/* MSH 调试命令 */
/*==========================================================================*/
#define STATUS_USING_MSH
#if defined(FINSH_USING_MSH) && defined(STATUS_USING_MSH)

static void status(int argc, char **argv){
    Status *me = &Status_inst;
    
    if (argc >= 2 && rt_strcmp(argv[1], "reset") == 0) {
        if (AO_Status == RT_NULL || AO_Status->prio == 0) {
            LOG_E("AO_Status not ready");
            return;
        }
        QEvt *evt = Q_NEW(QEvt, STATUS_RESET_REQ_SIG);
        if (evt != RT_NULL) {
            QACTIVE_POST(AO_Status, evt, (void *)0);
        }
        return;
    }

    rt_kprintf("\n[System]\n");
    rt_kprintf("  Fault State   : %s\n", me->sys_fault ? "FAULT" : "OK");
   
    if (me->sys_fault) {
        uint32_t det_eff = me->detector_fault & ~me->detector_masked_bits;
        uint8_t bms_eff = me->bms_masked ? 0U : me->bms_offline;
        uint8_t fire_eff = status_has_fire_fault(me);
        
        rt_kprintf("  Fault Source  : ");
        if (det_eff) rt_kprintf("DETECTOR ");
        if (bms_eff) rt_kprintf("BMS ");
        if (fire_eff) rt_kprintf("FIRE ");
        rt_kprintf("\n");
    }
    
    rt_kprintf("\nUsage: status [reset]\n");
}
MSH_CMD_EXPORT(status, system status [reset]);

#endif /* FINSH_USING_MSH && STATUS_USING_MSH */
