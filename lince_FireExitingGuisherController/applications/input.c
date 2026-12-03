/*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author        Version     Notes
 * 2026-01-12     moluxuanji    1.0.0       first version
 */

#include <rtdevice.h>
#include <board.h>
#include "qpc.h"
#include "input.h"
#include "config.h"
#include "signals.h"
#include "events.h"

Q_DEFINE_THIS_FILE

#define DBG_TAG     "input"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>

enum{
    ACT1,                       /* 钢瓶1动作反馈 */
    PRESSURE1,                  /* 钢瓶1低压反馈 */
    ACT2,                       /* 钢瓶2动作反馈 */
    PRESSURE2,                  /* 钢瓶2低压反馈 */
    
    BUTTON_START,
    BUTTON_1 = BUTTON_START,    /* 按钮1 */
    BUTTON_NUM,                 /* 按钮总数 */
    
    CHAN_MAX = BUTTON_NUM
};

typedef enum
{
    BTN_STATE_UP = 0,
    BTN_STATE_DOWN,
    BTN_STATE_LONG,
    BTN_STATE_SKIP = 0xff,
}BTN_STATE;

#define BUTTON_COUNT            (BUTTON_NUM - BUTTON_START)
#define BTN_CONTINUE_LONG_COUNT
#define BTN_MULTICLICK_LONG_EVT
#define MULTICLICK_STATE_AUTO_RESET

#define DOWN_CODE_NAME(NAME)    NAME##_DOWN_CODE
#define UP_CODE_NAME(NAME)      NAME##_UP_CODE
#define LONG_CODE_NAME(NAME)    NAME##_LONG_CODE
#define DOWN_CODES_NAME(NAME)   NAME##_DOWN_CODES

enum{
    UP_CODE_NAME(btn1)        = 0x100,
    LONG_CODE_NAME(btn1)      = 0x102,
};

static const rt_uint16_t DOWN_CODES_NAME(btn1)[5] = {0x101, 0x111, 0x121, 0x131, 0x141};

typedef struct{
    rt_uint16_t             filter_count;
    rt_uint16_t             long_count;
    rt_uint16_t             repeat_count;
    rt_uint16_t             multiclick_count;
    rt_uint8_t              multiclick_state;
    rt_uint8_t              state;
} Button;

typedef struct{
    rt_uint8_t              filter_count;
    rt_uint8_t              state;
} Chan;

typedef struct{
    const rt_uint16_t       *btn_down_code;
    rt_uint16_t             filter_time;
    rt_uint16_t             repeat_time;
    rt_uint16_t             long_time;
    rt_uint16_t             multiclick_time;
    rt_uint16_t             btn_up_code;
    rt_uint16_t             btn_long_code;
    rt_uint8_t              max_multiclick_state;
} Button_info;

typedef struct{
    rt_base_t pin;
    rt_uint8_t mode;
    rt_uint8_t polarity;
    rt_uint16_t filter_time;
} Chan_pincfg;

typedef struct{
    QActive super;
    QTimeEvt scan_tmr;
    Chan chans[CHAN_MAX];
    Button btns[BUTTON_COUNT];
    uint8_t last_fb_state;  // 上次反馈状态（4bit组合）
} Input;

static Input Input_inst;
QActive * const AO_Input = &Input_inst.super;

/*==========================================================================*/
/* 状态声明 */
/*==========================================================================*/
static QState Input_initial(Input *me, QEvt const * const e);
static QState Input_active(Input *me, QEvt const * const e);

/*==========================================================================*/
/* 私有函数声明 */
/*==========================================================================*/
static void scan_chans(Input *me);
static void scan_btns(Input *me);
static rt_uint8_t chan_read(Input *me, rt_uint8_t inx);
static void publish_chan_event(Input *me);
static void publish_btn_event(Input *me, rt_uint16_t btn_code);

static const Button_info btn_info_table[BUTTON_COUNT] = {
    {DOWN_CODES_NAME(btn1), 3, 0, 300, 75, UP_CODE_NAME(btn1), LONG_CODE_NAME(btn1), 4}
};

static const Chan_pincfg chan_cfg_table[CHAN_MAX] = {
    [ACT1]      = {GET_PIN(E,4),   PIN_MODE_INPUT, RT_FALSE, 50},
    [PRESSURE1] = {GET_PIN(F,7),   PIN_MODE_INPUT, RT_FALSE, 50},
    [ACT2]      = {GET_PIN(E,3),   PIN_MODE_INPUT, RT_FALSE, 10},
    [PRESSURE2] = {GET_PIN(F,6),   PIN_MODE_INPUT, RT_FALSE, 50},
    [BUTTON_1]  = {GET_PIN(F,10),  PIN_MODE_INPUT, RT_FALSE, 0 },
};

/*==========================================================================*/
/* 构造函数 */
/*==========================================================================*/
void Input_ctor(void){
    Input *me = &Input_inst;
    QActive_ctor(&me->super, Q_STATE_CAST(&Input_initial));
    
    QTimeEvt_ctorX(&me->scan_tmr, &me->super, INPUT_SCAN_SIG, 0U);
}

void Input_start(QPrioSpec const prioSpec,
    QEvt const * * const qSto,
    uint_fast16_t const qLen,
    void * const stkSto,
    uint_fast16_t const stkSize,
    void const * const name)
{
    Input *me = &Input_inst;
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
static QState Input_initial(Input *me, QEvt const * const e){
    RT_UNUSED(e);
    
    for(rt_uint8_t idx = 0; idx < CHAN_MAX; idx++){
        rt_pin_mode(chan_cfg_table[idx].pin, chan_cfg_table[idx].mode);
        me->chans[idx].state = !chan_cfg_table[idx].polarity;
        me->chans[idx].filter_count = chan_cfg_table[idx].filter_time;
    }

    rt_memset(me->btns, 0, sizeof(me->btns));
    
    me->last_fb_state = 0xFF;
    
    return Q_TRAN(&Input_active);
}

/*==========================================================================*/
/* 活动状态 - 循环扫描 */
/*==========================================================================*/
static QState Input_active(Input *me, QEvt const * const e){
    QState status;
    
    switch (e->sig){
        case Q_ENTRY_SIG: {
            QTimeEvt_armX(&me->scan_tmr,
                         INPUT_DEF_SCAN_MS,
                         INPUT_DEF_SCAN_MS);
            status = Q_HANDLED();
            break;
        }
        
        case Q_EXIT_SIG: {
            QTimeEvt_disarm(&me->scan_tmr);
            status = Q_HANDLED();
            break;
        }
        
        case INPUT_SCAN_SIG: {
            scan_chans(me);
            scan_btns(me);
            status = Q_HANDLED();
            break;
        }
        
        default: {
            status = Q_SUPER(&QHsm_top);
            break;
        }
    }
    return status;
}

static void publish_chan_event(Input *me){
    uint8_t act1 = chan_read(me, ACT1);
    uint8_t prs1 = chan_read(me, PRESSURE1);
    uint8_t act2 = chan_read(me, ACT2);
    uint8_t prs2 = chan_read(me, PRESSURE2);
    
    uint8_t state = (act1 << 3) | (prs1 << 2) | (act2 << 1) | prs2;

    if(state != me->last_fb_state){
        if(me->last_fb_state == 0xFF){
            LOG_I("init:act1=%d prs1=%d act2=%d prs2=%d", act1, prs1, act2, prs2);
        } else {
            uint8_t old_act1 = (me->last_fb_state >> 3) & 0x01;
            uint8_t old_prs1 = (me->last_fb_state >> 2) & 0x01;
            uint8_t old_act2 = (me->last_fb_state >> 1) & 0x01;
            uint8_t old_prs2 = (me->last_fb_state >> 0) & 0x01;
            
            if(act1 != old_act1) LOG_I("act1:%d->%d", old_act1, act1);
            if(prs1 != old_prs1) LOG_I("prs1:%d->%d", old_prs1, prs1);
            if(act2 != old_act2) LOG_I("act2:%d->%d", old_act2, act2);
            if(prs2 != old_prs2) LOG_I("prs2:%d->%d", old_prs2, prs2);
        }
        
        FeedbackEvt *evt = Q_NEW(FeedbackEvt, FB_STATE_SIG);
        if(evt != RT_NULL){
            evt->valveFb[FIRE_CH1]   = act1;
            evt->cylLowPrs[FIRE_CH1] = prs1;
            evt->valveFb[FIRE_CH2]   = act2;
            evt->cylLowPrs[FIRE_CH2] = prs2;
            me->last_fb_state = state;
            QACTIVE_PUBLISH(&evt->super, &me->super);
        }
    }
}

static void publish_btn_event(Input *me, rt_uint16_t btn_code){
    LOG_D("btn_code: 0x%04X", btn_code);
    
    if(btn_code == LONG_CODE_NAME(btn1) ||
       btn_code == DOWN_CODES_NAME(btn1)[4]){
        BtnEvt *evt = Q_NEW(BtnEvt, BTN_CODE_SIG);
        if(evt != RT_NULL){
            evt->code = BUTTON_NULL;
            if(btn_code == LONG_CODE_NAME(btn1)){
                evt->code = BUTTON_LONG;
                LOG_I("btn:LONG");
            } else if(btn_code == DOWN_CODES_NAME(btn1)[4]){
                evt->code = BUTTON_MUIL;
                LOG_I("btn:5-CLICK");
            }
            QACTIVE_PUBLISH(&evt->super, &me->super);
        }
    }
}

static void scan_chans(Input *me){
    rt_uint8_t sta;
    
    for(rt_uint8_t idx = 0; idx < CHAN_MAX; idx++){
        sta = rt_pin_read(chan_cfg_table[idx].pin);
        if(sta != me->chans[idx].state){
            if(me->chans[idx].filter_count > 0){
                me->chans[idx].filter_count--;
            }
            else{
                me->chans[idx].state = sta;
                me->chans[idx].filter_count = chan_cfg_table[idx].filter_time;
            }
        }
        else{
            me->chans[idx].filter_count = chan_cfg_table[idx].filter_time;
        }
    }
    
    publish_chan_event(me);
}

static void scan_btns(Input *me){
    rt_uint8_t btn_state;
    
    for(rt_uint8_t idx = 0; idx < BUTTON_COUNT; idx++){
        btn_state = chan_read(me, idx + BUTTON_START);
        if(RT_TRUE == btn_state){
            if(me->btns[idx].filter_count >= btn_info_table[idx].filter_time * 2){
#ifdef BTN_CONTINUE_LONG_COUNT
#ifdef BTN_MULTICLICK_LONG_EVT
                if (me->btns[idx].state == BTN_STATE_LONG)
                {
                    if (me->btns[idx].repeat_count > 0)
                    {
                        me->btns[idx].repeat_count++;
                        if (me->btns[idx].repeat_count > btn_info_table[idx].repeat_time)
                        {
                            me->btns[idx].repeat_count = 1;
                            publish_btn_event(me, btn_info_table[idx].btn_down_code[me->btns[idx].multiclick_state]);
                        }
                    }
                }
                else if (me->btns[idx].state == BTN_STATE_DOWN)
                {
                    if (me->btns[idx].long_count > 0)
                    {
                        if (me->btns[idx].long_count <= btn_info_table[idx].long_time)
                        {
                            me->btns[idx].long_count++;
                            if (me->btns[idx].long_count > btn_info_table[idx].long_time)
                            {
                                if ((btn_info_table[idx].repeat_time > 0) && (btn_info_table[idx].btn_down_code[me->btns[idx].multiclick_state] != 0))
                                {
                                    me->btns[idx].repeat_count = 1;
                                }
                                else
                                {
                                    me->btns[idx].repeat_count = 0;
                                }
                                publish_btn_event(me, btn_info_table[idx].btn_long_code);
                                me->btns[idx].state = BTN_STATE_LONG;
                            }
                        }
                    }
                }
#else
                if (me->btns[idx].state == BTN_STATE_LONG)
                {
                    if (me->btns[idx].repeat_count > 0)
                    {
                        me->btns[idx].repeat_count++;
                        if (me->btns[idx].repeat_count > btn_info_table[idx].repeat_time)
                        {
                            me->btns[idx].repeat_count = 1;
                            publish_btn_event(me, btn_info_table[idx].btn_down_code[0]);
                        }
                    }
                }
                else if (me->btns[idx].state == BTN_STATE_DOWN)
                {
                    if (me->btns[idx].multiclick_state == 0)
                    {
                        if (me->btns[idx].long_count > 0)
                        {
                            if (me->btns[idx].long_count <= btn_info_table[idx].long_time)
                            {
                                me->btns[idx].long_count++;
                                if (me->btns[idx].long_count > btn_info_table[idx].long_time)
                                {
                                    if ((btn_info_table[idx].repeat_time > 0) && (btn_info_table[idx].btn_down_code[0] != 0))
                                    {
                                        me->btns[idx].repeat_count = 1;
                                    }
                                    else
                                    {
                                        me->btns[idx].repeat_count = 0;
                                    }
                                    publish_btn_event(me, btn_info_table[idx].btn_long_code);
                                    me->btns[idx].state = BTN_STATE_LONG;
                                }
                            }
                        }
                    }
                }
#endif  /* BTN_MULTICLICK_LONG_EVT */
#else
                if (me->btns[idx].state == BTN_STATE_LONG)
                {
                    /* we don't support repeat event here.*/
                }
                else if (me->btns[idx].state == BTN_STATE_DOWN)
                {
                    if (me->btns[idx].long_count > 0)
                    {
                        if (me->btns[idx].long_count <= btn_info_table[idx].long_time)
                        {
                            me->btns[idx].long_count++;
                            if (me->btns[idx].long_count > btn_info_table[idx].long_time)
                            {
                                if (me->btns[idx].multiclick_state == 0)
                                {
                                    publish_btn_event(me, btn_info_table[idx].btn_long_code);
                                }
                                me->btns[idx].state = BTN_STATE_LONG;
                            }
                        }
                    }
                }
#endif  /* BTN_CONTINUE_LONG_COUNT */
                else
                {
                    if ((btn_info_table[idx].long_time > 0) && (btn_info_table[idx].btn_long_code != 0))
                    {
                        me->btns[idx].long_count = 1;
                    }
                    else
                    {
                        me->btns[idx].long_count = 0;
                    }
                    if (btn_info_table[idx].btn_down_code[me->btns[idx].multiclick_state] > 0)
                    {
                        publish_btn_event(me, btn_info_table[idx].btn_down_code[me->btns[idx].multiclick_state]);
                    }
                    me->btns[idx].state = BTN_STATE_DOWN;
                }
            }
            else if(me->btns[idx].filter_count >= btn_info_table[idx].filter_time){
                me->btns[idx].filter_count++;
            }
            else{
                me->btns[idx].filter_count = btn_info_table[idx].filter_time;
            }
        }
        else if(RT_FALSE == btn_state){
            if(me->btns[idx].filter_count == 0){
                if (me->btns[idx].state != BTN_STATE_UP)
                {
#ifdef MULTICLICK_STATE_AUTO_RESET
                    if ((btn_info_table[idx].multiclick_time != 0)
                            && (me->btns[idx].multiclick_state < btn_info_table[idx].max_multiclick_state)
#ifndef BTN_CONTINUE_LONG_COUNT
                            && (me->btns[idx].state == BTN_STATE_DOWN)
#endif
                       )
                    {
                        me->btns[idx].multiclick_state++;
                        me->btns[idx].multiclick_count = 0;
                    }
#else
                    if ((btn_info_table[idx].multiclick_time != 0)
#ifndef BTN_CONTINUE_LONG_COUNT
                            && (me->btns[idx].state == BTN_STATE_DOWN)
#endif
                       )
                    {
                        if (me->btns[idx].multiclick_state < btn_info_table[idx].max_multiclick_state)
                        {
                            me->btns[idx].multiclick_state++;
                        }
                        me->btns[idx].multiclick_count = 0;
                    }
#endif
                    else
                    {
                        me->btns[idx].multiclick_state = 0;
                    }
                    if (btn_info_table[idx].btn_up_code > 0)
                    {
                        publish_btn_event(me, btn_info_table[idx].btn_up_code);
                    }
                    me->btns[idx].state = BTN_STATE_UP;
                }
                else
                {
                    if (me->btns[idx].multiclick_state != 0)
                    {
                        me->btns[idx].multiclick_count++;
                        if (me->btns[idx].multiclick_count >= btn_info_table[idx].multiclick_time)
                        {
                            me->btns[idx].multiclick_state = 0;
                        }
                    }
                }
            }
            else{
                if (me->btns[idx].filter_count > btn_info_table[idx].filter_time)
                {
                    me->btns[idx].filter_count = btn_info_table[idx].filter_time;
                }
                else if (me->btns[idx].filter_count != 0)
                {
                    me->btns[idx].filter_count--;
                }
            }
        }
    }
}

static rt_uint8_t chan_read(Input *me, rt_uint8_t inx){
    RT_ASSERT(inx < CHAN_MAX);
    
    return chan_cfg_table[inx].polarity == me->chans[inx].state;
}

/*==========================================================================*/
/* MSH 调试命令 */
/*==========================================================================*/
#define INPUT_USING_MSH
#if defined(FINSH_USING_MSH) && defined(INPUT_USING_MSH)
#include <stdlib.h>

static const char* const chan_name[] = {"ACT1", "PRS1", "ACT2", "PRS2", "BTN1"};

static void input(int argc, char **argv) {
    Input *me = &Input_inst;
    
    if (argc >= 2) {
        /* btn - 模拟按钮事件 */
        if (rt_strcmp(argv[1], "btn") == 0) {
            if (argc < 3) {
                rt_kprintf("Usage: input btn <long|1-5>\n");
                return;
            }
            rt_uint16_t code = 0;
            if (rt_strcmp(argv[2], "long") == 0) {
                code = LONG_CODE_NAME(btn1);
            } else {
                int n = atoi(argv[2]);
                if (n >= 1 && n <= 5) {
                    code = DOWN_CODES_NAME(btn1)[n - 1];
                } else {
                    rt_kprintf("Invalid: %s (1-5 or long)\n", argv[2]);
                    return;
                }
            }
            publish_btn_event(me, code);
            rt_kprintf("Sim btn: 0x%04X\n", code);
            return;
        }
        
        /* help */
        if (rt_strcmp(argv[1], "help") == 0 || rt_strcmp(argv[1], "?") == 0) {
            rt_kprintf("input           - show status\n");
            rt_kprintf("input btn <x>   - sim btn (long|1-5)\n");
            return;
        }
        
        rt_kprintf("Unknown: %s\n", argv[1]);
        return;
    }
    
    /* 默认：显示状态 */
    rt_kprintf("\n[Input] Channels\n");
    rt_kprintf(" CH  Name  Raw  Logic  Filter\n");
    rt_kprintf(" --  ----  ---  -----  ------\n");
    for (int i = 0; i < CHAN_MAX; i++) {
        rt_kprintf(" %2d  %-4s   %d     %d     %3u\n",
                   i, chan_name[i],
                   rt_pin_read(chan_cfg_table[i].pin),
                   chan_read(me, i),
                   (unsigned)me->chans[i].filter_count);
    }
    rt_kprintf("\n");
}
MSH_CMD_EXPORT(input, Input module <help>);

#endif /* FINSH_USING_MSH && INPUT_USING_MSH */
