 /*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef SIGNALS_H
#define SIGNALS_H

enum AppSignals {
    /* ======================== 系统信号 ======================== */
    TICK_1MS_SIG = Q_USER_SIG,      /* 此信号不用，仅代表 QP/C 1ms/tick 基准 */
    
    /* ======================== 输入模块信号 ======================== */
    INPUT_SCAN_SIG,                 /* posted：输入扫描定时器触发（内部使用） */
    FB_STATE_SIG,                   /* publish：反馈状态变化（压力/动作反馈） */
    BTN_CODE_SIG,                   /* publish：按钮按下事件 */
    
    /* ======================== LED 模块信号 ======================== */
    LED_REFRESH_SIG,                /* posted：刷新 LED 显示状态（内部使用） */
    LED_TX_STEP_SIG,                /* posted：LED 发送步序（内部使用）*/
    LED_TX_WAIT_SIG,                /* posted：LED 发送等待完成（内部使用） */
    LED_CTRL_SIG,                   /* posted：控制单个 LED 开关/闪烁 */    
    LED_CLOSE_SIG,                  /* posted：控制 LED 全部关闭 */
    
    /* ======================== CAN 总线信号 ======================== */
    CAN_CB_SIG,                     /* posted：CAN 接收回调（ISR -> AO）*/
    CAN_TX_SIG,                     /* posted：请求发送 CAN 数据帧 */
    CAN_RX_SIG,                     /* posted：CAN 数据帧已接收（分发给注册者）*/
    CAN_REG_SIG,                    /* posted：注册 CAN ID 接收 */
    CAN_UNREG_SIG,                  /* posted：注销 CAN ID 接收 */
    CAN_CFG_BAUD_REQ_SIG,           /* posted：请求设置 CAN 波特率 */
    CAN_CFG_BAUD_RSP_SIG,           /* posted：回复 CAN 波特率设置结果 */
    CAN_CFG_MODE_REQ_SIG,           /* posted：请求设置 CAN 工作模式 */
    CAN_CFG_MODE_RSP_SIG,           /* posted：回复 CAN 工作模式设置结果 */
    CAN_CFG_FILTER_REQ_SIG,         /* posted：请求设置 CAN 过滤表 */
    CAN_CFG_FILTER_RSP_SIG,         /* posted：回复 CAN 过滤表设置结果 */
    CAN_STATUS_REQ_SIG,             /* posted：请求查询 CAN 状态 */
    CAN_STATUS_RSP_SIG,             /* posted：回复 CAN 状态信息 */
    
    /* ======================== 探测器(Detector)信号 ======================== */
    
    /* L1 火警定时器信号组（内部使用）
     * 每个探测器独立的 L1 定时器超时信号
     * 信号值：DETECTOR_L1_SIG + detector_index
     */
    DETECTOR_L1_SIG,
    DETECTOR1_L1_SIG = DETECTOR_L1_SIG,
    DETECTOR2_L1_SIG,
    DETECTOR3_L1_SIG,
    DETECTOR4_L1_SIG,
    DETECTOR5_L1_SIG,
    DETECTOR6_L1_SIG,
    DETECTOR7_L1_SIG,
    DETECTOR8_L1_SIG,

    /* L2 火警定时器信号组（内部使用）
     * 每个探测器独立的 L2 定时器超时信号
     * 信号值：DETECTOR_L2_SIG + detector_index
     */
    DETECTOR_L2_SIG,
    DETECTOR1_L2_SIG = DETECTOR_L2_SIG,
    DETECTOR2_L2_SIG,
    DETECTOR3_L2_SIG,
    DETECTOR4_L2_SIG,
    DETECTOR5_L2_SIG,
    DETECTOR6_L2_SIG,
    DETECTOR7_L2_SIG,
    DETECTOR8_L2_SIG,

    DETECTOR_REQ_SIG,               /* posted：周期轮询请求探测器数据（内部使用） */
    DETECTOR_RSP_SIG,               /* posted：探测器 CAN 回包到达（内部使用） */
    DETECTOR_CHK_SIG,               /* posted：周期检查探测器在线/断路状态（内部使用） */
    DETECTOR_DATA_SIG,              /* publish：探测器原始数据（温度/烟雾）*/
    DETECTOR_STATUS_SIG,            /* publish：探测器状态变化（在线/屏蔽/火警等级）*/

    /* ======================== BMS 信号 ======================== */
        
    BMS_INIT_SIG,                   /* posted：BMS 初始化定时器超时（内部使用）*/
    BMS_L1_SIG,                     /* posted：BMS L1 火警定时器超时（内部使用）*/
    BMS_L2_SIG,                     /* posted：BMS L2 火警定时器超时（内部使用）*/
    BMS_REQ_SIG,                    /* posted：周期轮询请求 BMS 数据（内部使用） */
    BMS_RSP_SIG,                    /* posted：BMS CAN 回包到达（内部使用） */
    BMS_CHK_SIG,                    /* posted：周期检查 BMS 在线状态 */
    BMS_TIME_SIG,                   /* publish：BMS 时间数据 */
    BMS_DATA_SIG,                   /* publish：BMS 原始数据 */
    BMS_STATUS_SIG,                 /* publish：BMS 状态变化（在线/屏蔽/火警等级）*/
    
    /* ======================== Fire 控制信号 ======================== */
    FIRE_FB_CHECK_SIG,              /* 周期反馈检测（内部使用） */
    FIRE_CLEAR_SIG,                 /* publish：火警解除/恢复正常 */
    FIRE_LEVEL1_SIG,                /* publish：1级火警开始 */
    FIRE_LEVEL2_SIG,                /* publish：2级火警开始 */
    FIRE_VALVE_ON_SIG,              /* publish：电磁阀打开 */
    FIRE_VALVE_OFF_SIG,             /* publish：电磁阀关闭 */
    
    FIRE_STATUS_SIG,                /* publish：火警状态/故障更新 */
    /* 内部定时器信号 */
    FIRE_TEMP_RECHECK_SIG,               /* 温度复检 */
    FIRE_PHASE_TIMEOUT_SIG,              /* 响应支援阶段超时 */
    FIRE_SUPPORT_TIMEOUT_SIG,            /* 响应支援总超时 */
    
    /* 发布信号 */
    FIRE_REQ_SUPPORT_SIG,           /* publish：请求变流柜支援 */
    FIRE_EXT_SUPPORT_SIG,           /* publish：退出请求变流柜支援 */
    
    /* ======================== CCU 通信信号 ======================== */
    CCU_TX_DONE_SIG,                /* posted：发送完成（回调投递） */
    CCU_RX_SIG,                     /* posted：以太网收到一帧（回调投递）*/
    CCU_TX_SIG,                     /* posted：请求发送 FCU 数据给 6A */
    CCU_CHK_SIG,                    /* posted：周期检查超时/链路/错误状态 */
    ASSIST_REQ_SIG,                 /* publish：6A请求支援 */
    ASSIST_NAK_SIG,                 /* publish：6A响应拒绝 */
    ASSIST_ACK_SIG,                 /* publish：6A响应正常 */
    ASSIST_DONE_SIG,                /* publish：6A支援完成 */
    CCU_CMD_SIG,                    /* publish：收到 6A 命令（灭火/复位/探头隔离）*/
    CCU_ERR_SIG,                    /* publish：CCU 通讯错误状态 */

    /* ======================== Status 模块信号 ======================== */
    SYS_RESET_SIG,                  /* publish：热复位 */
    SYS_FAULT_SIG,                  /* publish：系统总故障状态变化（0无/1有）*/
    SYS_VALVE_ON_SIG,               /* publish：电磁阀打开 */
    SYS_VALVE_OFF_SIG,              /* publish：电磁阀关闭 */
   
    /* ======================== Log 模块信号 ======================== */
    LOG_STORE_SIG,                  /* posted：日志记录定时器（内部使用）*/
    LOG_XFER_POLL_SIG,              /* posted：日志导出轮询定时器（内部使用）*/
    LOG_XFER_DONE_SIG,              /* publish：日志导出完成（成功/失败/中断统计）*/
    
    /* ======================== Paras 参数管理信号 ======================== */
    PARAS_TICK_SIG,                 /* posted：参数维护周期定时器（内部使用）*/
    PARAS_RESET_SIG,                /* posted：恢复参数默认值 */
    PARAS_SET_REQ_SIG,              /* posted：请求更新配置 */
    PARAS_SET_RSP_SIG,              /* posted：配置更新响应 */
    PARAS_SETTING_SIG,              /* publish：配置已加载/已更新（广播给所有订阅者）*/
    MAX_SIG                         /* 信号数量上限 */
};

#endif /* SIGNALS_H */
