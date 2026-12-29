/*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#include <rtdevice.h>

#ifdef BSP_USING_CAN

#include "qpc.h"
#include "canbus.h"
#include "config.h"
#include "signals.h"
#include "events.h"

Q_DEFINE_THIS_FILE

#define DBG_TAG     "canbus"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>

/*==========================================================================*/
/* 端口状态 */
/*==========================================================================*/
typedef struct {
    rt_device_t dev;                /* 设备句柄 */
    rt_uint32_t rx_cnt;             /* 接收计数 */
    rt_uint32_t tx_cnt;             /* 发送计数 */
    rt_uint32_t err_cnt;            /* 错误计数 */
    rt_uint16_t tx_fail_streak;     /* 连续发送失败计数 */
    rt_uint8_t  tx_failing;         /* 是否处于发送异常告警态 */
} CanPortState;

typedef char CanRxMaskMustFit[(CAN_PORT_NUM <= 8) ? 1 : -1];

/*==========================================================================*/
/* ID 注册条目 */
/*==========================================================================*/
typedef struct {
    rt_slist_t snode;               /* 链表节点 */
    rt_uint32_t id;                 /* CAN ID */
    rt_uint32_t mask;               /* 掩码ID */
    CanMatchMode_t mode;            /* 匹配模式 */
    QSignal sig;                    /* 对应信号 */
    CanPort port;                   /* 端口限制 */
    QActive *act;                   /* 目标 AO (NULL 表示 PUBLISH) */
} CanSigEntry;

/*==========================================================================*/
/* Canbus AO 结构体 */
/*==========================================================================*/
typedef struct {
    QActive super;
    CanPortState ports[CAN_PORT_NUM];
    rt_slist_t slist;
    rt_uint8_t rx_pending;
    rt_uint8_t rx_notified;
} Canbus;

/*==========================================================================*/
/* 静态资源 */
/*==========================================================================*/
static Canbus Canbus_inst;
QActive * const AO_Canbus = &Canbus_inst.super;
static const char *can_dev_names[CAN_PORT_NUM] = {"can1", "can2"};

/* 静态接收事件 - 每个CAN端口一个 */
static CanCbEvt const can_cb_evt[CAN_PORT_NUM] = {
    { .super = QEVT_INITIALIZER(CAN_CB_SIG), .port = CAN_PORT_1 },
    { .super = QEVT_INITIALIZER(CAN_CB_SIG), .port = CAN_PORT_2 },
};

/*==========================================================================*/
/* 状态声明 */
/*==========================================================================*/
static QState Canbus_initial(Canbus *me, QEvt const * const e);
static QState Canbus_active(Canbus *me, QEvt const * const e);

/*==========================================================================*/
/* 私有函数声明 */
/*==========================================================================*/
static void canbus_hw_init(Canbus *me);
static rt_err_t canbus_rx_callback(rt_device_t dev, rt_size_t size);
static inline rt_uint8_t is_entry_matched(CanSigEntry *entry, rt_uint32_t id, CanPort port);
static void process_recv(Canbus *me, CanPort port);
static void process_pending_rx(Canbus *me, CanPort notified_port);
static inline ml_bool send_one_port(CanPortState *p, int port_idx, struct rt_can_msg const *msg);
static void process_send(Canbus *me, CanTxEvt const * const e);
static void process_register(Canbus *me, CanRegEvt const * const e);
static void process_unregister(Canbus *me, CanUnRegEvt const * const e);
static void process_cfg_baud(Canbus *me, CanCfgBaudReqEvt const * const e);
static void process_cfg_mode(Canbus *me, CanCfgModeReqEvt const * const e);
static void process_cfg_filter(Canbus *me, CanCfgFilterReqEvt const * const e);
static void process_status_req(Canbus *me, CanStatusReqEvt const * const e);

void Canbus_ctor(void) {
    Canbus *me = &Canbus_inst;
    
    QActive_ctor(&me->super, Q_STATE_CAST(&Canbus_initial));
    
    rt_slist_init(&me->slist);
}

void Canbus_start(QPrioSpec const prioSpec,
    QEvt const * * const qSto,
    uint_fast16_t const qLen,
    void * const stkSto,
    uint_fast16_t const stkSize,
    void const * const name)
{
    Canbus *me = &Canbus_inst;
    QACTIVE_START(&me->super, prioSpec,
                  qSto, qLen,
                  stkSto, stkSize,
                  (void *)0);
    rt_thread_t thread = (rt_thread_t)&me->super.thread;
    if (thread != RT_NULL) {
        rt_strncpy(thread->parent.name, name, RT_NAME_MAX);
    }
}

void Canbus_getPortStats(uint8_t port,
    rt_uint32_t *rx,
    rt_uint32_t *tx,
    rt_uint32_t *err)
{
    if (port >= CAN_PORT_NUM) {
        if (rx) *rx = 0U;
        if (tx) *tx = 0U;
        if (err) *err = 0U;
        return;
    }
    rt_base_t level = rt_hw_interrupt_disable();
    if (rx) *rx = Canbus_inst.ports[port].rx_cnt;
    if (tx) *tx = Canbus_inst.ports[port].tx_cnt;
    if (err) *err = Canbus_inst.ports[port].err_cnt;
    rt_hw_interrupt_enable(level);
}

/*==========================================================================*/
/* 初始状态 */
/*==========================================================================*/
static QState Canbus_initial(Canbus *me, QEvt const * const e) {
    RT_UNUSED(e);
    
    for (int i = 0; i < CAN_PORT_NUM; i++) {
        me->ports[i].dev = RT_NULL;
        me->ports[i].rx_cnt = 0;
        me->ports[i].tx_cnt = 0;
        me->ports[i].err_cnt = 0;
        me->ports[i].tx_fail_streak = 0;
        me->ports[i].tx_failing = 0;
    }
    
    me->rx_pending = 0;
    me->rx_notified = 0;
    canbus_hw_init(me);
    
    return Q_TRAN(&Canbus_active);
}

/*==========================================================================*/
/* 运行状态 */
/*==========================================================================*/
static QState Canbus_active(Canbus *me, QEvt const * const e) {
    if (e->sig >= Q_USER_SIG) {
        CanPort notified_port = e->sig == CAN_CB_SIG ? Q_EVT_CAST(CanCbEvt)->port : CAN_PORT_NUM;
        process_pending_rx(me, notified_port);
    }

    switch (e->sig) {
        case Q_ENTRY_SIG:
            return Q_HANDLED();
        
        case Q_EXIT_SIG:
            return Q_HANDLED();
        
        case CAN_CB_SIG:
            return Q_HANDLED();
        
        case CAN_TX_SIG:
            process_send(me, Q_EVT_CAST(CanTxEvt));
            return Q_HANDLED();
        
        case CAN_REG_SIG:
            process_register(me, Q_EVT_CAST(CanRegEvt));
            return Q_HANDLED();
        
        case CAN_UNREG_SIG:
            process_unregister(me, Q_EVT_CAST(CanUnRegEvt));
            return Q_HANDLED();

        case CAN_CFG_BAUD_REQ_SIG:
            process_cfg_baud(me, Q_EVT_CAST(CanCfgBaudReqEvt));
            return Q_HANDLED();

        case CAN_CFG_MODE_REQ_SIG:
            process_cfg_mode(me, Q_EVT_CAST(CanCfgModeReqEvt));
            return Q_HANDLED();

        case CAN_CFG_FILTER_REQ_SIG:
            process_cfg_filter(me, Q_EVT_CAST(CanCfgFilterReqEvt));
            return Q_HANDLED();

        case CAN_STATUS_REQ_SIG:
            process_status_req(me, Q_EVT_CAST(CanStatusReqEvt));
            return Q_HANDLED();
        
        default:
            return Q_SUPER(&QHsm_top);
    }
}

/*==========================================================================*/
/* 查找信号 */
/*==========================================================================*/
static rt_uint8_t is_entry_matched(CanSigEntry *entry, rt_uint32_t id, CanPort port) {
    if (entry->port != CAN_PORT_ALL && entry->port != port) {
        return RT_FALSE;
    }
    
    switch (entry->mode) {
        case CAN_MATCH_EXACT:
            return (id == entry->id || id == entry->mask);
        case CAN_MATCH_MASK:
            return ((id & entry->mask) == (entry->id & entry->mask));
        case CAN_MATCH_RANGE:
            return (id >= entry->id && id <= entry->mask);
        default:
            return RT_FALSE;
    }
}

/*==========================================================================*/
/* 处理接收 */
/*==========================================================================*/
static void process_recv(Canbus *me, CanPort port) {
    rt_device_t dev = me->ports[port].dev;
    if (dev == RT_NULL) return;
    
    struct rt_can_msg rxmsg = {0};
    rxmsg.hdr_index = -1;
    
    while (rt_device_read(dev, 0, &rxmsg, sizeof(rxmsg)) == sizeof(rxmsg)) {
        me->ports[port].rx_cnt++;
        rt_uint8_t published = RT_FALSE;
        rt_uint32_t rx_id = rxmsg.id;
        
        rt_slist_t *node;
        rt_slist_for_each(node, &me->slist){
            CanSigEntry *entry = rt_slist_entry(node, CanSigEntry, snode);
            
            if (!is_entry_matched(entry, rx_id, port)) continue;
            
            CanRxEvt *evt = Q_NEW(CanRxEvt, entry->sig);
            evt->msg = rxmsg;
            evt->port = port;
            if (entry->act != RT_NULL && entry->act->prio != 0) {
                QACTIVE_POST(entry->act, &evt->super, &me->super);
            } else {
                if (!published) {
                    published = RT_TRUE;
                    QACTIVE_PUBLISH(&evt->super, &me->super);
                } else {
                    /* 已经 PUBLISH 过，释放重复的事件 */
                    QF_gc(&evt->super);
                }
            }
        }
    }
}

/*==========================================================================*/
/* 处理发送 */
/*==========================================================================*/
static void process_pending_rx(Canbus *me, CanPort notified_port)
{
    rt_base_t level = rt_hw_interrupt_disable();
    if (notified_port < CAN_PORT_NUM)
        me->rx_notified &= (rt_uint8_t)~(1U << notified_port);

    /* A full mailbox already has an event to wake this AO. Drain pending
     * ports without a queued notification on that dispatch as well. */
    rt_uint8_t pending = me->rx_pending & (rt_uint8_t)~me->rx_notified;
    me->rx_pending &= (rt_uint8_t)~pending;
    rt_hw_interrupt_enable(level);

    for (CanPort port = CAN_PORT_1; port < CAN_PORT_NUM; ++port) {
        if (pending & (1U << port))
            process_recv(me, port);
    }
}

static inline ml_bool send_one_port(CanPortState *p, int port_idx, struct rt_can_msg const *msg) {
    if (p->dev == RT_NULL) return RT_FALSE;
    
    if (rt_device_write(p->dev, 0, msg, sizeof(*msg)) == sizeof(*msg)) {
        p->tx_cnt++;
        if (p->tx_failing) {
            p->tx_failing = 0;
            p->tx_fail_streak = 0;
            LOG_I("CAN%d tx recovered (err=%lu)", port_idx + 1, (unsigned long)p->err_cnt);
        } else {
            p->tx_fail_streak = 0;
        }
        return RT_TRUE;
    }
    p->err_cnt++;
    if (p->tx_fail_streak < 0xFFFFU) {
        p->tx_fail_streak++;
    }
    if (!p->tx_failing && p->tx_fail_streak >= 10U) {
        p->tx_failing = 1;
        LOG_W("CAN%d tx failing (err=%lu)", port_idx + 1, (unsigned long)p->err_cnt);
    }
    return RT_FALSE;
}

static void process_send(Canbus *me, CanTxEvt const * const e) {
    if (e->port == CAN_PORT_ALL) {
        for (int i = 0; i < CAN_PORT_NUM; i++) {
            send_one_port(&me->ports[i], i, &e->msg);
        }
    } else if (e->port < CAN_PORT_NUM) {
        if (!send_one_port(&me->ports[e->port], (int)e->port, &e->msg)) {
            LOG_D("CAN%d tx failed", e->port + 1);
        }
    }
}

/*==========================================================================*/
/* 处理注册 */
/*==========================================================================*/
static void process_register(Canbus *me, CanRegEvt const * const e) {
    rt_slist_t *n;
    rt_slist_for_each(n, &me->slist){
        CanSigEntry *entry = rt_slist_entry(n, CanSigEntry, snode);
        if (e->act  == entry->act &&
            e->sig  == entry->sig &&
            e->id   == entry->id  &&
            e->mask == entry->mask &&
            e->mode == entry->mode &&
            e->port == entry->port) {
            LOG_D("Canbus_register: already exists");
            return;
        }
    }
    
    CanSigEntry * entry = (CanSigEntry *)rt_malloc(sizeof(CanSigEntry));
    if (entry == RT_NULL) {
        LOG_E("reg OOM id=0x%X", (unsigned)e->id);
        return;
    }

    entry->act = e->act;
    entry->sig = e->sig;
    entry->id = e->id;
    entry->mask = e->mask;
    entry->mode = e->mode;
    entry->port = e->port;
    rt_slist_init(&entry->snode);
    rt_slist_append(&me->slist, &entry->snode);
    LOG_D("Registered: id=0x%03X sig=%d", entry->id, entry->sig);
}

/*==========================================================================*/
/* 处理注销 */
/*==========================================================================*/
static void process_unregister(Canbus *me, CanUnRegEvt const * const e) {
    rt_slist_t *prev = RT_NULL;
    rt_slist_t *cur  = me->slist.next;
    while (cur) {
        CanSigEntry *entry = rt_slist_entry(cur, CanSigEntry, snode);
        if (entry->act == e->act && entry->sig == e->sig && entry->id == e->id) {
            if (prev) {
                prev->next = cur->next;
            } else {
                me->slist.next = cur->next;
            }

            LOG_D("Unregistered: id=0x%03X sig=%d act=%p",
                  (unsigned)e->id, (int)e->sig, e->act);

            rt_free(entry);
            return;
        }
        prev = cur;
        cur  = cur->next;
    }

    LOG_D("Canbus_unregister: not found sig=%d act=%p", e->sig, e->act);
}

/*==========================================================================*/
/* 处理请求 */
/*==========================================================================*/
static void post_one_status_rsp(Canbus *me,
                                QActive *reply_to,
                                CanPort port,
                                rt_uint8_t last_flag)
{
    CanStatusRspEvt *rsp = Q_NEW(CanStatusRspEvt, CAN_STATUS_RSP_SIG);

    rsp->port   = port;
    rsp->last   = last_flag;
    rsp->reg_num = rt_slist_len(&me->slist);

    if (port < CAN_PORT_NUM) {
        rsp->rx_cnt = me->ports[port].rx_cnt;
        rsp->tx_cnt = me->ports[port].tx_cnt;
        rsp->err_cnt = me->ports[port].err_cnt;
    } else {
        rsp->rx_cnt = 0U;
        rsp->tx_cnt = 0U;
        rsp->err_cnt = 0U;
    }

    if (reply_to != RT_NULL && reply_to->prio != 0) {
        QACTIVE_POST(reply_to, &rsp->super, &me->super);
    } else {
        QF_gc(&rsp->super);
    }
}

static void process_status_req(Canbus *me, CanStatusReqEvt const * const e){
    if (e->reply_to == RT_NULL) return;

    if (e->port == CAN_PORT_ALL){
        for (int i = 0; i < CAN_PORT_NUM; ++i) {
            rt_uint8_t last_flag = (i == (CAN_PORT_NUM - 1)) ? 1U : 0U;
            post_one_status_rsp(me, e->reply_to, (CanPort)i, last_flag);
        }
    } else {
        if (e->port < CAN_PORT_NUM) {
            post_one_status_rsp(me, e->reply_to, e->port, 1U);
        } else {
            post_one_status_rsp(me, e->reply_to, e->port, 1U);
        }
    }
}

/*==========================================================================*/
/* 设置波特率 */
/*==========================================================================*/
static void process_cfg_baud(Canbus *me, CanCfgBaudReqEvt const * const e){
    rt_err_t res = -RT_EINVAL;

    if (e->port < CAN_PORT_NUM) {
        CanPortState *p = &me->ports[e->port];
        if (p->dev != RT_NULL) {
            res = rt_device_control(p->dev, RT_CAN_CMD_SET_BAUD, (void *)e->baud);
            if (res != RT_EOK) {
                p->err_cnt++;
                LOG_E("CAN%d baud %lu fail=%d", (int)e->port + 1, (unsigned long)e->baud, (int)res);
            } else {
                LOG_I("CAN%d baud=%lu", (int)e->port + 1, (unsigned long)e->baud);
            }
        } else {
            res = -RT_ENOSYS;
            LOG_E("CAN%d baud fail: not open", (int)e->port + 1);
        }
    }

    if (e->reply_to != RT_NULL && e->reply_to->prio != 0) {
        CanCfgBaudRspEvt *rsp = Q_NEW(CanCfgBaudRspEvt, CAN_CFG_BAUD_RSP_SIG);
        rsp->port = e->port;
        rsp->result = res;
        QACTIVE_POST(e->reply_to, &rsp->super, &me->super);
    }
}

/*==========================================================================*/
/* 设置模式 */
/*==========================================================================*/
static void process_cfg_mode(Canbus *me, CanCfgModeReqEvt const * const e){
    rt_err_t res = -RT_EINVAL;

    if (e->port < CAN_PORT_NUM) {
        CanPortState *p = &me->ports[e->port];
        if (p->dev != RT_NULL) {
            res = rt_device_control(p->dev, RT_CAN_CMD_SET_MODE, (void *)e->mode);
            if (res != RT_EOK) {
                p->err_cnt++;
                LOG_E("CAN%d mode %lu fail=%d", (int)e->port + 1, (unsigned long)e->mode, (int)res);
            } else {
                LOG_I("CAN%d mode=%lu", (int)e->port + 1, (unsigned long)e->mode);
            }
        } else {
            res = -RT_ENOSYS;
            LOG_E("CAN%d mode fail: not open", (int)e->port + 1);
        }
    }

    if (e->reply_to != RT_NULL && e->reply_to->prio != 0) {
        CanCfgModeRspEvt *rsp = Q_NEW(CanCfgModeRspEvt, CAN_CFG_MODE_RSP_SIG);
        rsp->port = e->port;
        rsp->result = res;
        QACTIVE_POST(e->reply_to, &rsp->super, &me->super);
    }
}

/*==========================================================================*/
/* 设置滤波 */
/*==========================================================================*/
static void process_cfg_filter(Canbus *me, CanCfgFilterReqEvt const * const e) {
    rt_bool_t success = RT_FALSE;
    rt_device_t dev = RT_NULL;
    
    if (e->port < CAN_PORT_NUM) {
        dev = me->ports[e->port].dev;
    }
    
    if (dev == RT_NULL) {
        LOG_E("filter cfg: port %d not init", e->port);
        goto reply;
    }
    
    if (e->items == RT_NULL || e->count == 0) {
        LOG_W("filter cfg: empty items");
        goto reply;
    }
    
    if (e->count > CAN_DEF_FILTER_MAX) {
        LOG_W("filter cfg: count %u > max %u", e->count, CAN_DEF_FILTER_MAX);
        goto reply;
    }
    
    /* 配置过滤器 */
    struct rt_can_filter_config cfg;
    cfg.count = e->count;
    cfg.actived = 1;
    cfg.items = (struct rt_can_filter_item *)e->items;
    
    if (rt_device_control(dev, RT_CAN_CMD_SET_FILTER, &cfg) == RT_EOK) {
        success = RT_TRUE;
        LOG_I("filter cfg: port=%d count=%u ok", e->port, e->count);
    } else {
        LOG_E("filter cfg: port=%d failed", e->port);
    }

reply:
    /* 释放动态分配的 items */
    if (!e->static_items && e->items != RT_NULL) {
        rt_free((void *)e->items);
        LOG_D("filter items freed");
    }
    
    /* 回复 */
    if (e->reply_to != RT_NULL) {
        CanCfgFilterRspEvt *rsp = Q_NEW(CanCfgFilterRspEvt, CAN_CFG_FILTER_RSP_SIG);
        rsp->port = e->port;
        rsp->result = success;
        QACTIVE_POST(e->reply_to, &rsp->super, &me->super);
    }
}

/*==========================================================================*/
/* 硬件初始化 */
/*==========================================================================*/
static void canbus_hw_init(Canbus *me) {
    rt_err_t result;
    
    for (int i = 0; i < CAN_PORT_NUM; i++) {
        rt_device_t dev = rt_device_find(can_dev_names[i]);
        if (dev == RT_NULL) {
            LOG_W("%s not found", can_dev_names[i]);
            continue;
        }
        
        result = rt_device_open(dev, RT_DEVICE_FLAG_INT_TX | RT_DEVICE_FLAG_INT_RX);
        if (result != RT_EOK) {
            LOG_E("open %s failed:%d", can_dev_names[i], result);
            continue;
        }
        
        me->ports[i].dev = dev;
        result = rt_device_set_rx_indicate(dev, canbus_rx_callback);
        if (result != RT_EOK) {
            LOG_E("set %s callback failed", can_dev_names[i]);
            me->ports[i].dev = RT_NULL;
            rt_device_close(dev);
            continue;
        }

        result = rt_device_control(dev, RT_CAN_CMD_SET_BAUD, (void *)CAN_DEF_BAUD);
        if (result != RT_EOK) {
            me->ports[i].err_cnt++;
            LOG_E("CAN%d set baud failed:%d", i + 1, result);
        }

        result = rt_device_control(dev, RT_CAN_CMD_SET_MODE, (void *)CAN_DEF_MODE);
        if (result != RT_EOK) {
            me->ports[i].err_cnt++;
            LOG_E("CAN%d set mode failed:%d", i + 1, result);
        }

        struct rt_can_filter_item items[] = CAN_DEF_FILTER_ITEM;
        struct rt_can_filter_config cfg = {
            .count = (sizeof(items) / sizeof(items[0])),
            .items = items,
        };
        result = rt_device_control(dev, RT_CAN_CMD_SET_FILTER, &cfg);
        if (result != RT_EOK) {
            me->ports[i].err_cnt++;
            LOG_E("CAN%d set filter failed:%d", i + 1, result);
        }

        /* Pick up frames buffered before callback registration. */
        canbus_rx_callback(dev, 0);
        LOG_I("CAN%d (%s) initialized successfully", i + 1, can_dev_names[i]);
    }
}

/*==========================================================================*/
/* CAN 接收回调 */
/*==========================================================================*/
static rt_err_t canbus_rx_callback(rt_device_t dev, rt_size_t size) {
    RT_UNUSED(size);
    
    Canbus *me = &Canbus_inst;
    
    CanPort port = CAN_PORT_NUM;
    for (int i = 0; i < CAN_PORT_NUM; i++) {
        if (me->ports[i].dev == dev) {
            port = (CanPort)i;
            break;
        }
    }
    
    if (port >= CAN_PORT_NUM) return -RT_ERROR;
    if (me->super.prio == 0) return -RT_ERROR;
    const rt_uint8_t bit = (rt_uint8_t)(1U << port);
    rt_base_t level = rt_hw_interrupt_disable();
    if ((me->rx_pending & bit) == 0U) {
        me->rx_pending |= bit;
        /* Keep the port update and the QP mailbox check/send together on this MCU. */
        if (QACTIVE_POST_X(&me->super, &can_cb_evt[port].super, 0U, RT_NULL))
            me->rx_notified |= bit;
    }
    rt_hw_interrupt_enable(level);
    
    return RT_EOK;
}

/*==========================================================================*/
/* MSH 调试命令 */
/*==========================================================================*/
//#define CANBUS_USING_MSH
#if defined(FINSH_USING_MSH) && defined(CANBUS_USING_MSH)
#include <stdlib.h>

static const char* Canbus_modeToStr(CanMatchMode_t mode) {
   switch (mode) {
       case CAN_MATCH_EXACT: return "EXA";
       case CAN_MATCH_MASK:  return "MSK";
       case CAN_MATCH_RANGE: return "RNG";
       default:              return "?";
   }
}

static const char* Canbus_portToStr(CanPort port) {
   switch (port) {
       case CAN_PORT_1:   return "C1";
       case CAN_PORT_2:   return "C2";
       case CAN_PORT_ALL: return "ALL";
       default:           return "?";
   }
}

static void Canbus_cmdStatus(void) {
   Canbus *me = &Canbus_inst;
   
   rt_kprintf("\n====================== CAN Status ======================\n");
   
   /* 端口状态 */
   rt_kprintf("\n[Port]  Dev    State   RX         TX         ERR\n");
   rt_kprintf("------  -----  ------  ---------- ---------- ----------\n");
   for (int i = 0; i < CAN_PORT_NUM; i++) {
       rt_kprintf("CAN%d    %-5s  %-6s  %10u %10u %10u\n",
                  i + 1, 
                  can_dev_names[i], 
                  me->ports[i].dev ? "OPEN" : "CLOSE",
                  (unsigned)me->ports[i].rx_cnt,
                  (unsigned)me->ports[i].tx_cnt,
                  (unsigned)me->ports[i].err_cnt);
   }
   
   /* 注册条目 */
   rt_kprintf("\n[Reg]   ID         MASK/END   MODE PORT  SIG   AO\n");
   rt_kprintf("------  ---------- ---------- ---- ----  ----- ----------\n");
   
   int count = 0;
   rt_slist_t *node;
   rt_slist_for_each (node, &me->slist) {
       CanSigEntry *entry = rt_slist_entry(node, CanSigEntry, snode);
       rt_kprintf("  %2d    0x%08X 0x%08X %-4s %-4s  %5d %p\n",
                  count,
                  (unsigned)entry->id,
                  (unsigned)entry->mask,
                  Canbus_modeToStr(entry->mode),
                  Canbus_portToStr(entry->port),
                  (int)entry->sig,
                  entry->act);
       count++;
   }
   
   if(count == 0){
       rt_kprintf("        (no entries)\n");
   }
   rt_kprintf("\n[Total] %d entries\n", count);
   
   rt_kprintf("========================================================\n");
}

static void Canbus_cmdClr(int argc, char **argv) {
   Canbus *me = &Canbus_inst;
   
   if (argc >= 3) {
       int port = atoi(argv[2]) - 1;
       if (port >= 0 && port < CAN_PORT_NUM) {
           me->ports[port].rx_cnt = 0;
           me->ports[port].tx_cnt = 0;
           me->ports[port].err_cnt = 0;
           rt_kprintf("CAN%d cleared\n", port + 1);
           return;
       }
       rt_kprintf("Error: invalid port\n");
       return;
   }
   
   for (int i = 0; i < CAN_PORT_NUM; i++) {
       me->ports[i].rx_cnt = 0;
       me->ports[i].tx_cnt = 0;
       me->ports[i].err_cnt = 0;
   }
   rt_kprintf("All cleared\n");
}

static void Canbus_cmdSend(int argc, char **argv) {
   if (argc < 5){
       rt_kprintf("Usage: can send <port> <id> <data...>\n");
       rt_kprintf("  port: 1/2/0(all)  id: hex  data: up to 8 bytes\n");
       rt_kprintf("  can send 1 0x123 0x11 0x22 0x33\n");
       return;
   }
   
   int port_num = atoi(argv[2]);
   CanPort port;
   if (port_num == 0) {
       port = CAN_PORT_ALL;
   } else if (port_num >= 1 && port_num <= CAN_PORT_NUM) {
       port = (CanPort)(port_num - 1);
   } else {
       rt_kprintf("Error: invalid port\n");
       return;
   }
   
   rt_uint32_t id = strtoul(argv[3], RT_NULL, 0);
   
   CanTxEvt *evt = Q_NEW(CanTxEvt, CAN_TX_SIG);

   rt_memset(&evt->msg, 0, sizeof(evt->msg));
   evt->port = port;
   evt->msg.id = id;
   evt->msg.ide = (id > 0x7FF) ? 1 : 0;
   evt->msg.rtr = 0;
   evt->msg.len = 0;
   
   for (int i = 4; i < argc && evt->msg.len < 8; i++) {
       evt->msg.data[evt->msg.len++] = (rt_uint8_t)strtoul(argv[i], RT_NULL, 0);
   }
   
   QACTIVE_POST(AO_Canbus, &evt->super, RT_NULL);
   
   rt_kprintf("TX %s: ID=0x%X LEN=%d [", Canbus_portToStr(port), (unsigned)id, evt->msg.len);
   for (int i = 0; i < evt->msg.len; i++) {
       rt_kprintf("%02X%s", evt->msg.data[i], (i < evt->msg.len - 1) ? " " : "");
   }
   rt_kprintf("]\n");
}

static void Canbus_cmdBaud(int argc, char **argv) {
   if (argc < 4) {
       rt_kprintf("Usage: can baud <port> <rate>\n");
       rt_kprintf("  rate: 1000000/500000/250000/125000\n");
       return;
   }
   
   int port_num = atoi(argv[2]);
   if (port_num < 1 || port_num > CAN_PORT_NUM) {
       rt_kprintf("Error: invalid port\n");
       return;
   }
   
   Canbus *me = &Canbus_inst;
   CanPort port = (CanPort)(port_num - 1);
   
   if (me->ports[port].dev == RT_NULL) {
       rt_kprintf("Error: CAN%d not open\n", port_num);
       return;
   }
   
   rt_uint32_t baud = strtoul(argv[3], RT_NULL, 0);
   rt_err_t res = rt_device_control(me->ports[port].dev, RT_CAN_CMD_SET_BAUD, (void *)baud);
   
   if (res == RT_EOK) {
       rt_kprintf("CAN%d baud=%u\n", port_num, (unsigned)baud);
   } else {
       rt_kprintf("Error: failed (%d)\n", res);
   }
}

static void Canbus_cmdMode(int argc, char **argv) {
   if (argc < 4) {
       rt_kprintf("Usage: can mode <port> <mode>\n");
       rt_kprintf("  mode: normal/loopback/listen/looplisten\n");
       return;
   }
   
   int port_num = atoi(argv[2]);
   if (port_num < 1 || port_num > CAN_PORT_NUM) {
       rt_kprintf("Error: invalid port\n");
       return;
   }
   
   Canbus *me = &Canbus_inst;
   CanPort port = (CanPort)(port_num - 1);
   
   if (me->ports[port].dev == RT_NULL) {
       rt_kprintf("Error: CAN%d not open\n", port_num);
       return;
   }
   
   rt_uint32_t mode;
   const char *mode_name = argv[3];
   if (rt_strcmp(mode_name, "normal") == 0) {
       mode = RT_CAN_MODE_NORMAL;
   } else if (rt_strcmp(mode_name, "loopback") == 0) {
       mode = RT_CAN_MODE_LOOPBACK;
   } else if (rt_strcmp(mode_name, "listen") == 0) {
       mode = RT_CAN_MODE_LISTEN;
   } else if (rt_strcmp(mode_name, "looplisten") == 0) {
       mode = RT_CAN_MODE_LOOPBACKANLISTEN;
   } else {
       rt_kprintf("Error: unknown mode\n");
       return;
   }
   
   rt_err_t res = rt_device_control(me->ports[port].dev, RT_CAN_CMD_SET_MODE, (void *)mode);
   
   if (res == RT_EOK) {
       rt_kprintf("CAN%d mode=%s\n", port_num, mode_name);
   } else {
       rt_kprintf("Error: failed (%d)\n", res);
   }
}

static void Canbus_cmdLoop(int argc, char **argv) {
   int port_num = (argc >= 3) ? atoi(argv[2]) : 1;
   
   if (port_num < 1 || port_num > CAN_PORT_NUM) {
       rt_kprintf("Error: invalid port\n");
       return;
   }
   
   Canbus *me = &Canbus_inst;
   CanPort port = (CanPort)(port_num - 1);
   
   if (me->ports[port].dev == RT_NULL) {
       rt_kprintf("Error: CAN%d not open\n", port_num);
       return;
   }
   
   /* 设置回环模式 */
   rt_err_t res = rt_device_control(me->ports[port].dev, RT_CAN_CMD_SET_MODE, (void *)RT_CAN_MODE_LOOPBACK);
   if (res != RT_EOK) {
       rt_kprintf("Error: set loopback failed\n");
       return;
   }
   
   rt_uint32_t rx_before = me->ports[port].rx_cnt;
   
   /* 发送测试帧 */
   struct rt_can_msg txmsg = {0};
   txmsg.id = 0x1000FE01;
   txmsg.ide = 1;
   txmsg.rtr = 0;
   txmsg.len = 8;
   for (int i = 0; i < 8; i++) txmsg.data[i] = i + 1;
   
   rt_size_t size = rt_device_write(me->ports[port].dev, 0, &txmsg, sizeof(txmsg));
   if (size == sizeof(txmsg)) {
       me->ports[port].tx_cnt++;
   }
   
   rt_thread_mdelay(100);
   
   rt_bool_t pass = (me->ports[port].rx_cnt > rx_before);
   rt_kprintf("CAN%d loopback: %s\n", port_num, pass ? "PASS" : "FAIL");
   
   /* 恢复正常模式 */
   rt_device_control(me->ports[port].dev, RT_CAN_CMD_SET_MODE, (void *)RT_CAN_MODE_NORMAL);
}

static void Canbus_cmdHelp(void) {
   rt_kprintf("\n");
   rt_kprintf("CAN Commands:\n");
   rt_kprintf("  can                        - show status\n");
   rt_kprintf("  can clr [port]             - clear counters\n");
   rt_kprintf("  can send <port> <id> <d..> - send frame\n");
   rt_kprintf("  can baud <port> <rate>     - set baud rate\n");
   rt_kprintf("  can mode <port> <mode>     - set mode\n");
   rt_kprintf("  can loop [port]            - loopback test\n");
   rt_kprintf("\n");
   rt_kprintf("Port: 1=CAN1 2=CAN2 0=ALL(send only)\n");
   rt_kprintf("Mode: normal/loopback/listen/looplisten\n");
   rt_kprintf("Baud: 1000000/500000/250000/125000\n");
}

static void can(int argc, char **argv) {
   if (argc < 2) {
       Canbus_cmdStatus();
       return;
   }
   
   const char *cmd = argv[1];
   
   if (rt_strcmp(cmd, "clr") == 0) {
       Canbus_cmdClr(argc, argv);
   }
   else if (rt_strcmp(cmd, "send") == 0) {
       Canbus_cmdSend(argc, argv);
   }
   else if (rt_strcmp(cmd, "baud") == 0) {
       Canbus_cmdBaud(argc, argv);
   }
   else if (rt_strcmp(cmd, "mode") == 0) {
       Canbus_cmdMode(argc, argv);
   }
   else if (rt_strcmp(cmd, "loop") == 0) {
       Canbus_cmdLoop(argc, argv);
   }
   else if (rt_strcmp(cmd, "help") == 0 || rt_strcmp(cmd, "?") == 0) {
       Canbus_cmdHelp();
   } else {
       rt_kprintf("Unknown: %s (use 'can help')\n", cmd);
   }
}
MSH_CMD_EXPORT(can, CAN debug <help>);

#endif /* FINSH_USING_MSH && CANBUS_USING_MSH */
#endif
