/*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */

#include <board.h>
#include <rtdevice.h>
#include <rtthread.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <netdb.h>
#include <netdev.h>
#include "mid_eth.h"

#define DBG_TAG    "mid.eth"
#define DBG_LVL    DBG_INFO
#include <rtdbg.h>

/* ==================== 主结构体 ==================== */
struct mid_eth {
    const char *netdev_name;
    struct netdev *netdev;
    int domain;
    
    /* 线程 */
    rt_thread_t tx_thread;
    rt_thread_t rx_thread;

    /* 环形块缓冲区 */
    rt_rbb_t tx_rbb;
    rt_rbb_t rx_rbb;

    /* 同步对象 */
    struct rt_mutex lock;
    struct rt_semaphore tx_sem;
    struct rt_event event;

    /* 配置 */
    mid_eth_tx_cfg_t tx_cfg;
    mid_eth_rx_cfg_t rx_cfg;

    /* 回调 */
    mid_eth_rx_ind_t rx_indicate;
    mid_eth_tx_done_t tx_complete;
    mid_eth_link_ind_t link_indicate;

    /* 用户数据 */
    void *user_data;

    /* 状态与标志 */
    volatile mid_eth_state_t state;
    volatile rt_uint8_t flags;

    /* 统计信息 */
    mid_eth_stats_t stats;

    /* 链表节点 */
    rt_slist_t list;
};

static rt_err_t udp_link_ind(rt_bool_t is_up);

/* ==================== 内部标志位 ==================== */
#define MID_ETH_FLAG_DYNAMIC        (1 << 0)    /* 动态分配的实例 */
#define MID_ETH_FLAG_RUNNING        (1 << 1)    /* 正在运行 */

/* ==================== 全局设备链表 ==================== */
static rt_slist_t _eth_list = RT_SLIST_OBJECT_INIT(_eth_list);
static struct rt_mutex _eth_list_lock;
static rt_bool_t _eth_list_inited = RT_FALSE;

static void _eth_list_init(void)
{
    if(!_eth_list_inited){
        rt_mutex_init(&_eth_list_lock, "eth_lst", RT_IPC_FLAG_PRIO);
        _eth_list_inited = RT_TRUE;
    }
}

static void _eth_list_add(mid_eth_t eth)
{
    _eth_list_init();
    rt_mutex_take(&_eth_list_lock, RT_WAITING_FOREVER);
    rt_slist_append(&_eth_list, &eth->list);
    rt_mutex_release(&_eth_list_lock);
}

static void _eth_list_remove(mid_eth_t eth)
{
    if(!_eth_list_inited) return;
    rt_mutex_take(&_eth_list_lock, RT_WAITING_FOREVER);
    rt_slist_remove(&_eth_list, &eth->list);
    rt_mutex_release(&_eth_list_lock);
}

mid_eth_t mid_eth_find(const char *name)
{
    mid_eth_t eth = RT_NULL;
    rt_slist_t *node;

    if(!name || !_eth_list_inited){
        return RT_NULL;
    }

    rt_mutex_take(&_eth_list_lock, RT_WAITING_FOREVER);
    rt_slist_for_each(node, &_eth_list){
        mid_eth_t tmp = rt_slist_entry(node, struct mid_eth, list);
        if(rt_strcmp(tmp->netdev_name, name) == 0){
            eth = tmp;
            break;
        }
    }
    rt_mutex_release(&_eth_list_lock);
    return eth;
}

static mid_eth_t _eth_find_by_netdev(struct netdev *netdev)
{
    mid_eth_t eth = RT_NULL;
    rt_slist_t *node;

    if(!netdev || !_eth_list_inited){
        return RT_NULL;
    }

    rt_mutex_take(&_eth_list_lock, RT_WAITING_FOREVER);
    rt_slist_for_each(node, &_eth_list){
        mid_eth_t tmp = rt_slist_entry(node, struct mid_eth, list);
        if (tmp->netdev == netdev ||
            (tmp->netdev_name && rt_strcmp(tmp->netdev_name, netdev->name) == 0)){
            eth = tmp;
            break;
        }
    }
    rt_mutex_release(&_eth_list_lock);
    return eth;
}

/* ==================== netdev 状态回调 ==================== */
static void _netdev_status_callback(struct netdev *netdev, enum netdev_cb_type type)
{
    mid_eth_t eth = _eth_find_by_netdev(netdev);
    if(!eth) return;

    switch(type) {
    case NETDEV_CB_STATUS_LINK_UP:
        LOG_I("[%s] link up", eth->netdev_name);
        eth->netdev = netdev;
        rt_event_send(&eth->event, MID_ETH_EVENT_LINK_UP);
        if (eth->link_indicate) {
            eth->link_indicate(eth, RT_TRUE);
        }
        udp_link_ind(RT_TRUE);
        break;

    case NETDEV_CB_STATUS_LINK_DOWN:
        LOG_W("[%s] link down", eth->netdev_name);
        rt_event_send(&eth->event, MID_ETH_EVENT_LINK_DOWN);
        if (eth->link_indicate) {
            eth->link_indicate(eth, RT_FALSE);
        }
        udp_link_ind(RT_FALSE);
        break;

    default:
        break;
    }
}

/* ==================== 内部工具函数 ==================== */
static rt_bool_t _wait_for_link(mid_eth_t eth, rt_int32_t timeout)
{
    rt_uint32_t evt;

    /* 尝试获取 netdev */
    if (!eth->netdev) {
        eth->netdev = netdev_get_by_name(eth->netdev_name);
        if (eth->netdev) {
            netdev_set_status_callback(eth->netdev, _netdev_status_callback);
        }
    }

    /* 已连接则直接返回 */
    if(eth->netdev && netdev_is_link_up(eth->netdev)){
        return RT_TRUE;
    }
    
    /* 清除可能残留的旧事件 */
    rt_event_recv(&eth->event, MID_ETH_EVENT_LINK_UP,
                  RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR,
                  RT_WAITING_NO, &evt);
    
    /* 等待 LINK_UP 或 STOP 事件 */
    rt_err_t ret = rt_event_recv(&eth->event,
                                  MID_ETH_EVENT_LINK_UP | MID_ETH_EVENT_STOP,
                                  RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR,
                                  timeout, &evt);

    if(ret == RT_EOK){
        if(evt & MID_ETH_EVENT_STOP){
            return RT_FALSE;
        }
        if(evt & MID_ETH_EVENT_LINK_UP){
            rt_event_send(&eth->event, MID_ETH_EVENT_LINK_UP);
            return RT_TRUE;
        }
    }

    return RT_FALSE;
}

static int _create_udp_socket(mid_eth_t eth, rt_uint16_t local_port, const char *mcast_addr)
{
    int sock_fd = socket(eth->domain, SOCK_DGRAM, 0);
    if(sock_fd < 0){
        LOG_E("[%s] socket create failed: %d", eth->netdev_name, rt_get_errno());
        return -1;
    }

    /* 地址重用 */
    int opt = 1;
    setsockopt(sock_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

//    /* 设置非阻塞 */
//    int flags = fcntl(sock_fd, F_GETFL, 0);
//    fcntl(sock_fd, F_SETFL, flags | O_NONBLOCK);
    
    /* 绑定本地地址 */
    struct sockaddr_in local_addr;
    rt_memset(&local_addr, 0, sizeof(local_addr));
    local_addr.sin_family = AF_INET;
    local_addr.sin_port = htons(local_port);
    local_addr.sin_addr.s_addr = mcast_addr ? htonl(INADDR_ANY) : eth->netdev->ip_addr.addr;

    if(bind(sock_fd, (struct sockaddr *)&local_addr, sizeof(local_addr)) < 0){
        LOG_E("[%s] socket bind failed: %d", eth->netdev_name, rt_get_errno());
        closesocket(sock_fd);
        return -1;
    }

    /* 加入多播组 */
    if(mcast_addr){
        struct ip_mreq mreq;
        mreq.imr_multiaddr.s_addr = inet_addr(mcast_addr);
        mreq.imr_interface.s_addr = eth->netdev->ip_addr.addr;
//        mreq.imr_interface.s_addr = htonl(INADDR_ANY);

        if(setsockopt(sock_fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0){
            LOG_E("[%s] join multicast failed: %d", eth->netdev_name, rt_get_errno());
            closesocket(sock_fd);
            return -1;
        }
        LOG_D("[%s] joined multicast: %s", eth->netdev_name, mcast_addr);
    }

    return sock_fd;
}

/* ==================== 发送线程 ==================== */
static void _tx_thread_entry(void *param)
{
    mid_eth_t eth = (mid_eth_t)param;
    int *sock_fds = RT_NULL;
    struct sockaddr_in *dest_addrs = RT_NULL;
    rt_uint8_t target_cnt;

    while(eth->flags & MID_ETH_FLAG_RUNNING){
        target_cnt = eth->tx_cfg.target_cnt;
        if(target_cnt == 0){
            rt_thread_mdelay(100);
            continue;
        }

        eth->state = MID_ETH_STATE_LINKING;
        if(!_wait_for_link(eth, RT_WAITING_FOREVER)){
            if(!(eth->flags & MID_ETH_FLAG_RUNNING)) break;
            continue;
        }

        /* 分配资源 */
        sock_fds = rt_calloc(target_cnt, sizeof(int));
        dest_addrs = rt_calloc(target_cnt, sizeof(struct sockaddr_in));
        if(!sock_fds || !dest_addrs){
            LOG_E("[%s] tx malloc failed", eth->netdev_name);
            goto _tx_cleanup;
        }

        /* 初始化目标地址和 socket */
        for(int i = 0; i < target_cnt; i++){
            sock_fds[i] = -1;
            dest_addrs[i].sin_family = AF_INET;
            dest_addrs[i].sin_port = htons(eth->tx_cfg.targets[i].port);
            inet_aton(eth->tx_cfg.targets[i].addr, &dest_addrs[i].sin_addr);
        }

        for(int i = 0; i < target_cnt; i++){
             sock_fds[i] = _create_udp_socket(eth, 0, RT_NULL);
            if(sock_fds[i] >= 0){
//                struct timeval tv = { .tv_sec = 0, .tv_usec = 100000 };  /* 100ms */
//                setsockopt(sock_fds[i], SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            } else {
                LOG_D("[%s] create tx socket[%d] failed", eth->netdev_name, i);
            }
        }

        eth->state = MID_ETH_STATE_READY;
        LOG_D("[%s] tx ready, targets: %d", eth->netdev_name, target_cnt);

        /* 发送主循环 */
        while((eth->flags & MID_ETH_FLAG_RUNNING) &&
               eth->netdev && netdev_is_link_up(eth->netdev)){

            rt_err_t ret = rt_sem_take(&eth->tx_sem, rt_tick_from_millisecond(500));
            if(ret == -RT_ETIMEOUT){
                continue;
            }

            /* 处理所有待发送数据 */
            rt_rbb_blk_t blk;
            while((blk = rt_rbb_blk_get(eth->tx_rbb)) != RT_NULL){
                rt_bool_t sent_ok = RT_FALSE;
                const void *data_ptr = blk->buf;
                rt_size_t data_len = blk->size;

//                static uint32_t send_seq = 0;

                for(int i = 0; i < target_cnt; i++){
                    if(sock_fds[i] < 0) continue;

//                    send_seq++;
                    LOG_D(">>> sendto[%d] seq=%u, ip=%s, tick=%u", 
                          i, send_seq, eth->tx_cfg.targets[i].addr, rt_tick_get());
                    
                    ssize_t sent = sendto(sock_fds[i], data_ptr, data_len, 0,
                                          (struct sockaddr *)&dest_addrs[i],
                                          sizeof(dest_addrs[i]));
                    
                    LOG_D(">>> sendto[%d] seq=%u done, ret=%d, tick=%u", 
                          i, send_seq, sent, rt_tick_get());
                    if(sent == (ssize_t)data_len){
                        sent_ok = RT_TRUE;
                    } else {
                        LOG_D("[%s] sendto[%d] failed: %d", eth->netdev_name, i, rt_get_errno());
                    }
                }

                if(sent_ok){
                    eth->stats.tx_packets++;
                    eth->stats.tx_bytes += data_len;
                    eth->stats.last_tx_tick = rt_tick_get();
                    if(eth->tx_complete){
                        eth->tx_complete(eth, data_ptr);
                    }
                } else {
                    eth->stats.tx_errors++;
                }
                
                rt_rbb_blk_free(eth->tx_rbb, blk);
            }
        }

_tx_cleanup:
        if(sock_fds){
            for(int i = 0; i < target_cnt; i++){
                if (sock_fds[i] >= 0) closesocket(sock_fds[i]);
            }
            rt_free(sock_fds);
            sock_fds = RT_NULL;
        }
        if(dest_addrs){
            rt_free(dest_addrs);
            dest_addrs = RT_NULL;
        }
        eth->state = MID_ETH_STATE_INIT;
    }

    LOG_I("[%s] tx thread exit", eth->netdev_name);
}

/* ==================== 接收线程 ==================== */
static void _rx_thread_entry(void *param)
{
    mid_eth_t eth = (mid_eth_t)param;
    int sock_fd = -1;
    rt_uint8_t *rx_temp = RT_NULL;

    rx_temp = rt_malloc(MID_ETH_RX_BLK_MAX);
    if(!rx_temp){
        LOG_E("[%s] rx temp buffer malloc failed", eth->netdev_name);
        return;
    }

    while(eth->flags & MID_ETH_FLAG_RUNNING){
        if (eth->rx_cfg.local_port == 0) {
            rt_thread_mdelay(100);
            continue;
        }

        if(!_wait_for_link(eth, RT_WAITING_FOREVER)){
            if (!(eth->flags & MID_ETH_FLAG_RUNNING)) break;
            continue;
        }

        /* 创建接收 socket */
        if(sock_fd >= 0) closesocket(sock_fd);
        sock_fd = _create_udp_socket(eth, eth->rx_cfg.local_port, eth->rx_cfg.multicast_addr);
        if(sock_fd < 0){
            rt_thread_mdelay(1000);
            continue;
        }

//        /* 设置接收超时 */注意：注释后线程无法退出
//        struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
//        setsockopt(sock_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        LOG_D("[%s] rx ready, port: %d", eth->netdev_name, eth->rx_cfg.local_port);

        /* 接收主循环 */
        while((eth->flags & MID_ETH_FLAG_RUNNING) &&
               eth->netdev && netdev_is_link_up(eth->netdev)){

            struct sockaddr_in src_addr;
            socklen_t addr_len = sizeof(src_addr);

            ssize_t recv_len = recvfrom(sock_fd, rx_temp, MID_ETH_RX_BLK_MAX, 0,
                                        (struct sockaddr *)&src_addr, &addr_len);

            if(recv_len > 0){
                /* 放入 RBB */
                rt_rbb_blk_t blk = rt_rbb_blk_alloc(eth->rx_rbb, recv_len);
                if(blk){
                    rt_memcpy(blk->buf, rx_temp, recv_len);
                    rt_rbb_blk_put(blk);

                    eth->stats.rx_packets++;
                    eth->stats.rx_bytes += recv_len;
                    eth->stats.last_rx_tick = rt_tick_get();

                    /* 通知上层 */
                    if (eth->rx_indicate) {
                        eth->rx_indicate(eth, recv_len);
                    }
                } else {
                    eth->stats.rx_dropped++;
                    LOG_W("[%s] rx buffer full, dropped", eth->netdev_name);
                }
            } else if(recv_len < 0){
                int err = rt_get_errno();
                if (err != EAGAIN && err != EWOULDBLOCK && err != ETIMEDOUT) {
                    LOG_E("[%s] recvfrom error: %d", eth->netdev_name, err);
                    eth->stats.rx_errors++;
                    if (err == EBADF || err == ENOTSOCK) break;
                }
            }
        }

        if(sock_fd >= 0){
            closesocket(sock_fd);
            sock_fd = -1;
        }
    }

    if(rx_temp) rt_free(rx_temp);
    if(sock_fd >= 0) closesocket(sock_fd);

    LOG_I("[%s] rx thread exit", eth->netdev_name);
}

/* ==================== 公共 API 实现 ==================== */

/**
 * 静态方式初始化
 */
rt_err_t mid_eth_init(mid_eth_t eth, const char *netdev_name, int domain)
{
    RT_ASSERT(eth);
    RT_ASSERT(netdev_name);

    rt_memset(eth, 0, sizeof(struct mid_eth));

    eth->netdev_name = netdev_name;
    eth->domain = domain;
    eth->state = MID_ETH_STATE_UNINIT;
    eth->flags = 0;

    /* 创建 RBB */
    eth->tx_rbb = rt_rbb_create(MID_ETH_TX_RBB_SIZE, MID_ETH_TX_BLK_NUM);
    if(!eth->tx_rbb){
        LOG_E("[%s] create tx rbb failed", netdev_name);
        goto _fail;
    }

    eth->rx_rbb = rt_rbb_create(MID_ETH_RX_RBB_SIZE, MID_ETH_RX_BLK_NUM);
    if(!eth->rx_rbb){
        LOG_E("[%s] create rx rbb failed", netdev_name);
        goto _fail;
    }

    /* 初始化同步对象 */
    char obj_name[RT_NAME_MAX];

    rt_snprintf(obj_name, sizeof(obj_name), "%s_lk", netdev_name);
    if(rt_mutex_init(&eth->lock, obj_name, RT_IPC_FLAG_PRIO) != RT_EOK){
        goto _fail;
    }

    rt_snprintf(obj_name, sizeof(obj_name), "%s_tx", netdev_name);
    if(rt_sem_init(&eth->tx_sem, obj_name, 0, RT_IPC_FLAG_PRIO) != RT_EOK){
        goto _fail;
    }

    rt_snprintf(obj_name, sizeof(obj_name), "%s_ev", netdev_name);
    if(rt_event_init(&eth->event, obj_name, RT_IPC_FLAG_FIFO) != RT_EOK){
        goto _fail;
    }

    rt_slist_init(&eth->list);
    _eth_list_add(eth);

    eth->state = MID_ETH_STATE_INIT;
    LOG_I("[%s] initialized successfully", netdev_name);
    return RT_EOK;

_fail:
    if (eth->tx_rbb) {
        rt_rbb_destroy(eth->tx_rbb);
        eth->tx_rbb = RT_NULL;
    }
    if (eth->rx_rbb) {
        rt_rbb_destroy(eth->rx_rbb);
        eth->rx_rbb = RT_NULL;
    }
    return -RT_ERROR;
}

/**
 * 动态方式创建
 */
mid_eth_t mid_eth_create(const char *netdev_name, int domain)
{
    RT_ASSERT(netdev_name);

    mid_eth_t eth = rt_calloc(1, sizeof(struct mid_eth));
    if(!eth){
        LOG_E("malloc mid_eth failed");
        return RT_NULL;
    }

    if(mid_eth_init(eth, netdev_name, domain) != RT_EOK){
        rt_free(eth);
        return RT_NULL;
    }

    eth->flags |= MID_ETH_FLAG_DYNAMIC;

    return eth;
}

rt_err_t mid_eth_set_tx_cfg(mid_eth_t eth, const mid_eth_tx_cfg_t *cfg)
{
    RT_ASSERT(eth);
    RT_ASSERT(cfg);

    rt_mutex_take(&eth->lock, RT_WAITING_FOREVER);
    rt_memcpy(&eth->tx_cfg, cfg, sizeof(mid_eth_tx_cfg_t));
    rt_mutex_release(&eth->lock);

    return RT_EOK;
}

rt_err_t mid_eth_set_rx_cfg(mid_eth_t eth, const mid_eth_rx_cfg_t *cfg)
{
    RT_ASSERT(eth);
    RT_ASSERT(cfg);

    rt_mutex_take(&eth->lock, RT_WAITING_FOREVER);
    rt_memcpy(&eth->rx_cfg, cfg, sizeof(mid_eth_rx_cfg_t));
    rt_mutex_release(&eth->lock);

    return RT_EOK;
}

rt_err_t mid_eth_set_rx_indicate(mid_eth_t eth, mid_eth_rx_ind_t rx_ind)
{
    RT_ASSERT(eth);
    eth->rx_indicate = rx_ind;
    return RT_EOK;
}

rt_err_t mid_eth_set_tx_complete(mid_eth_t eth, mid_eth_tx_done_t tx_done)
{
    RT_ASSERT(eth);
    eth->tx_complete = tx_done;
    return RT_EOK;
}

rt_err_t mid_eth_set_link_indicate(mid_eth_t eth, mid_eth_link_ind_t link_ind)
{
    RT_ASSERT(eth);
    eth->link_indicate = link_ind;
    return RT_EOK;
}

rt_err_t mid_eth_set_userdata(mid_eth_t eth, void *user_data)
{
    RT_ASSERT(eth);
    eth->user_data = user_data;
    return RT_EOK;
}

void *mid_eth_get_userdata(mid_eth_t eth)
{
    RT_ASSERT(eth);
    return eth->user_data;
}

rt_err_t mid_eth_open(mid_eth_t eth)
{
    RT_ASSERT(eth);

    if (eth->flags & MID_ETH_FLAG_RUNNING) {
        return -RT_EBUSY;
    }

    eth->flags |= MID_ETH_FLAG_RUNNING;

    char name[RT_NAME_MAX];

    /* 创建发送线程 */
    rt_snprintf(name, sizeof(name), "%s_tx", eth->netdev_name);
    eth->tx_thread = rt_thread_create(name, _tx_thread_entry, eth,
                                       MID_ETH_THREAD_STACK_SIZE,
                                       MID_ETH_THREAD_PRIORITY, 10);
    if (eth->tx_thread) {
        rt_thread_startup(eth->tx_thread);
    }

    /* 创建接收线程 */
//    rt_snprintf(name, sizeof(name), "%s_rx", eth->netdev_name);
//    eth->rx_thread = rt_thread_create(name, _rx_thread_entry, eth,
//                                       MID_ETH_THREAD_STACK_SIZE,
//                                       MID_ETH_THREAD_PRIORITY, 10);
//    if (eth->rx_thread) {
//        rt_thread_startup(eth->rx_thread);
//    }

    LOG_D("[%s] opened", eth->netdev_name);
    return RT_EOK;
}

rt_err_t mid_eth_close(mid_eth_t eth)
{
    RT_ASSERT(eth);

    if(!(eth->flags & MID_ETH_FLAG_RUNNING)){
        return RT_EOK;
    }

    eth->flags &= ~MID_ETH_FLAG_RUNNING;
    rt_event_send(&eth->event, MID_ETH_EVENT_STOP);
    rt_sem_release(&eth->tx_sem);

    rt_thread_mdelay(300);

    eth->tx_thread = RT_NULL;
    eth->rx_thread = RT_NULL;
    eth->state = MID_ETH_STATE_INIT;

    LOG_D("[%s] closed", eth->netdev_name);
    return RT_EOK;
}

rt_ssize_t mid_eth_write(mid_eth_t eth, const void *buf, rt_size_t size)
{
    RT_ASSERT(eth);
    RT_ASSERT(buf);

    if(size == 0 || size > MID_ETH_TX_BLK_MAX){
        return -RT_EINVAL;
    }

    if(eth->state != MID_ETH_STATE_READY){
        return -RT_EBUSY;
    }

    rt_rbb_blk_t blk = rt_rbb_blk_alloc(eth->tx_rbb, size);
    if(!blk) return -RT_EFULL;

    rt_memcpy(blk->buf, buf, size);
    rt_rbb_blk_put(blk);
    rt_sem_release(&eth->tx_sem);

    return (rt_ssize_t)size;
}

rt_ssize_t mid_eth_read(mid_eth_t eth, void *buf, rt_size_t size)
{
    RT_ASSERT(eth);
    RT_ASSERT(buf);

    if(size == 0){
        return -RT_EINVAL;
    }

    rt_rbb_blk_t blk = rt_rbb_blk_get(eth->rx_rbb);
    if(!blk) return 0;

    rt_size_t copy_len = (blk->size < size) ? blk->size : size;
    rt_memcpy(buf, blk->buf, copy_len);
    rt_rbb_blk_free(eth->rx_rbb, blk);

    return (rt_ssize_t)copy_len;
}

mid_eth_state_t mid_eth_get_state(mid_eth_t eth)
{
    return eth ? eth->state : MID_ETH_STATE_UNINIT;
}

/**
 * 静态方式反初始化
 */
rt_err_t mid_eth_deinit(mid_eth_t eth)
{
    RT_ASSERT(eth);

    mid_eth_close(eth);

    _eth_list_remove(eth);

    rt_mutex_detach(&eth->lock);
    rt_sem_detach(&eth->tx_sem);
    rt_event_detach(&eth->event);

    if(eth->tx_rbb){
        rt_rbb_destroy(eth->tx_rbb);
        eth->tx_rbb = RT_NULL;
    }
    if(eth->rx_rbb){
        rt_rbb_destroy(eth->rx_rbb);
        eth->rx_rbb = RT_NULL;
    }

    eth->state = MID_ETH_STATE_UNINIT;
    LOG_I("[%s] deinitialized", eth->netdev_name);

    return RT_EOK;
}

/**
 * 动态方式销毁
 */
void mid_eth_destroy(mid_eth_t eth)
{
    if(!eth) return;

    rt_bool_t is_dynamic = (eth->flags & MID_ETH_FLAG_DYNAMIC) ? RT_TRUE : RT_FALSE;

    mid_eth_deinit(eth);

    if(is_dynamic) rt_free(eth);
}

/* ==================== 源文件新增实现 ==================== */

rt_err_t mid_eth_get_stats(mid_eth_t eth, mid_eth_stats_t *stats)
{
    RT_ASSERT(eth);
    RT_ASSERT(stats);
    
    rt_mutex_take(&eth->lock, RT_WAITING_FOREVER);
    rt_memcpy(stats, &eth->stats, sizeof(mid_eth_stats_t));
    rt_mutex_release(&eth->lock);
    
    return RT_EOK;
}

rt_err_t mid_eth_clear_stats(mid_eth_t eth)
{
    RT_ASSERT(eth);
    
    rt_mutex_take(&eth->lock, RT_WAITING_FOREVER);
    rt_memset(&eth->stats, 0, sizeof(eth->stats));
    rt_mutex_release(&eth->lock);
    
    return RT_EOK;
}

const char *mid_eth_get_name(mid_eth_t eth)
{
    return eth ? eth->netdev_name : RT_NULL;
}

static struct {
    void (*rx_indicate)(const uint8_t *buf, rt_ssize_t len);
    rt_event_t event;
    rt_mq_t mq;
    struct netdev *netdev;
    uint8_t cabinet_id;
} udp;

static rt_err_t udp_link_ind(rt_bool_t is_up) {
    if (udp.event == RT_NULL) return RT_ERROR;
    
    if(is_up) {
        rt_event_send(udp.event, UDP_ETH_EVENT_TX_LINK_UP);
        rt_event_send(udp.event, UDP_ETH_EVENT_RX_LINK_UP);
    }
    else {
        rt_event_send(udp.event, UDP_ETH_EVENT_TX_LINK_DN);
        rt_event_send(udp.event, UDP_ETH_EVENT_RX_LINK_DN);
    }
    return RT_EOK;
}

static void _udp_tx_thread_entry(void *param) {
    int sock_fd;
    struct sockaddr_in dest_addrs = {0};

    while(1){
        if (!(udp.netdev && netdev_is_link_up(udp.netdev))) {
            rt_uint32_t evt;
            LOG_D("udp tx: waiting for link up...");
            rt_event_recv(udp.event, UDP_ETH_EVENT_TX_LINK_UP,
                      RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR,
                      RT_WAITING_FOREVER, &evt);
            /* 再次确认 */
            if (!(udp.netdev && netdev_is_link_up(udp.netdev))) {
                rt_thread_mdelay(1000);
                continue;
            }
        }
        /* 初始化目标地址和 socket */
        sock_fd = -1;
        dest_addrs.sin_family   = AF_INET;
        dest_addrs.sin_port     = htons(7000);
        if (udp.cabinet_id == 1)
            inet_aton("192.168.62.11", &dest_addrs.sin_addr);
        else
            inet_aton("192.168.62.12", &dest_addrs.sin_addr);

        sock_fd = socket(AF_WIZ, SOCK_DGRAM, 0);
        if(sock_fd < 0){
            rt_thread_mdelay(1000);
            continue;
        }

        /* 地址重用 */
        int opt = 1;
        setsockopt(sock_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    
        /* 绑定本地地址 */
        struct sockaddr_in local_addr;
        rt_memset(&local_addr, 0, sizeof(local_addr));
        local_addr.sin_family = AF_INET;
        local_addr.sin_port = htons(0);
        local_addr.sin_addr.s_addr = udp.netdev->ip_addr.addr;

        if(bind(sock_fd, (struct sockaddr *)&local_addr, sizeof(local_addr)) < 0){
            LOG_E("udp tx socket bind failed");
            closesocket(sock_fd);
            rt_thread_mdelay(1000);
            continue;
        }

        /* 发送主循环 */
        while (udp.netdev && netdev_is_link_up(udp.netdev)) {
            uint8_t buf[32] = {0};
            rt_ssize_t len = rt_mq_recv(udp.mq, buf, sizeof(buf), RT_WAITING_FOREVER);
            if(len <= 0) continue;
            ssize_t sent = sendto(sock_fd, buf, len, 0, (const struct sockaddr *)&dest_addrs, sizeof(dest_addrs));
            if (sent != len) {
                LOG_E("udp tx sendto failed，%d!=%d",sent, len);
                break;
            }
        }

        if(sock_fd) closesocket(sock_fd);
        rt_thread_mdelay(1000);
    }
}

static void _udp_rx_thread_entry(void *param) {
    int sock_fd;
    struct sockaddr_in dest_addrs = {0};

    while(1){
        rt_uint32_t evt;
        rt_event_recv(udp.event, UDP_ETH_EVENT_RX_LINK_UP,
                  RT_EVENT_FLAG_OR | RT_EVENT_FLAG_CLEAR,
                  RT_WAITING_FOREVER, &evt);

        sock_fd = socket(AF_WIZ, SOCK_DGRAM, 0);
        if(sock_fd < 0){
            rt_thread_mdelay(1000);
            continue;
        }

        /* 地址重用 */
        int opt = 1;
        setsockopt(sock_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    
        /* 绑定本地地址 */
        struct sockaddr_in local_addr;
        rt_memset(&local_addr, 0, sizeof(local_addr));
        local_addr.sin_family = AF_INET;
        local_addr.sin_port = htons(7000);
        local_addr.sin_addr.s_addr = udp.netdev->ip_addr.addr;

        if(bind(sock_fd, (struct sockaddr *)&local_addr, sizeof(local_addr)) < 0){
            LOG_E("udp rx socket bind failed");
            closesocket(sock_fd);
            rt_thread_mdelay(1000);
            continue;
        }
        
        struct in_addr expected_ip;
        if (udp.cabinet_id == 1)
            inet_aton("192.168.62.11", &expected_ip);
        else
            inet_aton("192.168.62.12", &expected_ip);

        /* 接收主循环 */
        while (udp.netdev && netdev_is_link_up(udp.netdev)) {
            struct sockaddr_in src_addr;
            socklen_t addr_len = sizeof(src_addr);
            uint8_t buf[32] = {0};
            rt_ssize_t len = recvfrom(sock_fd, buf, sizeof(buf), 0, (struct sockaddr *)&src_addr, &addr_len);
            if (len == 0) {
                LOG_E("udp rx recvfrom failed");
                continue;
            }
            else if (len < 0) {
                LOG_E("udp rx recvfrom re-setup");
                break;
            }
            
            if (src_addr.sin_addr.s_addr != expected_ip.s_addr) {
                continue;
            }
            
            if (len > 7) {
                if (buf[5] != udp.cabinet_id) {
                    LOG_E("udp rx recvfrom id:%d!=%d", udp.cabinet_id, buf[5]);
                    continue;
                }
                if (udp.rx_indicate)
                    udp.rx_indicate(buf, len);
            }
        }

        if(sock_fd) closesocket(sock_fd);
        rt_thread_mdelay(1000);
    }
}

void mid_udp_init(uint8_t cabinet_id) {
    void (*rx_ind)(const uint8_t *buf, rt_ssize_t len) = udp.rx_indicate;
    rt_memset(&udp, 0, sizeof(udp));
    udp.rx_indicate = rx_ind;
    udp.event = rt_event_create("udp_evt", RT_IPC_FLAG_FIFO);
    if (udp.event == RT_NULL) return;
    
    udp.mq = rt_mq_create("udp_mq", 32, 4, RT_IPC_FLAG_FIFO);
    if (udp.mq == RT_NULL) {
        rt_event_delete(udp.event);
        return;
    }
    
    /* 创建发送线程 */
    rt_thread_t tx_thread = rt_thread_create("udp_Tx", _udp_tx_thread_entry, RT_NULL,
                                       1024,
                                       MID_ETH_THREAD_PRIORITY, 3);
    if (tx_thread) {
        rt_thread_startup(tx_thread);
    }

    /* 创建接收线程 */
    rt_thread_t rx_thread = rt_thread_create("udp_Rx", _udp_rx_thread_entry, RT_NULL,
                                       1024,
                                       MID_ETH_THREAD_PRIORITY, 3);
    if (rx_thread) {
        rt_thread_startup(rx_thread);
    }
    udp.netdev = netdev_get_by_name("e1");
    udp.cabinet_id = cabinet_id;
}

void mid_udp_set_rx_indicate(void (*rx_ind)(const uint8_t *buf, rt_ssize_t len)) {
    udp.rx_indicate = rx_ind;
}

void mid_udp_write(uint8_t depres, uint8_t req) {
    uint8_t buf[17] = {0};
    buf[0] = 0xA9;
    buf[1] = 0x9A;
    buf[2] = 0x11;
    buf[3] = 0x07;
    buf[4] = 0x09;
    buf[5] = udp.cabinet_id;
    buf[6] = depres;
    buf[7] = req;
    buf[16] = (uint8_t)(0x64 + udp.cabinet_id + depres + req);
    rt_mq_send(udp.mq, buf, sizeof(buf));
}

//#define MID_ETH_USING_MSH
#if defined(FINSH_USING_MSH) && defined(MID_ETH_USING_MSH)
static void eth_stat(int argc, char **argv)
{
    rt_slist_t *node;
    if(!_eth_list_inited) {
        rt_kprintf("eth list not initialized\n");
        return;
    }
    
    rt_mutex_take(&_eth_list_lock, RT_WAITING_FOREVER);
    rt_slist_for_each(node, &_eth_list){
        mid_eth_t eth = rt_slist_entry(node, struct mid_eth, list);
        rt_kprintf("[%s] state=%d tx=%u/%u rx=%u/%u err=%u/%u drop=%u\n",
                   eth->netdev_name, eth->state,
                   eth->stats.tx_packets, eth->stats.tx_bytes,
                   eth->stats.rx_packets, eth->stats.rx_bytes,
                   eth->stats.tx_errors, eth->stats.rx_errors,
                   eth->stats.rx_dropped);
    }
    rt_mutex_release(&_eth_list_lock);
}
MSH_CMD_EXPORT(eth_stat, show mid_eth status);
#endif
