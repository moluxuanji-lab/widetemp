 /*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef EVENTS_H
#define EVENTS_H

/* ======================== 输入模块事件 ======================== */

/* 气路/阀门/反馈通道定义 */
enum{
    FIRE_CH1 = 0,
    FIRE_CH2,
    FIRE_CH_NUM
};

/**
 * @brief 反馈事件
 * @note  用于动作/压力的反馈检测
 */
typedef struct {
    QEvt super;
    uint8_t valveFb[FIRE_CH_NUM];
    uint8_t cylLowPrs[FIRE_CH_NUM];
} FeedbackEvt;

/**
 * @brief 按钮事件
 */
typedef enum {
    BUTTON_NULL = 0,
    BUTTON_LONG,
    BUTTON_MUIL
} Button_state;

typedef struct {
    QEvt super;
    Button_state code;              /* 按钮编码 */
} BtnEvt;

/* ======================== LED 模块事件 ======================== */

/**
 * @brief LED 控制事件
 * @note  控制单个 LED 的开关和闪烁
 */
typedef struct {
    QEvt super;
    uint8_t  chx;                   /* LED 通道号 */
    uint16_t onTime_ms;             /* 亮持续时间（ms），0=常灭 */
    uint16_t offTime_ms;            /* 灭持续时间（ms），0=常亮 */
} LedCtrlEvt;

/* ======================== CAN 总线事件 ======================== */

/**
 * @brief CAN 接收回调事件
 * @note  ISR 中投递，通知 AO 有数据待处理
 */
typedef struct {
    QEvt super;
    enum_t port;                    /* CAN 端口号 */
} CanCbEvt;

/**
 * @brief CAN 接收数据事件
 */
typedef struct {
    QEvt super;
    struct rt_can_msg msg;          /* CAN 消息结构 */
    enum_t port;                    /* CAN 端口号 */
} CanRxEvt;

/**
 * @brief CAN 发送数据事件
 */
typedef struct {
    QEvt super;
    struct rt_can_msg msg;          /* CAN 消息结构 */
    enum_t port;                    /* CAN 端口号 */
} CanTxEvt;

/**
 * @brief CAN ID 注册事件
 * @note  注册后，匹配的 CAN 帧将投递给指定 AO
 */
typedef struct {
    QEvt super;
    QActive * act;                  /* 目标 Active Object */
    QSignal sig;                    /* 投递时使用的信号 */
    rt_uint32_t id;                 /* CAN ID */
    rt_uint32_t mask;               /* 掩码（用于范围匹配）*/
    enum_t mode;                    /* 匹配模式：精确/范围 */
    enum_t port;                    /* CAN 端口号 */
} CanRegEvt;

/**
 * @brief CAN ID 注销事件
 */
typedef struct {
    QEvt super;
    QActive * act;                  /* 目标 Active Object */
    QSignal sig;                    /* 之前注册的信号 */
    rt_uint32_t id;                 /* CAN ID */
} CanUnRegEvt;

/**
 * @brief CAN 波特率配置请求事件
 */
typedef struct {
    QEvt super;
    QActive *reply_to;              /* 回复目标 AO（NULL=不回复）*/
    enum_t port;                    /* CAN 端口号 */
    rt_uint32_t baud;               /* 波特率 */
} CanCfgBaudReqEvt;

/**
 * @brief CAN 波特率配置响应事件
 */
typedef struct {
    QEvt super;
    enum_t port;                    /* CAN 端口号 */
    rt_err_t result;                /* 操作结果 */
} CanCfgBaudRspEvt;

/**
 * @brief CAN 工作模式配置请求事件
 */
typedef struct {
    QEvt super;
    QActive *reply_to;              /* 回复目标 AO（NULL=不回复）*/
    enum_t port;                    /* CAN 端口号 */
    rt_uint32_t mode;               /* 工作模式 */
} CanCfgModeReqEvt;

/**
 * @brief CAN 工作模式配置响应事件
 */
typedef struct {
    QEvt super;
    enum_t port;                    /* CAN 端口号 */
    rt_err_t result;                /* 操作结果 */
} CanCfgModeRspEvt;

/**
 * @brief CAN 过滤表配置请求事件
 * 
 * @note 使用说明：
 *       1. items 指向静态或动态分配的 filter_item 数组
 *       2. static_items = 1 表示 items 指向静态内存，Canbus 不需要释放
 *       3. static_items = 0 表示 items 是动态分配的，Canbus 处理完后需要释放
 */
typedef struct {
    QEvt super;
    enum_t port;                    /* CAN 端口号 */
    QActive *reply_to;              /* 回复目标 AO（NULL=不回复）*/
    const struct rt_can_filter_item *items;  /* 指向 filter 数组 */
    uint8_t count;                  /* filter 数量 */
    uint8_t static_items;           /* 内存类型：1=静态, 0=动态需释放 */
} CanCfgFilterReqEvt;

/**
 * @brief CAN 过滤表配置响应事件
 */
typedef struct {
    QEvt super;
    enum_t port;                    /* CAN 端口号 */
    rt_err_t result;                /* 操作结果 */
} CanCfgFilterRspEvt;

/**
 * @brief CAN 状态查询请求事件
 */
typedef struct {
    QEvt super;
    QActive *reply_to;              /* 回复目标 AO */
    enum_t port;                    /* CAN 端口号 */
} CanStatusReqEvt;

/**
 * @brief CAN 状态查询响应事件
 */
typedef struct {
    QEvt super;
    enum_t port;                    /* CAN 端口号 */
    rt_uint32_t rx_cnt;             /* 接收计数 */
    rt_uint32_t tx_cnt;             /* 发送计数 */
    rt_uint32_t err_cnt;            /* 错误计数 */
    rt_uint16_t reg_num;            /* 已注册 ID 数量 */
    rt_uint8_t dev_ok;              /* 设备状态：1=正常 */
    rt_uint8_t last;                /* 是否最后一包（多端口时）*/
} CanStatusRspEvt;

/* ======================== 火警等级定义 ======================== */

/**
 * @brief 统一火警等级定义
 * @note  所有模块共用此定义
 */
typedef enum {
    ALARM_NORM,                     /* 正常 */
    ALARM_L1,                       /* 1级火警 */
    ALARM_L2,                       /* 2级火警 */
} AlarmLevel;

/* ======================== 探测器(Detector)事件 ======================== */
/**
 * @brief 探测器数据事件
 * @note  探测器原始数据到达时发布
 */
typedef struct {
    QEvt super;
    uint8_t id;                     /* 探测器 ID */
    int16_t temperature;            /* 温度（℃）*/
    uint16_t co;                    /* CO（PPM） */
    uint16_t smoke;                 /* 烟雾值（mg/m3） */
} DetectorDataEvt;

/**
 * @brief 探测器状态事件
 * @note  探测器状态发生变化时发布
 */
typedef struct {
    QEvt super;
    uint8_t id;                     /* 探测器 ID */
    uint8_t online     : 1;         /* 在线：任一路口正常即在线 */
    uint8_t masked     : 1;         /* 已屏蔽 */
    uint8_t busBroken  : 1;         /* 总线断路：任一路口超时 */
    uint8_t reserved   : 5;         /* 保留 */
    uint8_t alarmLevel;             /* 火警等级 */
    uint8_t fault;                  /* 探测器上报的故障字节 */
} DetectorStatusEvt;

/* ======================== BMS 事件 ======================== */

/**
 * @brief BMS 时间事件
 * @note  BMS 回包解析后的时间数据
 */
typedef struct {
    QEvt super;
    uint32_t unixTime;              /* unix时间戳 */
} BmsTimeEvt;

/**
 * @brief BMS 数据事件
 * @note  BMS 回包解析后的原始数据
 */
typedef struct {
    QEvt super;
    uint8_t vendor_id;              /* 厂家编号 */
    uint8_t software;               /* 软件版本 */
    uint8_t temperature;            /* 温度数据 */
    uint8_t cabinet_id;             /* 电池柜编号 */
} BmsDataEvt;

/**
 * @brief BMS 状态事件
 * @note  BMS 状态变化时发布（去重）
 */
typedef struct {
    QEvt super;
    uint8_t online;                     /* BMS 在线状态 */
    uint8_t masked;                     /* BMS 是否被屏蔽 */
    uint8_t checksumErr;                /* BMS 校验错误 */
    uint8_t alarmLevel;                 /* 火警等级（仅用 NORMAL/L1/L2）*/
} BmsStatusEvt;

/* ======================== Fire 灭火控制事件 ======================== */

/**
 * @brief Fire 故障码定义（位掩码）
 */
#define FAULT_NONE              0x00
#define FAULT_UNCMD_ACT_FB      0x01    /* 无命令动作反馈故障 (动作故障标记) */
#define FAULT_UNCMD_PRS_FB      0x02    /* 无命令低压信号故障 (压力故障) */
#define FAULT_CMD_NO_ACT        0x04    /* 有命令无动作故障 (电磁阀故障) */
#define FAULT_ACT_SENSOR        0x08    /* 动作传感器故障 */
#define FAULT_PRS_SENSOR        0x10    /* 压力传感器故障 */

/**
 * @brief 火警状态/故障事件
 * @note  fault bitmask 变化时发布
 */
typedef struct {
    QEvt super;
    uint8_t cylState[FIRE_CH_NUM];
    uint8_t cylValveCmd[FIRE_CH_NUM];
    uint8_t cylFault[FIRE_CH_NUM];
} FireStatusEvt;

/**
 * @brief 电磁阀事件
 * @note  打开/关闭 时发布
 */
typedef struct {
    QEvt super;
    uint8_t ch;  /* 通道号 */
} FireValveEvt;

/* ======================== CCU 通信事件 ======================== */

/**
 * @brief CCU 命令事件
 * @note  收到 6A 命令时发布
 */
typedef struct{
    QEvt super;
    uint8_t fire;                   /* 灭火命令 */
    uint8_t reset;                  /* 复位命令 */
    uint16_t sensorMask;            /* 探测器隔离位图 */
} CcuCmdEvt;

/**
 * @brief CCU 错误状态事件
 */
typedef struct{
    QEvt super;
    /* ETH */
    uint8_t offline :1;             /* e1 链路断开 */
    uint8_t tx_err  :1;             /* e1 发送失败 */
    uint8_t rx_err  :1;             /* e1 接收错误（含超时/帧格式错误）*/
    uint8_t chk_err :1;             /* e1 校验失败 */
    uint8_t res     :4;
} CcuErrEvt;

/* ======================== Status 状态管理事件 ======================== */

/**
 * @brief 系统总故障事件
 * @note  状态变化时发布（0=无故障，1=有故障）
 */
typedef struct{
   QEvt super;
   uint8_t fault_code;              /* 故障码：0=无故障，非0=有故障 */
} SysFaultEvt;

/* ======================== Log 日志事件 ======================== */

/**
 * @brief 日志导出完成事件
 */
typedef struct {
    QEvt super;
    rt_uint16_t ok;                 /* 成功记录数 */
    rt_uint16_t fail;               /* 失败记录数 */
    rt_uint32_t bytes;              /* 总字节数 */
    rt_uint8_t  aborted;            /* 是否被中断：1=是 */
} LogXferDoneEvt;

/* ======================== Paras 参数管理事件 ======================== */

/**
 * @brief 配置项变化标识（位掩码）
 * @note  用于 change_flags 字段，标识哪些配置发生了变化
 */
typedef enum {
    CFG_CHG_NONE        = 0,                /* 无变化 */
    CFG_CHG_SMOKE_PRE   = (1u << 0),        /* 烟感预警阈值 */
    CFG_CHG_TEMP_WARN   = (1u << 1),        /* L1 火警温度阈值 */
    CFG_CHG_TEMP_ALARM  = (1u << 2),        /* L2 火警温度阈值 */
    CFG_CHG_DET_MASK    = (1u << 3),        /* 探测器屏蔽位图 */
    CFG_CHG_BMS_MASK    = (1u << 4),        /* BMS 屏蔽位图 */
    CFG_CHG_CAB_NO      = (1u << 5),        /* 电池柜编号 */
    CFG_CHG_BRIGHT      = (1u << 6),        /* LED亮度 */
    CFG_CHG_NODE        = (1u << 7),        /* 节点 */
    CFG_CHG_ALL         = 0xFFFF,           /* 全量更新 */
} CfgChangeFlags;

/**
 * @brief 系统配置结构体
 * @note  存储于 Flash，各模块订阅 PARAS_SETTING_SIG 获取
 */
struct setting {
    uint16_t    smokepre;                   /* 烟感预警阈值 */
    uint8_t     tempWarn;                   /* L1 火警温度阈值（℃）*/
    uint8_t     tempAlarm;                  /* L2 火警温度阈值（℃）*/
    uint32_t    detector_mask;              /* 探测器屏蔽位图：bit[i]=1 表示探测器 i+1 被屏蔽 */
    uint8_t     bms_mask;                   /* BMS 屏蔽位图：bit0=1 表示BMS 被屏蔽 */
    uint8_t     cabinet_id;                 /* 所属电池柜编号 */
    uint8_t     bright;                     /* LED灯板亮度 (0-100%) */
    uint8_t     node;                       /* 节点 (A、B) */
};

/**
 * @brief 配置发布事件
 * @note  Paras 模块 -> 各订阅模块
 *        上电加载完成后发布一次（change_flags=CFG_CHG_ALL）
 *        配置变化时再次发布（change_flags 指示变化项）
 */
typedef struct {
    QEvt super;
    struct setting setting;         /* 完整配置数据 */
    uint16_t change_flags;          /* 标识配置变化 */
} ParasSettingEvt;

/**
 * @brief 配置设置请求事件
 * @note  外部模块 -> Paras 模块
 *        用于请求修改配置
 */
typedef struct {
    QEvt super;
    struct setting setting;         /* 新的配置数据 */
    uint16_t change_flags;          /* 要修改的配置项（CfgChangeFlags）*/
    QActive *reply_to;              /* 回复目标 AO（NULL=不需要回复）*/
} ParasSetEvt;

/**
 * @brief 配置设置响应事件
 * @note  Paras 模块 -> 请求方
 */
typedef struct {
    QEvt super;
    rt_bool_t success;              /* 操作是否成功 */
    uint16_t applied_flags;         /* 实际应用的配置项（CfgChangeFlags）*/
} ParasSetRspEvt;

#endif /* EVENTS_H */
