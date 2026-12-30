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
#include "status_logic.h"
#include "paras_internal.h"
#include "app.h"

typedef char StatusValidBitMatch[(STATUS_MODBUS_VALID_BIT == MODBUS_CCU_SNAPSHOT_VALID) ? 1 : -1];
typedef char StatusFireChMatch[(FIRE_CH_NUM == 2) ? 1 : -1];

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
    /* 有意设计：上电在收到首帧 BMS 报文前默认置为离线，会触发一次短暂的
     * 上电系统故障脉冲，用于失效安全提示；待收到首帧有效报文或被屏蔽后自动解除。 */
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

static void status_build_eval_input(Status const *me, StatusEvalInput *out) {
    out->detector_fault         = me->detector_fault;
    out->detector_masked_bits   = me->detector_masked_bits;
    out->detector_bus_open_bits = me->detector_bus_open_bits;
    out->fire_fault[0]          = me->fire_fault[0];
    out->fire_fault[1]          = me->fire_fault[1];
    out->fire_ch_count          = FIRE_CH_NUM;
    out->bms_offline            = me->bms_offline;
    out->bms_checksum_err       = me->bms_checksumErr;
    out->bms_masked             = me->bms_masked;
    out->alarm_l1               = me->alarm_l1;
    out->alarm_l2               = me->alarm_l2;
    out->valve_on_bits          = me->valve_on_bits;
}

/* 探测器故障 */
static uint8_t detector_is_fault(DetectorStatusEvt const *evt) {
    return status_logic_detector_is_fault(evt->masked, evt->online, evt->busBroken, evt->fault);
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
    return status_logic_has_fire_fault(me->fire_fault, FIRE_CH_NUM);
}

/* 评估系统总故障：0无/1有 */
static uint8_t status_eval_sys_fault(Status const *me) {
    StatusEvalInput in;
    status_build_eval_input(me, &in);
    return status_logic_eval_sys_fault(&in);
}

static void status_update_modbus_snapshot(Status const *me) {
    StatusEvalInput in;
    status_build_eval_input(me, &in);
    uint32_t new_diag = status_logic_pack_modbus_diag(&in);
    static uint32_t last_diag = 0U;
    if (new_diag != last_diag) {
        last_diag = new_diag;
        LOG_I("diag: st=0x%04X flt=0x%04X",
              (unsigned)(new_diag >> 16), (unsigned)(new_diag & 0xFFFFU));
    }
    modbus_diagnostic_state = new_diag;
}

/* 统一重算 + 去重发布 */
static void status_recalc(Status *me) {
    uint8_t now = status_eval_sys_fault(me);

    if (now == me->sys_fault) return;
    
    if (now) {
        Status_led_ctr(ERR_LED, 1000, 0);
        LOG_W("System fault (det=0x%X bus=0x%X bms=%u fire=%02X/%02X)",
              (unsigned)(me->detector_fault & ~me->detector_masked_bits),
              (unsigned)me->detector_bus_open_bits,
              (unsigned)(me->bms_masked ? 0U : me->bms_offline),
              (unsigned)me->fire_fault[0], (unsigned)me->fire_fault[1]);
    } else {
        Status_led_ctr(ERR_LED, 0, 1000);
        LOG_I("System fault cleared");
    }
    
    me->sys_fault = now;

    SysFaultEvt *evt = Q_NEW(SysFaultEvt, SYS_FAULT_SIG);
    evt->fault_code = now;
    QACTIVE_PUBLISH(&evt->super, &me->super);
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
            if (!paras_reserve_reboot()) {
                LOG_W("Button reset busy");
                return Q_HANDLED();
            }
            if(AO_Led != RT_NULL && AO_Led->prio != 0){
                QEvt *ledEvt = Q_NEW(QEvt, LED_CLOSE_SIG);
                QACTIVE_POST(AO_Led, ledEvt, AO_Status);
            }
            LOG_W("System reset by button");
            App_setRebootReason(APP_REBOOT_BTN);
            paras_start_reserved_reboot(100);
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
            if (!me->alarm_l1) {
                LOG_W("Alarm L1 latched");
            }
            me->alarm_l1 = 1;
            Status_led_ctr(FIRE_LED, 1000, 0);
            status_update_modbus_snapshot(me);
            return Q_HANDLED();
        
        case FIRE_LEVEL2_SIG:
            if (!me->alarm_l2) {
                LOG_W("Alarm L2 latched");
            }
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
                LOG_I("Sys valve ON (CH%u bits=0x%X)", (unsigned)evt->ch + 1U, (unsigned)me->valve_on_bits);
                QEvt *sysEvt = Q_NEW(QEvt, SYS_VALVE_ON_SIG);
                QACTIVE_PUBLISH(sysEvt, &me->super);
            }
            status_update_modbus_snapshot(me);
            return Q_HANDLED();
        }
        
        case FIRE_VALVE_OFF_SIG: {
            FireValveEvt const *evt = Q_EVT_CAST(FireValveEvt);
            me->valve_on_bits &= ~(1U << evt->ch);
            
            if (me->valve_on_bits == 0) {
                LOG_I("Sys valve OFF");
                Status_led_ctr(ACT_LED, 0, 1000);
                QEvt *sysEvt = Q_NEW(QEvt, SYS_VALVE_OFF_SIG);
                QACTIVE_PUBLISH(sysEvt, &me->super);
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
    evt->chx = chx;
    evt->onTime_ms = onT;
    evt->offTime_ms = offT;
    QACTIVE_POST(AO_Led, &evt->super, AO_Status);
}

static void Status_sys_reset(Status *me) {
    LOG_I("System reset (l1=%u l2=%u flt=%u v=0x%X)",
          (unsigned)me->alarm_l1, (unsigned)me->alarm_l2,
          (unsigned)me->sys_fault, (unsigned)me->valve_on_bits);
    me->alarm_l1 = 0;
    me->alarm_l2 = 0;
    QEvt *evt = Q_NEW(QEvt, SYS_RESET_SIG);
    QACTIVE_PUBLISH(evt, &me->super);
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
        LOG_W("MSH status reset requested");
        QEvt *evt = Q_NEW(QEvt, STATUS_RESET_REQ_SIG);
        QACTIVE_POST(AO_Status, evt, (void *)0);
        return;
    }

    rt_kprintf("\n[System]\n");
    rt_kprintf("  Fault State   : %s\n", me->sys_fault ? "FAULT" : "OK");
   
    if (me->sys_fault) {
        uint32_t det_eff = me->detector_fault & ~me->detector_masked_bits;
        uint8_t bms_eff = status_logic_bms_effective_fault(me->bms_offline, me->bms_checksumErr, me->bms_masked);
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
