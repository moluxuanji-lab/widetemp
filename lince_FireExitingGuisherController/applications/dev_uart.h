/*
 * Copyright (c) 2024 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2024-12-06     moluxuanji   	1.0.0			first version
 */
 
#ifndef __DEV_UART_H
#define __DEV_UART_H

#define SOFT_UART1_TX_PIN   104
#define SOFT_UART1_RX_PIN   105
#define SOFT_UART1_NAME     "suart1"
#ifndef SOFT_UART1_CONFIG
#define SOFT_UART1_CONFIG                                           \
    {                                                               \
        .name = SOFT_UART1_NAME,                                    \
        .tx_pin = SOFT_UART1_TX_PIN,                                \
        .rx_pin = SOFT_UART1_RX_PIN,                                \
    }
#endif /* SOFT_UART1_CONFIG */

/* 软件串口配置结构体 */
struct soft_uart_config {
    char *name;             /* 模拟串口设备名称 */
    rt_base_t tx_pin;       /* 发送引脚 */
    rt_base_t rx_pin;       /* 接收引脚 */
};

/* 软件串口设备结构体 */
struct soft_uart {
    struct soft_uart_config *config;    /* 配置参数 */
    rt_uint32_t timeout;                /* 超时时间 */
    
    /* 接收相关 */
    rt_tick_t start_tick;          /* 起始位时间戳 */
    rt_uint8_t recv_buf;           /* 接收缓冲区 */
    rt_uint8_t recv_pos;           /* 接收位置计数器 */
    rt_uint8_t is_receiving;       /* 接收状态标志 */
    
    struct rt_serial_device serial;  /* 继承自标准串口设备 */
};

int rt_soft_uart_init(void);

#endif
