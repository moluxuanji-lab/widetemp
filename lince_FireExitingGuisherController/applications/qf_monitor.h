/*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef __QF_MONITOR_H
#define __QF_MONITOR_H

#define QF_MONITOR_MAX_POOLS        QF_MAX_EPOOL

typedef struct {
    uint16_t block_size;        /* 块大小 */
    uint16_t total_blocks;      /* 总块数 */
    uint16_t free_blocks;       /* 当前空闲数 */
    uint16_t min_free;          /* 历史最小空闲数（水位线）*/
} QfPoolStats;

typedef struct {
    uint8_t pool_count;
    QfPoolStats pools[QF_MONITOR_MAX_POOLS];
    uint32_t total_memory;
    rt_tick_t sample_time;
} QfMonitorStats;

void qf_monitor_init(void);
void qf_monitor_get_stats(QfMonitorStats *stats);
void qf_monitor_print_stats(void);
void qf_monitor_reset_watermark(void);
uint8_t qf_monitor_is_healthy(void);
int qf_monitor_get_usage(uint8_t pool_id);
void qf_monitor_check_and_log(rt_bool_t log_summary, rt_uint64_t uptime_min);

#endif /* __QF_MONITOR_H */
