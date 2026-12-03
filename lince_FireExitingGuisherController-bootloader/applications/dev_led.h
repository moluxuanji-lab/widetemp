/*
 * Copyright (c) 2025 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2025-04-17     moluxuanji   	1.0.0		first version
 */

#ifndef _DEV_LED_H
#define _DEV_LED_H

#include <board.h>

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
    SPARE4_LED,           /**< 备用红 */
    LED_MAX               /**< LED总数 */
}LedChannel;

void dev_led_init(void);
void dev_led_open(rt_uint8_t chx);
void dev_led_close(rt_uint8_t chx);

#endif
