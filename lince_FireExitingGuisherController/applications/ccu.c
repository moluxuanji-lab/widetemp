/*
* Copyright (c) 2026 Winner Lince Co., Ltd.
*
* Change Logs:
* Date           Author       	Version		Notes
* 2026-01-12     moluxuanji   	1.0.0		first version
*/

#include <sys/socket.h>
#include <netdev.h>
#include <arpa/inet.h>
#include <rtdevice.h>
#include <board.h>
#include "qpc.h"
#include "mid_eth.h"
#include "fire.h"
#include "ccu.h"
#include "config.h"
#include "signals.h"
#include "events.h"
#ifdef WIDETEMP_MODBUS_BENCH
#include "modbus_uptime_protocol.h"
#endif
#include "RyanW5500.h"
Q_DEFINE_THIS_FILE

#define DBG_TAG    "ccu"
#define DBG_LVL    DBG_INFO
#include <rtdbg.h>

#define CCU_FRAME_HEADER    0xAAAA
#define CCU_FRAME_TYPE      0x0302

//#define CCU_DEBUG_MODE

/* ==================== 配置区 ==================== */
#define ETH_RX_PORT             7300
#define ETH_MULTICAST_ADDR      "239.255.60.82"
#define ETH_SUBNET_MASK         "255.255.248.0"
#define ETH_GATEWAY             "192.168.60.1"
#define ETH_TARGET_PORT         7000

/* ==================== IP 配置表 ==================== */
/* 本机 IP 配置表 [node][cabinet] */
static const char *_local_ip_table[2][3] = {
    /* A 节车: cabinet 1, 2, 3 */
    [0] = { "192.168.62.16", "192.168.62.17", "192.168.62.18" },
    /* B 节车: cabinet 1, 2, 3 */
    [1] = { "192.168.62.66", "192.168.62.67", "192.168.62.68" },
};

/* 发送目标 IP 配置表 [node][target_idx] */
static const char *_target_ip_table[2][2] = {
    /* A 节车 */
    [0] = { "192.168.60.11", "192.168.60.12" },
    /* B 节车 */
    [1] = { "192.168.60.31", "192.168.60.32" },
};

/* 动态发送目标（运行时填充） */
static mid_eth_endpoint_t _eth_targets[2];

/* ==================== 内部事件定义 ==================== */
typedef struct {
    QEvt super;
    rt_size_t size;
} CcuRxEvt;

typedef struct __attribute__((packed)) {
   uint16_t frame;                              /**< 帧标识，固定值0xAAAA */
   uint16_t len;                                /**< 帧长度 */
   uint16_t type;                               /**< 帧类型，固定值0x0302 */
   uint16_t heart;                              /**< 心跳计数 */
   uint16_t speed;                              /**< 预留字段 */
   uint16_t head1;                              /**< 固定值0x1122 */
   uint16_t head2;                              /**< 固定值0x3344 */
   struct {
       uint8_t start:1;                         /**< 灭火启动总开关：1=启动灭火流程 */
       uint8_t res:7;                           /**< 保留位 */
   } fire;
   struct {
       uint8_t fire1:1;                         /**< 区域1灭火命令 */
       uint8_t fire2:1;                         /**< 区域2灭火命令 */
       uint8_t fire3:1;                         /**< 区域3灭火命令 */
       uint8_t fire4:1;                         /**< 区域4灭火命令 */
       uint8_t res:4;                           /**< 保留位 */
   } CurrentTransformationFireCmd;
   struct {
       uint8_t fire1:1;                         /**< 电池柜区域1灭火命令 */
       uint8_t fire2:1;                         /**< 电池柜区域2灭火命令 */
       uint8_t fire3:1;                         /**< 电池柜区域3灭火命令 */
       uint8_t fire4:1;                         /**< 电池柜区域4灭火命令 */
       uint8_t res:4;                           /**< 保留位 */
   } BatteryFireCmd;
   uint8_t reserved1[1];                        /**< 保留字节 */
   uint16_t sensorMask;                         /**< 传感器掩码：指定哪些探测器参与响应 */
   struct {
       uint8_t start:1;                         /**< 复位总开关：1=启动复位流程 */
       uint8_t res:7;                           /**< 保留位 */
   } reset;
   struct {
       uint8_t reset1:1;                        /**< 变流柜区域1复位命令 */
       uint8_t reset2:1;                        /**< 变流柜区域2复位命令 */
       uint8_t reset3:1;                        /**< 变流柜区域3复位命令 */
       uint8_t reset4:1;                        /**< 变流柜区域4复位命令 */
       uint8_t res:4;                           /**< 保留位 */
   } CurrentTransformationResetCmd;
   struct {
       uint8_t reset1:1;                        /**< 电池柜区域1复位命令 */
       uint8_t reset2:1;                        /**< 电池柜区域2复位命令 */
       uint8_t reset3:1;                        /**< 电池柜区域3复位命令 */
       uint8_t reset4:1;                        /**< 电池柜区域4复位命令 */
       uint8_t res:4;                           /**< 保留位 */
   } BatteryResetCmd;
   struct {
       uint8_t reset:1;                         /**< AF2复位命令 */
       uint8_t res:7;                           /**< 保留位 */
   } AF2;
   uint8_t reserved2[2];                        /**< 保留字节 */
   struct {
       uint8_t send:1;                          /**< HMI1数据更新标志 */
       uint8_t res:7;                           /**< 保留位 */
   } hmi1;
   struct {
       uint8_t send:1;                          /**< HMI2数据更新标志 */
       uint8_t res:7;                           /**< 保留位 */
   } hmi2;
   uint8_t TxID[12];                            /**< 发送方ID */
   uint8_t RxID[12];                            /**< 接收方ID */
   uint8_t res[10];                             /**< 保留字节 */
   uint16_t checksum;                           /**< 校验和：前面所有数据的16位累加和 */
} CCU_Data;

typedef struct __attribute__((packed)) {
   uint16_t header;                             /**< 帧头标识，固定值0xAAAA */
   uint16_t len;                                /**< 帧长度 */
   uint16_t type;                               /**< 帧类型，固定值0x0302 */
   uint16_t heart;                              /**< 心跳计数，每次发送递增 */
   uint16_t speed;                              /**< 预留字段 */
   uint16_t battryCabinetNo:8;                  /**< 电池柜编号 */
   uint16_t battryCabinetProductor:8;           /**< 电池柜厂商代码 */
   struct{
       uint8_t type:4;                          /**< 传感器类型编码 */
       uint8_t status:4;                        /**< 探测器状态：01=正常,02=离线,04=报警,05=屏蔽,06=故障 */
   }SensorState[32];
   struct{
       uint8_t busOpen:1;                       /**< 总线开路 */
       uint8_t busShortCircuit:1;               /**< 总线短路 */
       uint8_t restoreError:1;                  /**< 恢复错误 */
       uint8_t bmsCommTimeout:1;                /**< BMS通信超时 */
       uint8_t reserved1:1;                     /**< 保留 */
       uint8_t reserved2:1;                     /**< 保留 */
       uint8_t overTemperatureWarningLevel1:1;  /**< 超温预警等级1 */
       uint8_t overTemperatureWarningLevel2:1;  /**< 超温预警等级2 */
       uint8_t solenoidActivated:1;             /**< 电磁阀激活状态 */
       uint8_t feAgentSpray:1;                  /**< 灭火剂喷洒状态 */
       uint8_t containerPressureError:1;        /**< 容器压力异常 */
       uint8_t sprayStatusError:1;              /**< 喷洒状态异常 */
       uint8_t pressureTransmitterError:1;      /**< 压力变送器故障 */
       uint16_t reserved               :3;      /**< 保留位 */
   }devStatus;
   uint8_t pressureTransmitterPressureValue;    /**< 压力变送器当前压力值 */
   uint8_t reserved1;                           /**< 保留 */
   uint8_t productor;                           /**< 厂商代码 */
   uint8_t versionNum[2];                       /**< 版本号：主版本.次版本 */
   uint8_t versionChar;                         /**< 版本字符 */
   uint8_t reserved2[3];                        /**< 保留 */
   struct {
       uint8_t start:1;                         /**< 数据有效标志 */
       uint8_t reserved1:7;                     /**< 保留 */
       uint8_t bmsTemp;                         /**< BMS温度值（摄氏度） */
       uint8_t sensorTemp;                      /**< 探测器温度（摄氏度） */
       uint8_t smoke;                           /**< 烟雾浓度值 */
       uint8_t co;                              /**< CO */
       uint8_t data;                            /**< 预留数据字段 */
       uint8_t reserved2[2];                    /**< 保留 */
   } SensorData[32];
   uint8_t reserved3[7];                        /**< 保留字节 */
   uint16_t checksum;                           /**< 校验和 */
} FCU_Data;

/* ==================== 网口错误状态结构 ==================== */
typedef struct {
    uint8_t offline  : 1;                       /**< 链路断开：网络连接异常 */
    uint8_t tx_err   : 1;                       /**< 发送失败：数据发送超时或失败 */
    uint8_t rx_err   : 1;                       /**< 接收错误：数据接收超时或帧格式错误 */
    uint8_t chk_err  : 1;                       /**< 校验失败：数据校验和不匹配 */
    uint8_t reserved : 4;                       /**< 保留位 */
} EthErrState;

typedef struct{
    QActive super;
    QTimeEvt tx_tmr;                            /**< 发送定时器：周期性触发数据发送 */
    QTimeEvt chk_tmr;                           /**< 检查定时器：周期性检查通信状态 */

    /* 网口句柄 */
    mid_eth_t eth;                              /**< ETH网口句柄 */
   
    /* 网口时间戳 */
    rt_tick_t last_rx_tick;                     /**< ETH最近一次接收时间戳（毫秒） */
    rt_tick_t last_tx_tick;                     /**< ETH最近一次发送时间戳（毫秒） */
   
    /* 网口状态 */
    EthErrState err;                            /**< ETH错误状态 */
    uint8_t last_err_pub;                       /**< 上次发布的错误状态（用于状态变化检测） */
    uint8_t node;                               /**< 节点: 'A' 或 'B' */
    uint8_t cabinet_id;                         /**< 电池柜编号: 1-3 */
   
    /* 设备状态 */
    uint8_t busOpen                :1;          /**< 总线开路状态 */
    uint8_t bmsCommTimeout         :1;          /**< BMS通信超时状态 */
    uint8_t alarmL1                :1;          /**< 1级报警状态 */
    uint8_t alarmL2                :1;          /**< 2级报警状态 */
    uint8_t valve                  :1;          /**< 电磁阀状态：1=开启 */
    uint8_t fault_pressure         :1;          /**< 压力故障标志 */
    uint8_t actErr                 :1;          /**< 灭火动作错误标志 */
    uint8_t fault_fb               :1;          /**< 反馈故障标志 */
    uint8_t bmsTemp;                            /**< BMS温度值 */
    uint16_t heart;                             /**< 心跳计数器，每次发送递增 */
    
   /* 探测器发送数据 */
   struct {
       uint8_t busOpen              :1;         /**< 探测器开路 */  
       uint8_t fire                 :1;         /**< 探测器火警 */  
       uint8_t state                :6;         /**< 探测器状态 */  
       uint8_t deteTemp;                        /**< 探测器温度值 */
       uint8_t smoke;                           /**< 烟雾浓度值 */
       uint8_t co;                              /**< CO浓度值 */
   } txData[DETECTOR_DEF_NUM];
   
#if defined(FINSH_USING_MSH) && defined(CCU_DEBUG_MODE)
   uint8_t last_rx_buf[sizeof(CCU_Data)];       /**< 最近一次接收的原始数据 */
   uint16_t last_rx_len;                        /**< 最近一次接收数据长度 */
   uint8_t last_tx_buf[sizeof(FCU_Data)];       /**< 最近一次发送的原始数据 */
   uint16_t last_tx_len;                        /**< 最近一次发送数据长度 */
#endif
} CCU;

static CCU CCU_inst;
QActive * const AO_CCU = &CCU_inst.super;

/* ==================== 状态机声明 ==================== */
static QState CCU_initial(CCU *me, QEvt const * const e);
static QState CCU_waitCfg(CCU *me, QEvt const * const e);   /* 新增：等待配置状态 */
static QState CCU_active(CCU *me, QEvt const * const e);

/* ==================== 工具函数 ==================== */
static rt_uint16_t get_sum_16(const rt_uint8_t *data, rt_uint16_t len) {
   rt_uint16_t sum = 0;
   while (len--) {
       sum += *data++;
   }
   return sum;
}

/**
 * @brief 根据节点和电池柜号配置网络
 * @param me CCU 实例
 * @return RT_EOK 成功，其他失败
 */
static rt_err_t CCU_configNetwork(CCU *me) {
    uint8_t node_idx;
    uint8_t cab_idx;
    const char *local_ip;
    const char *target_ip1;
    const char *target_ip2;
    
    /* 计算节点索引 */
    if (me->node == 'A') {
        node_idx = 0;
    } else if (me->node == 'B') {
        node_idx = 1;
    } else {
        LOG_E("Invalid node: 0x%02X", me->node);
        return -RT_EINVAL;
    }
    
    /* 计算电池柜索引 */
    if (me->cabinet_id < 1 || me->cabinet_id > 3) {
        LOG_W("Invalid cabinet_id: %u, use 1", me->cabinet_id);
        cab_idx = 0;
    } else {
        cab_idx = me->cabinet_id - 1;
    }
    
    /* 获取本机 IP */
    local_ip = _local_ip_table[node_idx][cab_idx];
    
    /* 获取目标 IP */
    target_ip1 = _target_ip_table[node_idx][0];
    target_ip2 = _target_ip_table[node_idx][1];
    
    LOG_I("========================================");
    LOG_I("Network Config:");
    LOG_I("  Node: %c, Cabinet: %u", me->node, me->cabinet_id);
    LOG_I("  Local IP:  %s", local_ip);
    LOG_I("  Subnet:    %s", ETH_SUBNET_MASK);
    LOG_I("  Gateway:   %s", ETH_GATEWAY);
    LOG_I("  Target 1:  %s:%d", target_ip1, ETH_TARGET_PORT);
    LOG_I("  Target 2:  %s:%d", target_ip2, ETH_TARGET_PORT);
    LOG_I("========================================");
    
//     /* ========== 配置 W5500 静态 IP ========== */
//    /* 获取网卡设备 */
//    uint32_t addr;
//    struct netdev *netdev = netdev_get_by_name(ETH1_NETDEV_NAME);
//    if (netdev == RT_NULL) {
//        LOG_E("netdev %s not found!", ETH1_NETDEV_NAME);
//        return -RT_ENOSYS;
//    }
//    
//    /* 关闭 DHCP */
//    netdev_dhcp_enabled(netdev, RT_FALSE);
//    
//    /* 设置 IP 地址 */
//    addr = inet_addr(local_ip);
//    netdev_set_ipaddr(netdev, (const ip_addr_t *)&addr);
//    
//    /* 设置网关 */
//    addr = inet_addr(ETH_GATEWAY);
//    netdev_set_gw(netdev, (const ip_addr_t *)&addr);
//    
//    /* 设置子网掩码 */
//    addr = inet_addr(ETH_SUBNET_MASK);
//    netdev_set_netmask(netdev, (const ip_addr_t *)&addr);
//    
//    LOG_D("W5500 static IP configured");
    
    /* 配置发送目标 */
    rt_strncpy(_eth_targets[0].addr, target_ip1, sizeof(_eth_targets[0].addr) - 1);
    _eth_targets[0].port = ETH_TARGET_PORT;
    
    rt_strncpy(_eth_targets[1].addr, target_ip2, sizeof(_eth_targets[1].addr) - 1);
    _eth_targets[1].port = ETH_TARGET_PORT;
    

    wiz_NetInfo netInfo = {0};

    // mac地址有48bit
    // mac地址高24bit表示网卡制造商，由IEEE分配，称为OUI（组织唯一标识符）, 低24bit为网卡制造商分配的唯一编号
    // mac地址首位偶数单播，首位奇数为多播地址,多播作为设备地址是无效(第48bit 0 单播， 1 多播)
    // 广播mac地址:FF-FF-FF-FF-FF-FF
    // 第一个字节一般为00
    uint8_t myMac[6] = {0x00, 0x08, 0xdc, 0x2f, 0x0c, 0x39};

    // stm32可以使用唯一96Bit芯片序列号
    myMac[3] = *(uint8_t *)(UID_BASE + 0);
    myMac[4] = *(uint8_t *)(UID_BASE + 4);
    myMac[5] = *(uint8_t *)(UID_BASE + 8);

    memcpy(netInfo.mac, myMac, sizeof(netInfo.mac));

    // 用户也使用随机数来，需要支持rand函数才行
    // ?但操作系统启动时间几乎时恒定的，ms时钟，可能造成随机数种子相同，随机数也一样的可能性
    // srand(rt_tick_get()); // 设立随机数种子
    // myMac[3] = rand() % 254 + 0;// 生成0~254的随机数
    // srand(rt_tick_get()); // 设立随机数种子
    // myMac[4] = rand() % 254 + 0;// 生成0~254的随机数
    // srand(rt_tick_get()); // 设立随机数种子
    // myMac[5] = rand() % 254 + 0;// 生成0~254的随机数

    uint8_t ipStrArr[4] = {0};
    inet_pton(AF_INET, local_ip, &ipStrArr);
    memcpy(netInfo.ip, ipStrArr, 4);

    inet_pton(AF_INET, ETH_SUBNET_MASK, &ipStrArr);
    memcpy(netInfo.sn, ipStrArr, 4);

    inet_pton(AF_INET, ETH_GATEWAY, &ipStrArr);
    memcpy(netInfo.gw, ipStrArr, 4);


    inet_pton(AF_INET, "114.114.114.114", &ipStrArr);
    memcpy(netInfo.dns, ipStrArr, 4);

    netInfo.dhcp = NETINFO_STATIC;

    if (0 != RyanW5500Init(&netInfo)) // 初始化w5500并启动
    {
        LOG_E("w5500 initialized fail");
        return -RT_ERROR;
    }
    return RT_EOK;
}

/* ==================== 错误状态发布 ==================== */
static void publish_err(CCU *me) {
   uint8_t err_byte = (uint8_t)((me->err.offline << 0) | (me->err.tx_err << 1) |
                                (me->err.rx_err << 2) | (me->err.chk_err << 3));
   
   if (err_byte == me->last_err_pub) {
       return;
   }
   
   uint8_t old = me->last_err_pub;
   
   if ((old ^ err_byte) & 0x01) {
       LOG_I("ETH %s", me->err.offline ? "OFFLINE" : "ONLINE");
   }
   if ((old ^ err_byte) & 0x02) {
       LOG_I("ETH tx_err %s", me->err.tx_err ? "SET" : "CLR");
   }
   if ((old ^ err_byte) & 0x04) {
       LOG_I("ETH rx_err %s", me->err.rx_err ? "SET" : "CLR");
   }
   if ((old ^ err_byte) & 0x08) {
       LOG_I("ETH chk_err %s", me->err.chk_err ? "SET" : "CLR");
   }
   
   me->last_err_pub = err_byte;
   
   CcuErrEvt *evt = Q_NEW(CcuErrEvt, CCU_ERR_SIG);
   if (evt == RT_NULL) return;
   
   evt->offline = me->err.offline;
   evt->tx_err  = me->err.tx_err;
   evt->rx_err  = me->err.rx_err;
   evt->chk_err = me->err.chk_err;
   
   QACTIVE_PUBLISH(&evt->super, &me->super);
}

/* ==================== 命令发布 ==================== */
static void publish_cmd(CCU *me, uint8_t fire, uint8_t reset, uint16_t sensorMask) {
   CcuCmdEvt *evt = Q_NEW(CcuCmdEvt, CCU_CMD_SIG);
   if (evt == RT_NULL) return;
   evt->fire = fire;
   evt->reset = reset;
   evt->sensorMask = sensorMask;
   QACTIVE_PUBLISH(&evt->super, &me->super);
}

/* ==================== 网口回调函数 ==================== */
static rt_err_t _rx_indicate(mid_eth_t eth, rt_size_t size) {
    RT_UNUSED(eth);
    if (AO_CCU == RT_NULL || AO_CCU->prio == 0) {
        LOG_E("AO_CCU not ready");
        return RT_EOK;
    }
    
    CcuRxEvt *evt = Q_NEW(CcuRxEvt, CCU_RX_SIG);
    if (evt == RT_NULL) return RT_EOK;
    
    evt->size = size;
    QACTIVE_POST(AO_CCU, &evt->super, RT_NULL);
    return RT_EOK;
}

static rt_err_t _tx_complete(mid_eth_t eth, const void *buf) {
   RT_UNUSED(eth);
   RT_UNUSED(buf);
   
   if (AO_CCU == RT_NULL || AO_CCU->prio == 0) return RT_EOK;
   
   QEvt *evt = Q_NEW(QEvt, CCU_TX_DONE_SIG);
   if (evt) {
       QACTIVE_POST(AO_CCU, evt, RT_NULL);
   }
   return RT_EOK;
}

/* ==================== 网口初始化 ==================== */
static void _eth_init(CCU *me) {
    mid_eth_t eth;
    
    eth = mid_eth_create(ETH1_NETDEV_NAME, ETH1_DOMAIN);
    if (eth) {
        mid_eth_set_tx_cfg(eth, &(mid_eth_tx_cfg_t){
            .targets = _eth_targets,
            .target_cnt = sizeof(_eth_targets) / sizeof(_eth_targets[0]),
            .max_retries = 0
        });
//        mid_eth_set_rx_cfg(eth, &(mid_eth_rx_cfg_t){
//            .local_port = ETH_RX_PORT,
//            .multicast_addr = ETH_MULTICAST_ADDR
//        });
//        mid_eth_set_rx_indicate(eth, _rx_indicate);
        mid_eth_set_tx_complete(eth, _tx_complete);
       
        if (mid_eth_open(eth) != RT_EOK) {
            LOG_E("eth open failed");
            mid_eth_destroy(eth);
            eth = RT_NULL;
            me->err.offline = 1;
        } else {
            LOG_I("eth opened");
            me->err.offline = 0;
        }
    } else {
        LOG_E("eth create failed");
        me->err.offline = 1;
    }
    me->eth = eth;
}

/* ==================== 接收处理 ==================== */
static void process_rx(CCU *me, CcuRxEvt const *e){
    rt_size_t size = e->size;
    
    if (!me->eth || size == 0) return;
    
    if (size < sizeof(CCU_Data)) {
        me->err.rx_err = 1;
        LOG_W("rx len err: %u", (unsigned)size);
        publish_err(me);
        return;
    }
    
    rt_uint8_t buf[sizeof(CCU_Data)];
    rt_ssize_t len = mid_eth_read(me->eth, buf, sizeof(buf));
    
#if defined(FINSH_USING_MSH) && defined(CCU_DEBUG_MODE)
    rt_memcpy(me->last_rx_buf, buf, len);
    me->last_rx_len = (uint16_t)len;
#endif
    
    if (len < (rt_ssize_t)sizeof(CCU_Data)) {
        me->err.rx_err = 1;
        publish_err(me);
        return;
    }
    
    CCU_Data *rx = (CCU_Data *)buf;
    
    uint16_t calc_sum = get_sum_16(buf, sizeof(CCU_Data) - 2);
    if (rx->checksum != calc_sum) {
        me->err.chk_err = 1;
        LOG_W("chk err: calc=0x%04X recv=0x%04X", calc_sum, rx->checksum);
        publish_err(me);
        return;
    }
    
    me->err.rx_err      = 0;
    me->err.chk_err     = 0;
    me->last_rx_tick    = rt_tick_get_millisecond();
    
    uint8_t fire  = 0;
    uint8_t reset = 0;

    if (me->cabinet_id >= 1 && me->cabinet_id <= 3) {
        uint8_t fire_byte  = *(uint8_t *)&rx->BatteryFireCmd;
        uint8_t reset_byte = *(uint8_t *)&rx->BatteryResetCmd;
        
        uint8_t bit_mask = 1 << (me->cabinet_id - 1);  /* cabinet 1->bit0, 2->bit1, 3->bit2 */
        
        fire  = (fire_byte  & bit_mask) ? 1 : 0;
        reset = (reset_byte & bit_mask) ? 1 : 0;
    } else {
        LOG_W("invalid cabinet_id: %u", me->cabinet_id);
        publish_err(me);
        return;
    }

    uint16_t mask       = rx->sensorMask;
    
    if (fire != 0 || reset != 0 || mask != 0) {
        LOG_I("cmd: fire=%u reset=%u mask=0x%04X",
              (unsigned)fire, (unsigned)reset, (unsigned)mask);
        publish_cmd(me, fire, reset, mask);
    }
    
    publish_err(me);
}

/* ==================== 周期检查 ==================== */
static void process_chk(CCU *me) {
    rt_tick_t now = rt_tick_get_millisecond();
    rt_bool_t changed = RT_FALSE;
   
    if (me->eth) {
        rt_bool_t link_up = (mid_eth_get_state(me->eth) == MID_ETH_STATE_READY);
        if (me->err.offline != !link_up) {
            me->err.offline = !link_up;
            changed = RT_TRUE;
        }
        
        if (!me->err.offline) {
            rt_bool_t rx_timeout = (me->last_rx_tick == 0) ||
                                   ((now - me->last_rx_tick) > CCU_DEF_RX_TIMEOUT_MS);
            if (me->err.rx_err != rx_timeout) {
                me->err.rx_err = rx_timeout;
                changed = RT_TRUE;
            }
            
            rt_bool_t tx_timeout = (me->last_tx_tick == 0) ||
                                   ((now - me->last_tx_tick) > CCU_DEF_TX_TIMEOUT_MS);
            if (me->err.tx_err != tx_timeout) {
                me->err.tx_err = tx_timeout;
                changed = RT_TRUE;
            }
        }
    } else {
        if (!me->err.offline) {
            me->err.offline = 1;
            changed = RT_TRUE;
        }
    }
   
    if (changed) {
        publish_err(me);
    }
}

/* ==================== 发送处理 ==================== */
#ifdef WIDETEMP_MODBUS_BENCH
#include "modbus_uptime_protocol.h"
/* Read-only copy of the CCU's existing transmitted state. A single aligned
 * Cortex-M4 word lets Modbus observe both registers from the same CCU sample. */
static volatile uint32_t modbus_diagnostic_state;

uint32_t ccu_modbus_diagnostic_state(void)
{
    return modbus_diagnostic_state;
}

static void cache_modbus_diagnostic_state(const CCU *me)
{
    const uint16_t status = MODBUS_CCU_SNAPSHOT_VALID | (me->alarmL1 << 0) |
                            (me->alarmL2 << 1) | (me->valve << 2);
    const uint16_t faults = MODBUS_CCU_SNAPSHOT_VALID | (me->busOpen << 0) |
                            (me->bmsCommTimeout << 1) | (me->fault_pressure << 2) |
                            (me->actErr << 3) | (me->fault_fb << 4) |
                            (me->err.offline << 5) | (me->err.tx_err << 6) |
                            (me->err.rx_err << 7) | (me->err.chk_err << 8);
    modbus_diagnostic_state = ((uint32_t)status << 16) | faults;
}
#endif

static void process_tx(CCU *me) {
    FCU_Data data;
#ifdef WIDETEMP_MODBUS_BENCH
    cache_modbus_diagnostic_state(me);
#endif
    rt_memset(&data, 0, sizeof(data));

    data.header = CCU_FRAME_HEADER;
    data.len    = sizeof(FCU_Data);
    data.type   = CCU_FRAME_TYPE;
    data.heart  = me->heart++;
    data.battryCabinetNo = me->cabinet_id;      /* 使用配置的电池柜号 */
    data.battryCabinetProductor = 0x01;
   
    data.devStatus.busOpen                       = me->busOpen;
    data.devStatus.bmsCommTimeout                = me->bmsCommTimeout;
    data.devStatus.overTemperatureWarningLevel1  = me->alarmL1;
    data.devStatus.overTemperatureWarningLevel2  = me->alarmL2;
    data.devStatus.solenoidActivated             = me->valve;
    data.devStatus.feAgentSpray                  = me->valve;
    data.devStatus.containerPressureError        = me->fault_pressure;
    data.devStatus.sprayStatusError              = me->actErr;
    data.devStatus.pressureTransmitterError      = me->fault_fb;
   
    data.pressureTransmitterPressureValue        = 0xFF;
    data.productor                               = 64;
    data.versionNum[0]                           = (uint8_t)SOFT_VERSION & 0xFF;
    data.versionNum[1]                           = (uint8_t)(SOFT_VERSION >> 8) & 0xFF;
    data.versionChar                             = 'V';

    for (uint8_t i = 0; i < DETECTOR_DEF_NUM; i++) {
        data.SensorState[i].type                 = 0x01;
        data.SensorState[i].status               = me->txData[i].state;
        data.SensorData[i].sensorTemp            = me->txData[i].deteTemp;
        data.SensorData[i].bmsTemp               = me->bmsTemp;
        data.SensorData[i].smoke                 = me->txData[i].smoke;
        data.SensorData[i].co                    = me->txData[i].co;
    }

    data.checksum = get_sum_16((uint8_t *)&data, data.len - 2);
   
#if defined(FINSH_USING_MSH) && defined(CCU_DEBUG_MODE)
    rt_memcpy(me->last_tx_buf, &data, sizeof(data));
    me->last_tx_len = sizeof(data);
#endif

    if (me->eth && mid_eth_get_state(me->eth) == MID_ETH_STATE_READY) {
        if (mid_eth_write(me->eth, &data, sizeof(data)) != RT_EOK) {
            publish_err(me);
        }
    }

    LOG_D("ccu tx heart=%u", me->heart - 1);
}

static void process_reset(CCU *me) {
    for(uint8_t i = 0; i < DETECTOR_DEF_NUM; i++) {
        me->txData[i].fire = 0U;
    }
    me->alarmL1 = 0;
    me->alarmL2 = 0;
    LOG_I("reset");
}

/* ==================== 状态机实现 ==================== */
static QState CCU_initial(CCU *me, QEvt const * const e) {
    RT_UNUSED(e);

    me->last_rx_tick     = 0;
    me->last_tx_tick     = 0;
   
    me->err.offline      = 1;
    me->err.tx_err       = 1;
    me->err.rx_err       = 1;
    me->err.chk_err      = 0;
   
    me->last_err_pub     = 0xFF;

    me->heart            = 0;
    
    /* 初始化配置 */
    me->node             = 'A';     /* 默认 A 节车 */
    me->cabinet_id       = 1;       /* 默认电池柜 1 */
    me->eth              = RT_NULL;

    me->busOpen         = 0;
    me->bmsCommTimeout  = 0;
    me->alarmL1         = 0;
    me->alarmL2         = 0;
    me->valve           = 0;
    me->fault_pressure  = 0;
    me->actErr          = 0;
    me->fault_fb        = 0;

    rt_memset(me->txData, 0, sizeof(me->txData));
    me->bmsTemp         = 0;

    /* 订阅配置事件 */
    QActive_subscribe(&me->super, PARAS_SETTING_SIG);
    
    /* 订阅业务事件 */
    QActive_subscribe(&me->super, DETECTOR_STATUS_SIG);
    QActive_subscribe(&me->super, BMS_STATUS_SIG);
    QActive_subscribe(&me->super, DETECTOR_DATA_SIG);
    QActive_subscribe(&me->super, BMS_DATA_SIG);
    QActive_subscribe(&me->super, FIRE_LEVEL1_SIG);
    QActive_subscribe(&me->super, FIRE_LEVEL2_SIG);
    QActive_subscribe(&me->super, FIRE_CLEAR_SIG);
    QActive_subscribe(&me->super, SYS_VALVE_ON_SIG);
    QActive_subscribe(&me->super, SYS_VALVE_OFF_SIG);
    QActive_subscribe(&me->super, FIRE_STATUS_SIG);
    QActive_subscribe(&me->super, SYS_RESET_SIG);
    
    LOG_I("waiting for config...");
    return Q_TRAN(&CCU_waitCfg);
}

/* ==================== 等待配置状态 ==================== */
static QState CCU_waitCfg(CCU *me, QEvt const * const e) {
    switch (e->sig) {
        case Q_ENTRY_SIG:
            LOG_D("enter waitCfg state");
            return Q_HANDLED();
        
        case PARAS_SETTING_SIG: {
            ParasSettingEvt const *evt = Q_EVT_CAST(ParasSettingEvt);
            
            uint16_t need_flags = CFG_CHG_NODE | CFG_CHG_CAB_NO;
            if (evt->change_flags & need_flags) {
                me->node = evt->setting.node;
                me->cabinet_id = evt->setting.cabinet_id;
                LOG_D("Config received: node=%c cabinet=%u", 
                      me->node, me->cabinet_id);
                /* 配置网络并初始化 */
                if (CCU_configNetwork(me) == RT_EOK) {
                    /* 初始化网口 */
                    _eth_init(me);
                    mid_udp_init(me->cabinet_id);
#ifdef WIDETEMP_MODBUS_BENCH
                    modbus_note_active_node(me->node);
#endif
                    return Q_TRAN(&CCU_active);
                } else {
                    LOG_E("Network config failed!");
                }
            }
            return Q_HANDLED();
        }
        
//        /* 在等待配置时忽略其他业务事件 */
        case CCU_TX_SIG:
        case CCU_RX_SIG:
           return Q_HANDLED();
       
           return Q_HANDLED();
       
        default:
            return Q_SUPER(&CCU_active);
    }
}

static QState CCU_active(CCU *me, QEvt const * const e){
    switch(e->sig){
        case Q_ENTRY_SIG:
            LOG_I("enter active state (node=%c cab=%u)", me->node, me->cabinet_id);
            QTimeEvt_armX(&me->tx_tmr, CCU_DEF_TX_PERIOD_MS, CCU_DEF_TX_PERIOD_MS);
            QTimeEvt_armX(&me->chk_tmr, CCU_DEF_CHK_PERIOD_MS, CCU_DEF_CHK_PERIOD_MS);
            publish_err(me);
            return Q_HANDLED();
       
       case Q_EXIT_SIG:
#ifdef WIDETEMP_MODBUS_BENCH
           modbus_diagnostic_state = 0;
#endif
           QTimeEvt_disarm(&me->tx_tmr);
           QTimeEvt_disarm(&me->chk_tmr);
           return Q_HANDLED();
       
       case PARAS_SETTING_SIG: {
           ParasSettingEvt const *evt = Q_EVT_CAST(ParasSettingEvt);
           uint16_t need_flags = CFG_CHG_NODE | CFG_CHG_CAB_NO;
           
           /* 如果节点或电池柜号变更，需要重新配置网络 */
           if (evt->change_flags & need_flags) {
               uint8_t new_node = evt->setting.node;
               uint8_t new_cab = evt->setting.cabinet_id;
               
               if (new_node != me->node || new_cab != me->cabinet_id) {
                   LOG_W("Config changed: node %c->%c, cab %u->%u",
                         me->node, new_node, me->cabinet_id, new_cab);
                   LOG_W("Need reboot to apply new network config!");
                   /* rt_hw_cpu_reset(); */
               }
           }
           return Q_HANDLED();
       }
       
       case SYS_RESET_SIG:
            process_reset(me);
            return Q_HANDLED();
       
       case CCU_TX_DONE_SIG:                                   
            me->last_tx_tick = rt_tick_get_millisecond();
            return Q_HANDLED();
       
       case DETECTOR_STATUS_SIG: {
           DetectorStatusEvt const *evt = Q_EVT_CAST(DetectorStatusEvt);
           if(evt->id < 1 || evt->id > DETECTOR_DEF_NUM) return Q_HANDLED();
           uint8_t idx = evt->id - 1;
            me->txData[idx].busOpen = evt->busBroken ? 1 : 0;
            uint8_t busOpen = 0;
            for (uint8_t i = 0; i < DETECTOR_DEF_NUM; i++) {
                if (me->txData[i].busOpen) {
                    busOpen = 1;
                    break;
                }
            }
            me->busOpen = busOpen;
            if(evt->alarmLevel)              me->txData[idx].fire  = 1U;
            if(evt->masked)                  me->txData[idx].state = 0x05;
            else if(!evt->online)            me->txData[idx].state = 0x06;
            else if(evt->fault)              me->txData[idx].state = 0x02;
            else if(me->txData[idx].fire)    me->txData[idx].state = 0x04;
            else                             me->txData[idx].state = 0x01;
            return Q_HANDLED();
        }
       
        case DETECTOR_DATA_SIG: {
            DetectorDataEvt const *evt = Q_EVT_CAST(DetectorDataEvt);
            if(evt->id < 1 || evt->id > DETECTOR_DEF_NUM) return Q_HANDLED();
            uint8_t idx              = evt->id - 1;
            me->txData[idx].deteTemp = (uint8_t)(evt->temperature + 40);
            me->txData[idx].smoke    = (uint8_t)(evt->smoke / 3);
            me->txData[idx].co       = (uint8_t)(evt->co / 10);
            return Q_HANDLED();
        }
       
       case BMS_STATUS_SIG:{
           BmsStatusEvt const *evt = Q_EVT_CAST(BmsStatusEvt);
           me->bmsCommTimeout = !evt->online;
           me->bmsTemp = 0xFF;
           return Q_HANDLED();
       }
       
       case BMS_DATA_SIG:{
           BmsDataEvt const *evt = Q_EVT_CAST(BmsDataEvt);
           me->bmsTemp = (uint8_t)evt->temperature + 40;
           return Q_HANDLED();
       }
       
       case FIRE_LEVEL1_SIG:
           me->alarmL1 = 1;
           return Q_HANDLED();
       
       case FIRE_LEVEL2_SIG:
           me->alarmL2 = 1;
           return Q_HANDLED();
       
       case SYS_VALVE_ON_SIG:
           me->valve = 1;
           return Q_HANDLED();
       
       case SYS_VALVE_OFF_SIG:
           me->valve = 0;
           return Q_HANDLED();
       
       case FIRE_STATUS_SIG: {
            FireStatusEvt const *evt = Q_EVT_CAST(FireStatusEvt);
            uint8_t allFault = 0;
            for (uint8_t i = 0; i < FIRE_CH_NUM; i++) {
                allFault |= evt->cylFault[i];
            }
            
            me->fault_fb       = (allFault & (FAULT_UNCMD_ACT_FB | FAULT_ACT_SENSOR)) ? 1 : 0;
            me->fault_pressure = (allFault & (FAULT_UNCMD_PRS_FB | FAULT_PRS_SENSOR)) ? 1 : 0;
            me->actErr         = (allFault & (FAULT_CMD_NO_ACT | FAULT_ACT_SENSOR | FAULT_PRS_SENSOR)) ? 1 : 0;
            
            return Q_HANDLED();
        }
       
       case CCU_RX_SIG:
           process_rx(me, Q_EVT_CAST(CcuRxEvt));
           return Q_HANDLED();
       
       case CCU_TX_SIG:
           process_tx(me);
           return Q_HANDLED();
       
       case CCU_CHK_SIG:
           process_chk(me);
           return Q_HANDLED();
               
       default:
           return Q_SUPER(&QHsm_top);
    }
}

/* ==================== 构造与启动 ==================== */
void CCU_ctor(void) {
    CCU *me = &CCU_inst;
    QActive_ctor(&me->super, Q_STATE_CAST(&CCU_initial));
    QTimeEvt_ctorX(&me->tx_tmr, &me->super, CCU_TX_SIG, 0U);
    QTimeEvt_ctorX(&me->chk_tmr, &me->super, CCU_CHK_SIG, 0U);
}

void CCU_start(QPrioSpec const prioSpec,
              QEvt const * * const qSto,
              uint_fast16_t const qLen,
              void * const stkSto,
              uint_fast16_t const stkSize,
              void const * const name)
{
    QACTIVE_START(&CCU_inst.super, prioSpec, qSto, qLen, stkSto, stkSize, (void *)0);

    rt_thread_t thread = (rt_thread_t)&CCU_inst.super.thread;
    if (thread != RT_NULL) {
       rt_strncpy(thread->parent.name, name, RT_NAME_MAX);
    }
}

/*==========================================================================*/
/* MSH 调试命令 */
/*==========================================================================*/
#define CCU_USING_MSH
#if defined(FINSH_USING_MSH) && defined(CCU_USING_MSH)

static const char* CCU_ethStateToStr(mid_eth_state_t st){
   switch(st){
       case MID_ETH_STATE_INIT:   return "INIT";
       case MID_ETH_STATE_READY:  return "RDY";
       case MID_ETH_STATE_ERROR:  return "ERR";
       default:                   return "?";
   }
}

static void CCU_cmdStatus(void){
   CCU *me = &CCU_inst;
   rt_tick_t now = rt_tick_get_millisecond();
   
   rt_kprintf("\n");
   
   if (me->eth == RT_NULL) {
       rt_kprintf("Waiting for PARAS_SETTING_SIG...\n");
       return;
   }
   
   rt_kprintf("\n[ETH]  ST   OFF TX  RX  CHK  LAST_RX    LAST_TX    TX/RX/ERR\n");
   rt_kprintf("------ ---- --- --- --- ---  ---------- ---------- ----------\n");
   
   char rx_str[16], tx_str[16], stat_str[24];
   
   if(me->last_rx_tick == 0){
       rt_snprintf(rx_str, sizeof(rx_str), "NEVER");
   } else {
       rt_tick_t diff = now - me->last_rx_tick;
       rt_snprintf(rx_str, sizeof(rx_str), "%ums%s", (unsigned)diff,
                  diff > CCU_DEF_RX_TIMEOUT_MS ? "!" : "");
   }
   
   if(me->last_tx_tick == 0){
       rt_snprintf(tx_str, sizeof(tx_str), "NEVER");
   } else {
       rt_tick_t diff = now - me->last_tx_tick;
       rt_snprintf(tx_str, sizeof(tx_str), "%ums%s", (unsigned)diff,
                  diff > CCU_DEF_TX_TIMEOUT_MS ? "!" : "");
   }
   
   mid_eth_stats_t stats;
   mid_eth_get_stats(me->eth, &stats);
   rt_snprintf(stat_str, sizeof(stat_str), "%u/%u/%u",
              (unsigned)stats.tx_packets, (unsigned)stats.rx_packets,
              (unsigned)(stats.tx_errors + stats.rx_errors));
   
   rt_kprintf("ETH    %-4s %-3s %-3s %-3s %-3s  %-10s %-10s %s\n",
              CCU_ethStateToStr(mid_eth_get_state(me->eth)),
              me->err.offline ? "Y" : "-",
              me->err.tx_err ? "Y" : "-",
              me->err.rx_err ? "Y" : "-",
              me->err.chk_err ? "Y" : "-",
              rx_str, tx_str, stat_str);
   
   uint8_t node_idx = (me->node == 'B') ? 1 : 0;
   uint8_t cab_idx = (me->cabinet_id >= 1 && me->cabinet_id <= 3) ? (me->cabinet_id - 1) : 0;
   rt_kprintf("\n[NET]  Local: %s  Targets: %s, %s\n",
              _local_ip_table[node_idx][cab_idx],
              _eth_targets[0].addr, _eth_targets[1].addr);
}

static void CCU_cmdClr(void){
   CCU *me = &CCU_inst;
   
   if(me->eth) mid_eth_clear_stats(me->eth);
   
   me->last_rx_tick = me->last_tx_tick = 0;
   
   me->err.offline = me->err.tx_err = me->err.rx_err = 1;
   me->err.chk_err = 0;
   me->last_err_pub = 0x00;
   
   rt_kprintf("Cleared\n");
}

#if defined(CCU_DEBUG_MODE)
static void CCU_cmdDump(int argc, char **argv){
   CCU *me = &CCU_inst;
   
   if(argc < 3){
       rt_kprintf("Usage: ccu dump <rx|tx>\n");
       return;
   }
   
   uint8_t *buf;
   uint16_t len;
   const char *name;
   
   if(rt_strcmp(argv[2], "rx") == 0){
       buf = me->last_rx_buf;
       len = me->last_rx_len;
       name = "RX";
   }
   else if(rt_strcmp(argv[2], "tx") == 0){
       buf = me->last_tx_buf;
       len = me->last_tx_len;
       name = "TX";
   }
   else{
       rt_kprintf("Unknown: %s\n", argv[2]);
       return;
   }
   
   if(len == 0){
       rt_kprintf("No %s data\n", name);
       return;
   }
   
   rt_kprintf("\n[%s] %u bytes:\n", name, len);
   for(uint16_t i = 0; i < len; i++){
       rt_kprintf("%02X ", buf[i]);
       if((i + 1) % 16 == 0) rt_kprintf("\n");
   }
   if(len % 16 != 0) rt_kprintf("\n");
}
#endif

static void CCU_cmdHelp(void){
   rt_kprintf("\nCCU Commands:\n");
   rt_kprintf("  ccu            - show status\n");
   rt_kprintf("  ccu clr        - clear stats\n");
   rt_kprintf("  ccu fire       - fire cmd\n");
#if defined(CCU_DEBUG_MODE)
   rt_kprintf("  ccu dump <rx|tx> - dump frame\n");
#endif
}

static void ccu(int argc, char **argv){
   if(argc < 2){
       CCU_cmdStatus();
       return;
   }
   
   const char *cmd = argv[1];
   
   if(rt_strcmp(cmd, "clr") == 0){
       CCU_cmdClr();
   }
   else if(rt_strcmp(cmd, "fire") == 0){
       publish_cmd(&CCU_inst, 1, 0, 0);
       rt_kprintf("Fire cmd sent\n");
   }
#if defined(CCU_DEBUG_MODE)
   else if(rt_strcmp(cmd, "dump") == 0){
       CCU_cmdDump(argc, argv);
   }
#endif
   else if(rt_strcmp(cmd, "help") == 0 || rt_strcmp(cmd, "?") == 0){
       CCU_cmdHelp();
   }
   else{
       rt_kprintf("Unknown: %s (ccu help)\n", cmd);
   }
}
MSH_CMD_EXPORT(ccu, CCU debug <help>);

#endif /* FINSH_USING_MSH && CCU_USING_MSH */
