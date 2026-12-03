/*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef _MID_ETH_H
#define _MID_ETH_H

#ifdef __cplusplus
extern "C" {
#endif

/* ==================== 配置宏 ==================== */
#ifndef MID_ETH_TX_RBB_SIZE
#define MID_ETH_TX_RBB_SIZE         (512)
#endif

#ifndef MID_ETH_TX_BLK_NUM
#define MID_ETH_TX_BLK_NUM          (8)
#endif

#ifndef MID_ETH_RX_RBB_SIZE
#define MID_ETH_RX_RBB_SIZE         (128)
#endif

#ifndef MID_ETH_RX_BLK_NUM
#define MID_ETH_RX_BLK_NUM          (16)
#endif

#ifndef MID_ETH_TX_BLK_MAX
#define MID_ETH_TX_BLK_MAX          (1500)
#endif

#ifndef MID_ETH_RX_BLK_MAX
#define MID_ETH_RX_BLK_MAX          (1500)
#endif

#ifndef MID_ETH_THREAD_STACK_SIZE
#define MID_ETH_THREAD_STACK_SIZE   (2048)
#endif

#ifndef MID_ETH_THREAD_PRIORITY
#define MID_ETH_THREAD_PRIORITY     (12)
#endif

#define ETH0_NETDEV_NAME        "e0"
#define ETH0_DOMAIN             AF_INET

#define ETH1_NETDEV_NAME        "e1"
#define ETH1_DOMAIN             AF_WIZ

/* ==================== 事件标志 ==================== */
#define MID_ETH_EVENT_LINK_UP       (1 << 0)
#define MID_ETH_EVENT_LINK_DOWN     (1 << 1)
#define MID_ETH_EVENT_TX_DONE       (1 << 2)
#define MID_ETH_EVENT_STOP          (1 << 3)
#define UDP_ETH_EVENT_TX_LINK_UP    (1 << 8)
#define UDP_ETH_EVENT_TX_LINK_DN    (1 << 9)
#define UDP_ETH_EVENT_RX_LINK_UP    (1 << 10)
#define UDP_ETH_EVENT_RX_LINK_DN    (1 << 11)

/* ==================== 状态定义 ==================== */
typedef enum {
    MID_ETH_STATE_UNINIT = 0,
    MID_ETH_STATE_INIT,
    MID_ETH_STATE_LINKING,
    MID_ETH_STATE_READY,
    MID_ETH_STATE_ERROR
} mid_eth_state_t;

/* ==================== 端点配置 ==================== */
typedef struct mid_eth_endpoint {
    char addr[16];
    rt_uint16_t port;
} mid_eth_endpoint_t;

/* ==================== 发送配置 ==================== */
typedef struct mid_eth_tx_cfg {
    mid_eth_endpoint_t *targets;
    rt_uint8_t target_cnt;
    rt_uint8_t max_retries;
} mid_eth_tx_cfg_t;

/* ==================== 接收配置 ==================== */
typedef struct mid_eth_rx_cfg {
    rt_uint16_t local_port;
    const char *multicast_addr;
} mid_eth_rx_cfg_t;

/* ==================== 统计信息 ==================== */
typedef struct {
    rt_tick_t last_tx_tick;
    rt_tick_t last_rx_tick;
    rt_uint32_t tx_packets;
    rt_uint32_t rx_packets;
    rt_uint32_t tx_bytes;
    rt_uint32_t rx_bytes;
    rt_uint32_t tx_errors;
    rt_uint32_t rx_errors;
    rt_uint32_t rx_dropped;
} mid_eth_stats_t;

/* ==================== 前向声明 ==================== */
struct mid_eth;
typedef struct mid_eth *mid_eth_t;

/* ==================== 回调函数类型 ==================== */
typedef rt_err_t (*mid_eth_rx_ind_t)(mid_eth_t eth, rt_size_t size);
typedef rt_err_t (*mid_eth_tx_done_t)(mid_eth_t eth, const void *buf);
typedef rt_err_t (*mid_eth_link_ind_t)(mid_eth_t eth, rt_bool_t is_up);


/* ==================== API 接口 ==================== */
/**
 * @brief 查找 eth 设备
 * @param name 设备名称
 * @return 设备实例，未找到返回 RT_NULL
 */
mid_eth_t mid_eth_find(const char *name);

/**
 * @brief 初始化 eth 设备（静态方式）
 * @param eth 设备实例指针（用户提供）
 * @param name 设备名称
 * @param netdev_name 底层网络设备名称
 * @return RT_EOK 成功，其他失败
 * @note 使用此接口后需调用 mid_eth_deinit() 释放资源
 */
rt_err_t mid_eth_init(mid_eth_t eth, const char *netdev_name, int domain);

/**
 * @brief 创建 eth 设备（动态方式）
 * @param name 设备名称
 * @param netdev_name 底层网络设备名称
 * @return 设备实例，失败返回 RT_NULL
 * @note 使用此接口后需调用 mid_eth_destroy() 释放资源
 */
mid_eth_t mid_eth_create(const char *netdev_name, int domain);

/**
 * @brief 配置发送参数
 */
rt_err_t mid_eth_set_tx_cfg(mid_eth_t eth, const mid_eth_tx_cfg_t *cfg);

/**
 * @brief 配置接收参数
 */
rt_err_t mid_eth_set_rx_cfg(mid_eth_t eth, const mid_eth_rx_cfg_t *cfg);

/**
 * @brief 设置接收指示回调
 */
rt_err_t mid_eth_set_rx_indicate(mid_eth_t eth, mid_eth_rx_ind_t rx_ind);

/**
 * @brief 设置发送完成回调
 */
rt_err_t mid_eth_set_tx_complete(mid_eth_t eth, mid_eth_tx_done_t tx_done);

/**
 * @brief 设置链路状态回调
 */
rt_err_t mid_eth_set_link_indicate(mid_eth_t eth, mid_eth_link_ind_t link_ind);

/**
 * @brief 设置用户私有数据
 */
rt_err_t mid_eth_set_userdata(mid_eth_t eth, void *user_data);

/**
 * @brief 获取用户私有数据
 */
void *mid_eth_get_userdata(mid_eth_t eth);

/**
 * @brief 打开设备（启动收发线程）
 */
rt_err_t mid_eth_open(mid_eth_t eth);

/**
 * @brief 关闭设备（停止收发线程）
 */
rt_err_t mid_eth_close(mid_eth_t eth);

/**
 * @brief 写入数据（发送）
 * @param eth 设备实例
 * @param buf 数据缓冲区
 * @param size 数据大小
 * @return 实际写入的字节数，失败返回负值
 */
rt_ssize_t mid_eth_write(mid_eth_t eth, const void *buf, rt_size_t size);

/**
 * @brief 读取数据（接收）
 * @param eth 设备实例
 * @param buf 数据缓冲区
 * @param size 缓冲区大小
 * @return 实际读取的字节数，无数据返回 0，失败返回负值
 */
rt_ssize_t mid_eth_read(mid_eth_t eth, void *buf, rt_size_t size);

/**
 * @brief 获取设备状态
 */
mid_eth_state_t mid_eth_get_state(mid_eth_t eth);

/**
 * @brief 反初始化设备（静态方式配套）
 * @note 仅释放内部动态分配的资源，不释放 eth 结构体本身
 */
rt_err_t mid_eth_deinit(mid_eth_t eth);

/**
 * @brief 销毁设备（动态方式配套）
 * @note 释放所有资源，包括 eth 结构体本身
 */
void mid_eth_destroy(mid_eth_t eth);

/**
 * @brief 获取统计信息
 */
rt_err_t mid_eth_get_stats(mid_eth_t eth, mid_eth_stats_t *stats);

/**
 * @brief 清除统计信息
 */
rt_err_t mid_eth_clear_stats(mid_eth_t eth);

/**
 * @brief 获取设备名称
 */
const char *mid_eth_get_name(mid_eth_t eth);

void mid_udp_init(uint8_t cabinet_id);
void mid_udp_set_rx_indicate(void (*rx_ind)(const uint8_t *buf, rt_ssize_t len));
void mid_udp_write(uint8_t depres, uint8_t req);

#ifdef __cplusplus
}
#endif

#endif /* _MID_ETH_H */
