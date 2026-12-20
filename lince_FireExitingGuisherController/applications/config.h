/*
 * Copyright (c) 2025 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author        Version     Notes
 * 2026-01-12     moluxuanji    1.0.0       first version
 * 
 * 系统配置文件
 * 定义各模块的默认配置参数，可通过 -D 编译选项覆盖
 */

#ifndef __CONFIG_H
#define __CONFIG_H

/* 通用类型定义 */
typedef uint8_t ml_bool;            /* 布尔类型 */
typedef uint8_t ml_enum;            /* 枚举类型 */

/* 软件版本号：格式 VVMMPP（V=主版本, M=次版本, P=补丁）*/
#define SOFT_VERSION                    100U

/* ======================== INPUT 输入模块配置 ======================== */
#ifndef INPUT_DEF_QUEUE_SIZE
#define INPUT_DEF_QUEUE_SIZE            16U         /* 事件队列大小 */
#endif

#ifndef INPUT_DEF_STACK_SIZE
#define INPUT_DEF_STACK_SIZE            1024U       /* 线程栈大小（字节）*/
#endif

#ifndef INPUT_DEF_PRIORITY
#define INPUT_DEF_PRIORITY              19U         /* 线程优先级（数值越小优先级越高）*/
#endif

#ifndef INPUT_DEF_SCAN_MS
#define INPUT_DEF_SCAN_MS               10U         /* 输入扫描周期（ms）*/
#endif

/* ======================== LED 显示模块配置 ======================== */
#ifndef LED_DEF_QUEUE_SIZE
#define LED_DEF_QUEUE_SIZE              16U         /* 事件队列大小 */
#endif

#ifndef LED_DEF_STACK_SIZE
#define LED_DEF_STACK_SIZE              1024U       /* 线程栈大小（字节）*/
#endif

#ifndef LED_DEF_PRIORITY
#define LED_DEF_PRIORITY                18U         /* 线程优先级 */
#endif

#ifndef LED_REFRESH_MS
#define LED_REFRESH_MS                  50U         /* LED 刷新周期（ms）*/
#endif

#ifndef LED_DEF_HW_WAIT_MS
#define LED_DEF_HW_WAIT_MS              3U          /* 595 锁存等待时间（ms）*/
#endif

/* ======================== CAN 总线模块配置 ======================== */
#ifndef CAN_DEF_STACK_SIZE
#define CAN_DEF_STACK_SIZE              1024U       /* 线程栈大小（字节）*/
#endif

#ifndef CAN_DEF_PRIORITY
#define CAN_DEF_PRIORITY                17U         /* 线程优先级 */
#endif

#ifndef CAN_DEF_QUEUE_SIZE
#define CAN_DEF_QUEUE_SIZE              32U         /* 事件队列大小 */
#endif

#ifndef CAN_DEF_BAUD
#define CAN_DEF_BAUD                    (CAN250kBaud) /* 默认波特率 250kbps */
#endif

#ifndef CAN_DEF_MODE
#define CAN_DEF_MODE                    (RT_CAN_MODE_NORMAL) /* 默认工作模式 */
#endif

#ifndef CAN_DEF_FILTER_ITEM
#define CAN_DEF_FILTER_ITEM             {                                           \
                                            {0x1000FE01, 1, 0, 0, 0xFFFFFFF0, -1,}, \
                                            {0x10FE0000, 1, 0, 1, 0x10FF0000, -1,}, \
                                        }                                           /* 默认过滤规则 */
#endif

#ifndef CAN_DEF_FILTER_MAX
#define CAN_DEF_FILTER_MAX              28U         /* 最大过滤表条目数 */
#endif

/* ======================== DETECTOR 探测器模块配置 ======================== */
#ifndef DETECTOR_DEF_NUM
#define DETECTOR_DEF_NUM                8U          /* 探测器数量 */
#endif

#ifndef DETECTOR_DEF_STACK_SIZE
#define DETECTOR_DEF_STACK_SIZE         1024U       /* 线程栈大小（字节）*/
#endif

#ifndef DETECTOR_DEF_QUEUE_SIZE
#define DETECTOR_DEF_QUEUE_SIZE         16U         /* 事件队列大小 */
#endif

#ifndef DETECTOR_DEF_PRIORITY
#define DETECTOR_DEF_PRIORITY           16U         /* 线程优先级 */
#endif

#ifndef DETECTOR_REQ_INTERVAL_MS
#define DETECTOR_REQ_INTERVAL_MS        100U        /* 轮询请求间隔（ms）*/
#endif

#ifndef DETECTOR_CHECK_STATUS_MS
#define DETECTOR_CHECK_STATUS_MS        500U        /* 状态检查周期（ms）*/
#endif

/* ======================== BMS 电池管理系统模块配置 ======================== */

#ifndef BMS_OFFLINE_TIMEOUT_MS
#define BMS_OFFLINE_TIMEOUT_MS          1500        /* BMS接收超时时间 */
#endif

#ifndef BMS_PACK_VALID_MAX_TEMP
#define BMS_PACK_VALID_MAX_TEMP         200U        /* 电池包有效温度最大值 */
#endif

#ifndef BMS_DEF_STACK_SIZE
#define BMS_DEF_STACK_SIZE              1024U       /* 线程栈大小（字节）*/
#endif

#ifndef BMS_DEF_QUEUE_SIZE
#define BMS_DEF_QUEUE_SIZE              16U         /* 事件队列大小 */
#endif

#ifndef BMS_DEF_PRIORITY
#define BMS_DEF_PRIORITY                15U         /* 线程优先级 */
#endif

#ifndef BMS_INIT_MS
#define BMS_INIT_MS                     10000U      /* 初始化时间（ms）*/
#endif

#ifndef BMS_REQ_INTERVAL_MS
#define BMS_REQ_INTERVAL_MS             200U        /* 轮询请求间隔（ms）*/
#endif

#ifndef BMS_CHECK_STATUS_MS
#define BMS_CHECK_STATUS_MS             500U        /* 状态检查周期（ms）*/
#endif

/* ======================== FIRE 灭火控制模块配置 ======================== */
#ifndef FIRECTRL_DEF_STACK_SIZE
#define FIRECTRL_DEF_STACK_SIZE         2048U       /* 线程栈大小（字节）*/
#endif

#ifndef FIRECTRL_DEF_QUEUE_SIZE
#define FIRECTRL_DEF_QUEUE_SIZE         32U         /* 事件队列大小 */
#endif

#ifndef FIRECTRL_DEF_PRIORITY
#define FIRECTRL_DEF_PRIORITY           14U         /* 线程优先级 */
#endif

/* --- 火警阈值配置 --- */
#ifndef FIRE_SMOKE_THRESH
#define FIRE_SMOKE_THRESH               300U        /* 烟感预警阈值 */
#endif

#ifndef FIRE_LEVEL1_THRESH
#define FIRE_LEVEL1_THRESH              80U         /* L1 火警温度阈值（℃）*/
#endif

#ifndef FIRE_LEVEL2_THRESH
#define FIRE_LEVEL2_THRESH              120U        /* L2 火警温度阈值（℃）*/
#endif

/* --- 火警定时配置 --- */
#ifndef FIRE_LEVEL1_TIME
#define FIRE_LEVEL1_TIME                10000U      /* L1 火警确认时间（ms）*/
#endif

#ifndef FIRE_LEVEL2_TIME
#define FIRE_LEVEL2_TIME                10000U      /* L2 火警确认时间（ms）*/
#endif

#ifndef FIRE_LEVEL1_ACTION_TIME
#define FIRE_LEVEL1_ACTION_TIME         30000U      /* L1 动作超时时间（ms）*/
#endif

#ifndef FIRE_LEVEL2_ACTION_TIME
#define FIRE_LEVEL2_ACTION_TIME         60000U      /* L2 动作超时时间（ms）*/
#endif

#ifndef FIRE_LEVEL1_RETRY
#define FIRE_LEVEL1_RETRY               30U         /* L1 动作重试次数 */
#endif

#ifndef FIRE_LEVEL2_RETRY
#define FIRE_LEVEL2_RETRY               180U        /* L2 动作重试次数 */
#endif

#ifndef FIRE_FEEDBACK_TIME
#define FIRE_FEEDBACK_TIME              3000U       /* 阀门反馈超时时间（ms）*/
#endif

#ifndef FIRE_RETRY_TIME
#define FIRE_RETRY_TIME                 1000U       /* 重试间隔时间（ms）*/
#endif

/* --- 火警动作目标配置 --- */
#ifndef FIRE_DELAY_TIME
#define FIRE_DELAY_TIME                 0           /* 火警延时（ms），0=无延时 */
#endif

#ifndef FIRE_L1_TARGET_LEVEL
#define FIRE_L1_TARGET_LEVEL            LEVEL_LOW   /* L1 目标液位 */
#endif

#ifndef FIRE_L2_TARGET_LEVEL
#define FIRE_L2_TARGET_LEVEL            LEVEL_EMPTY /* L2 目标液位 */
#endif

/* ======================== STATUS 状态管理模块配置 ======================== */
#ifndef STATUS_DEF_QUEUE_SIZE
#define STATUS_DEF_QUEUE_SIZE           16U         /* 事件队列大小 */
#endif

#ifndef STATUS_DEF_STACK_SIZE
#define STATUS_DEF_STACK_SIZE           1024U       /* 线程栈大小（字节）*/
#endif

#ifndef STATUS_DEF_PRIORITY
#define STATUS_DEF_PRIORITY             13U         /* 线程优先级 */
#endif

/* ======================== LOG 日志模块配置 ======================== */
/* --- 日志存储 --- */
#ifndef LOGSTORE_DEF_STACK_SIZE
#define LOGSTORE_DEF_STACK_SIZE         2048U       /* 存储线程栈大小（字节）*/
#endif

#ifndef LOGSTORE_DEF_QUEUE_SIZE
#define LOGSTORE_DEF_QUEUE_SIZE         16U         /* 存储事件队列大小 */
#endif

#ifndef LOGSTORE_DEF_PRIORITY
#define LOGSTORE_DEF_PRIORITY           12U         /* 存储线程优先级 */
#endif

#ifndef LOG_DEF_STORE_MS
#define LOG_DEF_STORE_MS                1000U       /* 日志记录周期（ms）*/
#endif

/* --- 日志导出 --- */
#ifndef LOGXFER_DEF_STACK_SIZE
#define LOGXFER_DEF_STACK_SIZE          2048U       /* 导出线程栈大小（字节）*/
#endif

#ifndef LOGXFER_DEF_QUEUE_SIZE
#define LOGXFER_DEF_QUEUE_SIZE          16U         /* 导出事件队列大小 */
#endif

#ifndef LOGXFER_DEF_PRIORITY
#define LOGXFER_DEF_PRIORITY            11U         /* 导出线程优先级 */
#endif

#ifndef LOG_COPY_BUF_SIZE
#define LOG_COPY_BUF_SIZE               1024U       /* 日志拷贝缓冲区大小（字节）*/
#endif

/* --- RTC 时钟 --- */
#ifndef RTC_DEF_UNIX_TS
#define RTC_DEF_UNIX_TS                 1767196800UL /* 默认时间戳（2026-01-01 00:00:00 UTC）*/
#endif

#ifndef RTC_SYNC_THRESHOLD
#define RTC_SYNC_THRESHOLD              5U          /* RTC 同步阈值（秒）*/
#endif

/* --- USB --- */
#ifndef USB_POLL_MS
#define USB_POLL_MS                     1000U       /* USB 轮询周期（ms）*/
#endif

/* ======================== PARAS 参数管理模块配置 ======================== */
#ifndef PARAS_DEF_STACK_SIZE
#define PARAS_DEF_STACK_SIZE            1024U       /* 线程栈大小（字节）*/
#endif

#ifndef PARAS_DEF_QUEUE_SIZE
#define PARAS_DEF_QUEUE_SIZE            16U         /* 事件队列大小 */
#endif

#ifndef PARAS_DEF_PRIORITY
#define PARAS_DEF_PRIORITY              9U          /* 线程优先级 */
#endif

/* Run pflash and Modbus at the same priority. Round-robin scheduling keeps
 * status reads responsive during FlashDB writes, below the control AOs. */
#ifndef FLASH_MODBUS_THREAD_PRIORITY
#define FLASH_MODBUS_THREAD_PRIORITY    25U
#endif

#ifndef PARAS_DEF_TICK_MS
#define PARAS_DEF_TICK_MS               60000U      /* 参数维护周期（ms） */
#endif

/* ======================== TFTP 与 OTA 服务模块配置 ======================== */
#ifndef TFTP_SERVER_THREAD_STACK_SIZE
#define TFTP_SERVER_THREAD_STACK_SIZE   3072U       /* TFTP 服务线程栈大小（字节）*/
#endif

#ifndef TFTP_SERVER_THREAD_PRIORITY
#define TFTP_SERVER_THREAD_PRIORITY     27U         /* 低于全部控制 AO(9-23)与 pflash(25) */
#endif

#ifndef TFTP_SERVER_THREAD_TICK
#define TFTP_SERVER_THREAD_TICK         20U         /* TFTP 服务线程时间片 */
#endif

#ifndef TFTP_FW_COPY_THREAD_STACK_SIZE
#define TFTP_FW_COPY_THREAD_STACK_SIZE 4096U       /* 固件搬运线程栈大小（字节）*/
#endif

#ifndef TFTP_FW_COPY_THREAD_PRIORITY
#define TFTP_FW_COPY_THREAD_PRIORITY    26U         /* 固件搬运线程优先级 */
#endif

#ifndef TFTP_FW_COPY_THREAD_TICK
#define TFTP_FW_COPY_THREAD_TICK        10U         /* 固件搬运线程时间片 */
#endif

#ifndef TFTP_FW_COPY_BUF_SIZE
#define TFTP_FW_COPY_BUF_SIZE           4096U       /* 固件搬运/校验缓冲区大小（字节）*/
#endif

#ifndef TFTP_AUTO_REBOOT_DELAY_MS
#define TFTP_AUTO_REBOOT_DELAY_MS       1000U       /* 升级包写完后重启前延时（ms）*/
#endif

/* 须与 lince_FireExitingGuisherController-bootloader/rtconfig.h 的 QBOOT_PRODUCT_CODE 一致 */
#ifndef TFTP_RBL_PRODUCT_CODE
#define TFTP_RBL_PRODUCT_CODE           "00010000000020250428"
#endif

#endif /* __CONFIG_H */
