/*
 * Copyright (c) 2025 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#include <rtdevice.h>
#include "app.h"
#include "config.h"
#include "qf_monitor.h"
#include "input.h"
#include "led.h"
#include "canbus.h"
#include "detector.h"
#include "bms.h"
#include "fire.h"
#include "status.h"
#include "logstore.h"
#include "logxfer.h"
#include "ccu.h"
#include "paras.h"
#include "signals.h"
#include "events.h"

#define EVT_POOL_SMALL_NUM   80
#define EVT_POOL_MEDIUM_NUM  32
#define EVT_POOL_LARGE_NUM   16

/* 小事件池 */
static QF_MPOOL_EL(CanCfgFilterReqEvt)
    smallPoolSto[EVT_POOL_SMALL_NUM];

/* 中事件池 */
static QF_MPOOL_EL(CanTxEvt)
    mediumPoolSto[EVT_POOL_MEDIUM_NUM];

/* 大事件池 */
typedef struct {
    QEvt super;
    uint8_t reserved[64];  /* 预留空间 */
} LargeEvtTemplate;

static QF_MPOOL_EL(LargeEvtTemplate)
    largePoolSto[EVT_POOL_LARGE_NUM];

#define MAX_PUB_SIG   (MAX_SIG + 1)

void App_init(void){
    QF_poolInit(smallPoolSto,
                sizeof(smallPoolSto),
                sizeof(smallPoolSto[0]));

    QF_poolInit(mediumPoolSto,
                sizeof(mediumPoolSto),
                sizeof(mediumPoolSto[0]));

    QF_poolInit(largePoolSto,
                sizeof(largePoolSto),
                sizeof(largePoolSto[0]));


    // initialize publish-subscribe
    static QSubscrList subscrSto[MAX_PUB_SIG];
    QActive_psInit(subscrSto, Q_DIM(subscrSto));
    
    qf_monitor_init();
}
 
void App_Start(void){
    Input_ctor();
    static QEvt const * inputQueueSto[INPUT_DEF_QUEUE_SIZE];
    static rt_uint8_t inputStackSto[INPUT_DEF_STACK_SIZE];
    Input_start(INPUT_DEF_PRIORITY,
        inputQueueSto, Q_DIM(inputQueueSto),
        inputStackSto, Q_DIM(inputStackSto),
        "Input");
    
    Led_ctor();
    static QEvt const * ledQueueSto[LED_DEF_QUEUE_SIZE];
    static rt_uint8_t ledStackSto[LED_DEF_STACK_SIZE];
    Led_start(LED_DEF_PRIORITY,
        ledQueueSto, Q_DIM(ledQueueSto),
        ledStackSto, Q_DIM(ledStackSto),
        "Led");
    
    Canbus_ctor();
    static QEvt const * canQueueSto[CAN_DEF_QUEUE_SIZE];
    static rt_uint8_t canStackSto[CAN_DEF_STACK_SIZE];
    Canbus_start(CAN_DEF_PRIORITY,
        canQueueSto, Q_DIM(canQueueSto),
        canStackSto, Q_DIM(canStackSto),
        "Can");
    
    Detector_ctor();
    static QEvt const * detectorQueueSto[DETECTOR_DEF_QUEUE_SIZE];
    static rt_uint8_t detectorStackSto[DETECTOR_DEF_STACK_SIZE];
    Detector_start(DETECTOR_DEF_PRIORITY,
        detectorQueueSto, Q_DIM(detectorQueueSto),
        detectorStackSto, Q_DIM(detectorStackSto),
        "Detector");
    
    BMS_ctor();
    static QEvt const * bmsQueueSto[BMS_DEF_QUEUE_SIZE];
    static rt_uint8_t bmsStackSto[BMS_DEF_STACK_SIZE];
    BMS_start(BMS_DEF_PRIORITY,
        bmsQueueSto, Q_DIM(bmsQueueSto),
        bmsStackSto, Q_DIM(bmsStackSto),
        "Bms");
        
    Fire_ctor();
    static QEvt const * fireCtrlQueueSto[FIRECTRL_DEF_QUEUE_SIZE];
    static rt_uint8_t fireCtrlStackSto[FIRECTRL_DEF_STACK_SIZE];
    Fire_start(FIRECTRL_DEF_PRIORITY,
        fireCtrlQueueSto, Q_DIM(fireCtrlQueueSto),
        fireCtrlStackSto, Q_DIM(fireCtrlStackSto),
        "Fire");
        
    Status_ctor();
    static QEvt const * statusQueueSto[STATUS_DEF_QUEUE_SIZE];
    static rt_uint8_t   statusStackSto[STATUS_DEF_STACK_SIZE];
    Status_start(STATUS_DEF_PRIORITY,
                 statusQueueSto, Q_DIM(statusQueueSto),
                 statusStackSto, Q_DIM(statusStackSto),
                 "Status");
    
    LogStore_ctor();
    static QEvt const * logstoreQueueSto[LOGSTORE_DEF_QUEUE_SIZE];
    static rt_uint8_t   logstoreStackSto[LOGSTORE_DEF_STACK_SIZE];
    LogStore_start(LOGSTORE_DEF_PRIORITY,
                   logstoreQueueSto, Q_DIM(logstoreQueueSto),
                   logstoreStackSto, Q_DIM(logstoreStackSto),
                   "LogStore");

    
    LogXfer_ctor();
    static QEvt const * logxferQueueSto[LOGXFER_DEF_QUEUE_SIZE];
    static rt_uint8_t   logxferStackSto[LOGXFER_DEF_STACK_SIZE];
    LogXfer_start(LOGXFER_DEF_PRIORITY,
              logxferQueueSto, Q_DIM(logxferQueueSto),
              logxferStackSto, Q_DIM(logxferStackSto),
              "LogXfer");
    
    CCU_ctor();
    static QEvt const *ccuQSto[CCU_DEF_QUEUE_SIZE];
    static rt_uint8_t ccuStackSto[CCU_DEF_STACK_SIZE];

    CCU_start(Q_PRIO(CCU_DEF_PRIORITY, 0U),
              ccuQSto, Q_DIM(ccuQSto),
              ccuStackSto, Q_DIM(ccuStackSto),
              "CCU");

    Paras_ctor();
    static QEvt const *parasQSto[PARAS_DEF_QUEUE_SIZE];
    static rt_uint8_t parasStackSto[PARAS_DEF_STACK_SIZE];
    Paras_start(Q_PRIO(PARAS_DEF_PRIORITY, 0U),
               parasQSto, Q_DIM(parasQSto),
               parasStackSto, Q_DIM(parasStackSto),
               "Paras");
}
