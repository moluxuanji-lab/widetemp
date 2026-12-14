/*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */

#include <rtdevice.h>
#include <board.h>

#if defined(RT_KSERVICE_USING_STDLIB) && defined(RT_USING_NEWLIBC)
#include <strings.h>
#endif
#include "qpc.h"
#include "paras.h"
#include "led.h"
#include "dev_uart.h"
#include "config.h"
#include "signals.h"
#include "events.h"

Q_DEFINE_THIS_FILE

#define DBG_TAG     "led"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>

#define MATRIX_SIZE             4                       /**< LED矩阵的大小（行列数） */
#define DISPLAY_8SG_5GR         0x00
#define DISPLAY_7SG_6GR         0x01
#define DEFAULT_DISPLAY_CTRL    {0x18,DISPLAY_7SG_6GR}

#define MS_TO_REFRESHTICKS(ms) (((ms) + (LED_REFRESH_MS - 1U)) / LED_REFRESH_MS)

/* ===================== 亮度转换查表 ===================== */
/* GR占空比查表 (0-15级, bit-reversed) */
static const uint8_t gr_duty_tbl[16] = {
    0x00, 0x80, 0x40, 0xC0, 0x20, 0xA0, 0x60, 0xE0,
    0x10, 0x90, 0x50, 0xD0, 0x30, 0xB0, 0x70, 0xF0
};

/**
 * @brief 百分比亮度转换为硬件寄存器值
 * @param percent 亮度百分比 (0-100)
 * @return 硬件寄存器值 (GR_DUTY | SG_DUTY)
 */
static uint8_t bright_percent_to_hw(uint8_t percent)
{
    if (percent > 100U) percent = 100U;
    
    /* 百分比 -> GR级别 (0-15), 四舍五入 */
    uint8_t gr_lvl = (uint8_t)((percent * 15U + 50U) / 100U);
    
    /* SG 固定为中间值，简化控制 */
    return gr_duty_tbl[gr_lvl] | LED_SG_DUTY4;
}

/* LED控制的数据 */
static uint8_t const CMD_GRx[] = {0x08, 0x88, 0x48, 0xC8, 0X28, 0XA8};  /**< LED命令 */

typedef struct {
    uint8_t start_cmd;                /* 段起始地址命令 */
    uint8_t len;                      /* 连续数据长度 */
    uint8_t data[MATRIX_SIZE];        /* 段数据 */
} TxSeg;

typedef struct{
    rt_uint16_t onTicks;
    rt_uint16_t offTicks;
    rt_uint16_t count;
    rt_int8_t cycleCount;
    rt_uint8_t staOn;
} Led_info;

typedef struct {
    QActive super;
    QTimeEvt tx_wait_tmr;
    QTimeEvt refresh_tmr;
    rt_device_t dev;
    rt_uint8_t data[MATRIX_SIZE];
    Led_info info[LED_MAX];
    uint8_t dirtyMask;
    uint8_t ctrlDirty;
    uint8_t bright;         /**< 存储的是硬件寄存器值 */
    uint8_t brightPct;      /**< 存储的是百分比值 (0-100) */
    TxSeg seg;              /**< 当前发送段 */
} Led;

static Led Led_inst;
QActive * const AO_Led = &Led_inst.super;

static QState Led_initial(Led *me, QEvt const * const e);
static QState Led_active(Led *me, QEvt const * const e);
static QState Led_tx_idle(Led * const me, QEvt const * const e);
static QState Led_tx_wait_after_data(Led * const me, QEvt const * const e);
static QState Led_tx_wait_after_ctrl(Led * const me, QEvt const * const e);

static void surat_hw_init(Led *me);
static void close_all(Led *me);
static void hw_write_ctrl(rt_device_t dev, rt_uint8_t bright);
static void hw_write_segment(rt_device_t dev, TxSeg const *seg);
static rt_bool_t build_one_segment(Led *me);
static void tx_kick_if_idle(Led *me);
static void ledSet_mem(Led *me, uint8_t chx, uint8_t sta);
static void process_refresh(Led *me);
static void process_ctrl(Led *me, LedCtrlEvt const * const e);

void Led_ctor(void){
    Led *me = &Led_inst;
    QActive_ctor(&me->super, Q_STATE_CAST(&Led_initial));
    QTimeEvt_ctorX(&me->refresh_tmr, &me->super, LED_REFRESH_SIG, 0U);
    QTimeEvt_ctorX(&me->tx_wait_tmr, &me->super, LED_TX_WAIT_SIG,  0U);
}

void Led_start(QPrioSpec const prioSpec,
    QEvt const * * const qSto,
    uint_fast16_t const qLen,
    void * const stkSto,
    uint_fast16_t const stkSize,
    void const * const name)
{
    Led *me = &Led_inst;

    QACTIVE_START(&me->super, prioSpec,
                  qSto, qLen,
                  stkSto, stkSize,
                  (void *)0);

    rt_thread_t thread = (rt_thread_t)&me->super.thread;
    if(thread != RT_NULL){
        rt_strncpy(thread->parent.name, name, RT_NAME_MAX);
    }
}

static QState Led_initial(Led *me, QEvt const * const e){
    RT_UNUSED(e);
    
    rt_memset(&me->data, 0, sizeof(me->data));
    rt_memset(&me->info, 0, sizeof(me->info));
    
    me->dirtyMask = 0U;
    me->ctrlDirty = RT_FALSE;
    
    /* 初始化亮度 */
    me->brightPct = LED_BRIGHT_DEFAULT;
    me->bright = bright_percent_to_hw(me->brightPct);
    
    surat_hw_init(me);
    
    QActive_subscribe(&me->super, PARAS_SETTING_SIG);
    
    close_all(me);
    QTimeEvt_armX(&me->refresh_tmr, LED_REFRESH_MS, LED_REFRESH_MS);
    return Q_TRAN(&Led_tx_idle);
}

static QState Led_active(Led *me, QEvt const * const e){
    switch(e->sig){
        case PARAS_SETTING_SIG: {
            ParasSettingEvt const *evt = Q_EVT_CAST(ParasSettingEvt);

            if(evt->change_flags & CFG_CHG_BRIGHT){
                uint8_t new_pct = evt->setting.bright;
                if(new_pct > 100U) new_pct = 100U;
                
                if(me->brightPct != new_pct){
                    me->brightPct = new_pct;
                    me->bright = bright_percent_to_hw(me->brightPct);
                    me->ctrlDirty = RT_TRUE;
                    tx_kick_if_idle(me);
                    LOG_D("Brightness from paras: %d%%", me->brightPct);
                }
            }
            return Q_HANDLED();
        }
        
        case LED_CTRL_SIG: {
            process_ctrl(me, Q_EVT_CAST(LedCtrlEvt));
            return Q_HANDLED();
        }

        case LED_CLOSE_SIG: {
            close_all(me);
            return Q_HANDLED();
        }

        case LED_REFRESH_SIG:
            process_refresh(me);
            tx_kick_if_idle(me);
            return Q_HANDLED();
        
        default:
            return Q_SUPER(&QHsm_top);
    }
}

static QState Led_tx_idle(Led * const me, QEvt const * const e){
    switch(e->sig){
        case Q_ENTRY_SIG:
            tx_kick_if_idle(me);
            return Q_HANDLED();

        case LED_TX_STEP_SIG:
            /* 每次只发送一个连续段 */
            if (build_one_segment(me)){
                hw_write_segment(me->dev, &me->seg);
                return Q_TRAN(&Led_tx_wait_after_data);
            }
            
            /* 没有数据段了，检查是否需要单独发送控制指令 */
            if (me->ctrlDirty == RT_TRUE) {
                hw_write_ctrl(me->dev, me->bright);
                me->ctrlDirty = RT_FALSE;
                return Q_TRAN(&Led_tx_wait_after_ctrl);
            }

            return Q_HANDLED();

        default:
            return Q_SUPER(&Led_active);
    }
}

static QState Led_tx_wait_after_data(Led * const me, QEvt const * const e){
    switch (e->sig){
        case Q_ENTRY_SIG:
            QTimeEvt_armX(&me->tx_wait_tmr, LED_DEF_HW_WAIT_MS, 0U);
            return Q_HANDLED();

        case Q_EXIT_SIG:
            QTimeEvt_disarm(&me->tx_wait_tmr);
            return Q_HANDLED();

        case LED_TX_WAIT_SIG:
            hw_write_ctrl(me->dev, me->bright);
            me->ctrlDirty = RT_FALSE;
            return Q_TRAN(&Led_tx_wait_after_ctrl);

        default:
            return Q_SUPER(&Led_active);
    }
}

static QState Led_tx_wait_after_ctrl(Led * const me, QEvt const * const e){
    switch (e->sig){
        case Q_ENTRY_SIG:
            QTimeEvt_armX(&me->tx_wait_tmr, LED_DEF_HW_WAIT_MS, 0U);
            return Q_HANDLED();

        case Q_EXIT_SIG:
            QTimeEvt_disarm(&me->tx_wait_tmr);
            return Q_HANDLED();

        case LED_TX_WAIT_SIG:
            return Q_TRAN(&Led_tx_idle);

        default:
            return Q_SUPER(&Led_active);
    }
}

static void surat_hw_init(Led *me){
    rt_err_t result;
    rt_device_t dev = rt_device_find(SOFT_UART1_NAME);
    if(dev == RT_NULL){
        LOG_W("%s not found", SOFT_UART1_NAME);
        return;
    }
    
    result = rt_device_open(dev, RT_DEVICE_FLAG_WRONLY|RT_DEVICE_FLAG_INT_RX);
    if(result != RT_EOK){
        LOG_E("open %s failed:%d", SOFT_UART1_NAME, result);
        return;
    }
    
   /* 配置串口 */
    struct serial_configure cfg = {
        BAUD_RATE_19200,  /* 波特率19200 */
        DATA_BITS_9,      /* 数据位8 */
        STOP_BITS_1,      /* 停止位1 */
        PARITY_ODD,       /* 奇校验 */
        BIT_ORDER_LSB,    /* LSB优先 */
        NRZ_NORMAL,       /* 普通模式 */
        RT_SERIAL_RB_BUFSZ,  /* 缓冲区大小 */
        0
    };
    result = rt_device_control(dev, RT_DEVICE_CTRL_CONFIG, &cfg);
    if(result != RT_EOK){
        LOG_E("control %s failed:%d", SOFT_UART1_NAME, result);
        return;
    }
    me->dev = dev;
}

static void close_all(Led *me){
    for(uint8_t i = 0; i < MATRIX_SIZE; i++){
        me->data[i] = 0x00;
    }

    me->dirtyMask = 0x0FU;
    me->ctrlDirty = RT_TRUE;

    for(uint8_t i = 0; i < LED_MAX; i++){
        me->info[i].staOn = RESET;
        me->info[i].count = 0U;
        me->info[i].onTicks = 0U;
        me->info[i].offTicks = 0U;
        me->info[i].cycleCount = 0;
    }
}

static void hw_write_segment(rt_device_t dev, TxSeg const *seg){
    if(dev == RT_NULL) return;
    uint8_t buf[MATRIX_SIZE + 1];
    buf[0] = seg->start_cmd;
    for (uint8_t i = 0U; i < seg->len; i++) {
        buf[i + 1U] = seg->data[i];
    }
    rt_device_write(dev, 0, buf, (rt_size_t)(seg->len + 1U));
}

static void hw_write_ctrl(rt_device_t dev, rt_uint8_t bright){
    if(dev == RT_NULL) return;
    uint8_t ctrl[] = DEFAULT_DISPLAY_CTRL;
    ctrl[1] |= bright;
    rt_device_write(dev, 0, ctrl, 2);
}

/**
 * @brief 判断两行地址是否连续
 */
static rt_bool_t is_cmd_contiguous(uint8_t row_a, uint8_t row_b){
    return (rt_bool_t)(row_b == (uint8_t)(row_a + 1U));
}

/**
 * @brief 从 dirty 标记构建一个连续发送段
 * @param me LED 实例
 * @return RT_TRUE: 有段需要发送; RT_FALSE: 无数据
 */
static rt_bool_t build_one_segment(Led *me){
    for(uint8_t r = 0U; r < MATRIX_SIZE; r++){
        if((me->dirtyMask & (1U << r)) == 0U){
            continue;
        }

        /* 找到第一个 dirty 行，开始构建段 */
        me->seg.start_cmd = CMD_GRx[r];
        me->seg.len = 1U;
        me->seg.data[0] = me->data[r];
        me->dirtyMask &= (uint8_t)~(1U << r);

        /* 尝试合并后续连续的 dirty 行 */
        uint8_t prev = r;
        uint8_t rr = (uint8_t)(r + 1U);
        while(rr < MATRIX_SIZE &&
              ((me->dirtyMask & (1U << rr)) != 0U) &&
              is_cmd_contiguous(prev, rr)){

            me->seg.data[me->seg.len] = me->data[rr];
            me->seg.len++;
            me->dirtyMask &= (uint8_t)~(1U << rr);
            prev = rr;
            rr++;
        }

        return RT_TRUE;
    }

    return RT_FALSE;
}

static void tx_kick_if_idle(Led *me){
    if(AO_Led == RT_NULL || AO_Led->prio == 0){
        LOG_E("Error: AO_Led not ready");
        return;
    }
    if ((me->dirtyMask != 0U) || (me->ctrlDirty == RT_TRUE)){
        static QEvt const stepEvt = { LED_TX_STEP_SIG, 0U, 0U };
        QACTIVE_POST(AO_Led, &stepEvt, (void*)0);
    }
}

static void ledSet_mem(Led *me, uint8_t chx, uint8_t sta){
    if (chx >= LED_MAX) return;

    uint8_t row = (uint8_t)(chx / MATRIX_SIZE);
    uint8_t col = (uint8_t)(chx % MATRIX_SIZE);

    if (me->info[chx].staOn == sta) return;

    if (sta == SET) {
        me->data[row] |= (uint8_t)(1U << col);
        me->info[chx].staOn = SET;
    } else {
        me->data[row] &= (uint8_t)~(1U << col);
        me->info[chx].staOn = RESET;
    }

    me->dirtyMask |= (uint8_t)(1U << row);
}

static void process_refresh(Led *me){
    for(uint8_t idx = 0; idx < LED_MAX; idx++){
        if(me->info[idx].cycleCount == 0) continue;

        uint16_t onT  = me->info[idx].onTicks;
        uint16_t offT = me->info[idx].offTicks;

        if(offT == 0U){
            ledSet_mem(me, idx, SET);
            continue;
        }
        
        if(onT == 0U){
            ledSet_mem(me, idx, RESET);
            continue;
        }

        if(me->info[idx].count < onT){
            ledSet_mem(me, idx, SET);
        } else {
            ledSet_mem(me, idx, RESET);
        }
        
        me->info[idx].count++;
        if(me->info[idx].count >= (uint16_t)(onT + offT)){
            me->info[idx].count = 0U;
        }
    }
}

static void process_ctrl(Led *me, LedCtrlEvt const * const e){
    if(e->chx >= LED_MAX) return;
    
    uint8_t chx = e->chx;
    me->info[chx].onTicks  = MS_TO_REFRESHTICKS(e->onTime_ms);
    me->info[chx].offTicks = MS_TO_REFRESHTICKS(e->offTime_ms);
    me->info[chx].count = 0U;
    
    /* 同步闪烁相位 */
    if(e->onTime_ms != 0U && e->offTime_ms != 0U){
        for(uint8_t i = 0; i < LED_MAX; i++){
            if(i != chx && me->info[i].cycleCount == -1 && me->info[i].count != 0U){
                me->info[chx].count = me->info[i].count;
                break;
            }
        }
    }
    
    me->info[chx].cycleCount = (e->onTime_ms == 0U || e->offTime_ms == 0U) ? 1 : -1;
}

/*==========================================================================*/
/* MSH 调试命令 */
/*==========================================================================*/
#define LED_USING_MSH
#if defined(FINSH_USING_MSH) && defined(LED_USING_MSH)

static const char led_name_tbl[LED_MAX][5] = {
    "PWR", "ETH", "SP1", "SP2", "RUN", "NET", "LOAD", "SP3",
    "ERR", "FIRE", "ACT", "MANT", "C6A", "CBMS", "CDET", "REQ",
};

static int Led_findByName(const char *name) {
    for (int i = 0; i < LED_MAX; i++) {
        if (rt_strcasecmp(name, led_name_tbl[i]) == 0) return i;
    }
    int num = atoi(name);
    return (num >= 0 && num < LED_MAX) ? num : -1;
}

static char Led_stateChar(Led_info *info) {
    if (info->cycleCount == 0) return info->staOn ? '+' : '.';
    if (info->onTicks == 0U)   return '.';
    if (info->offTicks == 0U)  return '*';
    return info->staOn ? '#' : 'o';
}

#define LED_LINE "      +--------+--------+--------+--------+\n"

static void Led_cmdStatus(void) {
    Led *me = &Led_inst;
    
    rt_kprintf("\n[LED] Bright:%d%% HW:0x%02X Dirty:0x%02X\n",
               me->brightPct, me->bright, me->dirtyMask);
    rt_kprintf("        C0       C1       C2       C3      RAW\n" LED_LINE);
    
    for (int r = 0; r < MATRIX_SIZE; r++) {
        /* 第1行: 名称+状态 */
        rt_kprintf("  R%d  |", r);
        for (int c = 0; c < MATRIX_SIZE; c++) {
            int i = r * MATRIX_SIZE + c;
            rt_kprintf(" %-4s%c |", led_name_tbl[i], Led_stateChar(&me->info[i]));
        }
        rt_kprintf(" 0x%02X\n      |", me->data[r]);
        
        /* 第2行: ticks */
        for (int c = 0; c < MATRIX_SIZE; c++) {
            Led_info *p = &me->info[r * MATRIX_SIZE + c];
            if (p->cycleCount && (p->onTicks || p->offTicks))
                rt_kprintf("%3u/%-3u |", (unsigned)p->onTicks, (unsigned)p->offTicks);
            else
                rt_kprintf("   --   |");
        }
        rt_kprintf("\n" LED_LINE);
    }
    rt_kprintf("*=ON .=OFF #=blink(on) o=blink(off) ref=%dms\n", LED_REFRESH_MS);
}

static void Led_cmdSet(int argc, char **argv) {
    if (argc < 5) {
        rt_kprintf("Usage: led set <ch> <on_ms> <off_ms>\n");
        return;
    }
    int ch = Led_findByName(argv[2]);
    if (ch < 0) { rt_kprintf("Bad ch:%s\n", argv[2]); return; }
    
    LedCtrlEvt *evt = Q_NEW(LedCtrlEvt, LED_CTRL_SIG);
    if (evt) {
        evt->chx = (uint8_t)ch;
        evt->onTime_ms = (uint16_t)atoi(argv[3]);
        evt->offTime_ms = (uint16_t)atoi(argv[4]);
        QACTIVE_POST(AO_Led, &evt->super, RT_NULL);
        rt_kprintf("%s:%u/%u\n", led_name_tbl[ch], evt->onTime_ms, evt->offTime_ms);
    }
}

static void Led_cmdBright(int argc, char **argv) {
    Led *me = &Led_inst;
    if (argc < 3) {
        rt_kprintf("Bright:%d%%\n", me->brightPct);
        return;
    }
    if (AO_Paras == RT_NULL || AO_Paras->prio == 0) {
        rt_kprintf("Paras not ready\n");
        return;
    }
    if (!Paras_check_legacy_edit())
        return;
    int val = atoi(argv[2]);
    if (val < 0) val = 0; if (val > 100) val = 100;
    
    ParasSetEvt *evt = Q_NEW(ParasSetEvt, PARAS_SET_REQ_SIG);
    if (evt) {
        evt->setting.bright = (uint8_t)val;
        evt->change_flags = CFG_CHG_BRIGHT;
        evt->reply_to = RT_NULL;
        QACTIVE_POST(AO_Paras, &evt->super, RT_NULL);
        rt_kprintf("Posted bright=%d%% (apply/save not confirmed)\n", val);
    }
}

static void led(int argc, char **argv) {
    if (argc < 2) { Led_cmdStatus(); return; }
    
    const char *cmd = argv[1];
    if (rt_strcmp(cmd, "set") == 0)    Led_cmdSet(argc, argv);
    else if (rt_strcmp(cmd, "bright") == 0) Led_cmdBright(argc, argv);
    else if (rt_strcmp(cmd, "help") == 0 || rt_strcmp(cmd, "?") == 0) {
        rt_kprintf("led            - show matrix\n"
                   "led set <ch> <on> <off> - set ms\n"
                   "led bright [0-100]      - bright\n"
                   "ch: 0-15 or PWR ETH SP1...\n");
    }
    else rt_kprintf("Unknown:%s\n", cmd);
}
MSH_CMD_EXPORT(led, LED <help>);

#endif
