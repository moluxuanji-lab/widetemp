/*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef __LED_H
#define __LED_H

typedef enum {
    POWER_LED = 0,        /**< 电源灯 */
    ETH_LED,              /**< 以太网灯 */
    SPARE1_LED,           /**< 备用绿 */
    SPARE2_LED,           /**< 备用绿 */
    RUN_LED,              /**< 运行灯 */
    NET_LED,              /**< 网络灯 */
    LOAD_LED,             /**< 下载灯 */
    SPARE3_LED,           /**< 备用黄 */
    ERR_LED,              /**< 故障灯 */
    FIRE_LED,             /**< 火警灯 */
    ACT_LED,              /**< 灭火灯 */
    MAINTAIN_LED,         /**< 维护灯 */
    CON6A_LED,            /**< 通信6A灯 */
    CONBMS_LED,           /**< 通信BMS灯 */
    CONDETECT_LED,        /**< 通信探测器 */
    REQ_LED,              /**< 支援灯 */
    LED_MAX               /**< LED总数 */
}LedChannel;

/* 亮度等级定义 (0-100%) */
#define LED_BRIGHT_MIN      0       /**< 最小亮度 0% */
#define LED_BRIGHT_MAX      100     /**< 最大亮度 100% */
#define LED_BRIGHT_DEFAULT  7       /**< 默认亮度 7% (对应 GR1) */

/* 保留原始宏供高级用户使用 */
#define LED_GR_DUTY0    0x00
#define LED_GR_DUTY1    0x80
#define LED_GR_DUTY2    0x40
#define LED_GR_DUTY3    0xC0
#define LED_GR_DUTY4    0x20
#define LED_GR_DUTY5    0xA0
#define LED_GR_DUTY6    0x60
#define LED_GR_DUTY7    0xE0
#define LED_GR_DUTY8    0x10
#define LED_GR_DUTY9    0x90
#define LED_GR_DUTY10   0x50
#define LED_GR_DUTY11   0xD0
#define LED_GR_DUTY12   0x30
#define LED_GR_DUTY13   0xB0
#define LED_GR_DUTY14   0x70
#define LED_GR_DUTY15   0xF0

#define LED_SG_DUTY0    0x00
#define LED_SG_DUTY1    0x08
#define LED_SG_DUTY2    0x04
#define LED_SG_DUTY3    0x0C
#define LED_SG_DUTY4    0x02
#define LED_SG_DUTY5    0x0A
#define LED_SG_DUTY6    0x06
#define LED_SG_DUTY7    0x0E

extern QActive * const AO_Led;

void Led_ctor(void);
void Led_start(QPrioSpec const prioSpec,
    QEvt const * * const qSto,
    uint_fast16_t const qLen,
    void * const stkSto,
    uint_fast16_t const stkSize,
    void const * const name);
    

#endif
