/*
 * Copyright (c) 2025 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author        Version     Notes
 * 2025-01-12     moluxuanji    1.0.0       first version
 */

#define QP_IMPL
#include "qf_port.h"
#include "qf_pkg.h"
#include "qpc.h"
#include "qf_monitor.h"

#define DBG_TAG     "qf_mon"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>

/* ======================== 配置 ======================== */
#define POOL_WARN_THRESHOLD     80U     /* 使用率告警阈值 (%) */
#define POOL_CRIT_THRESHOLD     95U     /* 使用率危险阈值 (%) */

/* ======================== 私有函数 ======================== */
static const char* pool_name(uint8_t idx) {
    static const char* names[] = {"Small", "Med", "Large", "Extra"};
    return (idx < sizeof(names)/sizeof(names[0])) ? names[idx] : "Pool";
}

static uint16_t calc_usage_pct(uint16_t used, uint16_t total) {
    return (total > 0U) ? (uint16_t)(used * 100U / total) : 0U;
}

/* ======================== 实现 ======================== */
void qf_monitor_init(void) {
    LOG_I("QF monitor init(QP/C %s, max_pools=%u)", QP_VERSION_STR, QF_MAX_EPOOL);
}

void qf_monitor_get_stats(QfMonitorStats *stats) {
    if(stats == RT_NULL) return;
    
    rt_memset(stats, 0, sizeof(QfMonitorStats));
    stats->sample_time = rt_tick_get();
    stats->pool_count = (uint8_t)QF_maxPool_;
    
#if (QF_MAX_EPOOL > 0U)
    for (uint_fast8_t i = 0U; i < QF_maxPool_; ++i) {
        if (i >= QF_MONITOR_MAX_POOLS) break;
        
        QMPool const *pool = &QF_ePool_[i];
        QfPoolStats *ps = &stats->pools[i];
        
        ps->block_size = (uint16_t)pool->blockSize;
        ps->total_blocks = (uint16_t)pool->nTot;
        ps->free_blocks = (uint16_t)pool->nFree;
        ps->min_free = (uint16_t)pool->nMin;
        
        stats->total_memory += (uint32_t)pool->blockSize * pool->nTot;
    }
#endif
}

void qf_monitor_print_stats(void) {
    QfMonitorStats stats;
    qf_monitor_get_stats(&stats);
    
    rt_kprintf("\n[QP/C] v%s %u pools tick:%lu\n",
               QP_VERSION_STR, stats.pool_count, (unsigned long)stats.sample_time);
    rt_kprintf("Pool  Size  Tot Free Min  Peak\n");
    rt_kprintf("----  ---- ---- ---- ---- ------\n");
    
    for (uint8_t i = 0; i < stats.pool_count; i++) {
        QfPoolStats *p = &stats.pools[i];
        uint16_t peak = p->total_blocks - p->min_free;
        uint16_t pct = calc_usage_pct(peak, p->total_blocks);
        
        char m = (pct >= POOL_CRIT_THRESHOLD) ? '!' : 
                 (pct >= POOL_WARN_THRESHOLD) ? '*' : ' ';
        
        rt_kprintf("%-4s %5u %4u %4u %4u %3u%%%c\n",
                   pool_name(i), (unsigned)p->block_size,
                   (unsigned)p->total_blocks, (unsigned)p->free_blocks,
                   (unsigned)p->min_free, (unsigned)pct, m);
    }
    rt_kprintf("Mem:%luB %s\n", (unsigned long)stats.total_memory,
               qf_monitor_is_healthy() ? "OK" : "WARN");
}

void qf_monitor_reset_watermark(void) {
#if (QF_MAX_EPOOL > 0U)
    QF_CRIT_STAT_
    QF_CRIT_E_();
    
    for (uint_fast8_t i = 0U; i < QF_maxPool_; ++i) {
        QMPool *pool = &QF_ePool_[i];
        pool->nMin = pool->nFree;
    }
    
    QF_CRIT_X_();
#endif
    
    LOG_I("watermark reset");
}

uint8_t qf_monitor_is_healthy(void) {
#if (QF_MAX_EPOOL > 0U)
    for (uint_fast8_t i = 0U; i < QF_maxPool_; ++i) {
        QMPool const *pool = &QF_ePool_[i];
        
        if(pool->nTot == 0U) continue;
        
        uint16_t peak = (uint16_t)(pool->nTot - pool->nMin);
        uint16_t pct = calc_usage_pct(peak, (uint16_t)pool->nTot);
        
        if (pct >= POOL_WARN_THRESHOLD) {
            return RT_FALSE;
        }
    }
#endif
    return RT_TRUE;
}

int qf_monitor_get_usage(uint8_t pool_id) {
#if (QF_MAX_EPOOL > 0U)
    if (pool_id >= QF_maxPool_) return -1;
    
    QMPool const *pool = &QF_ePool_[pool_id];
    if (pool->nTot == 0U) return 0;
    
    uint16_t used = (uint16_t)(pool->nTot - pool->nFree);
    return (int)calc_usage_pct(used, (uint16_t)pool->nTot);
#else
    RT_UNUSED(pool_id);
    return -1;
#endif
}

/* ======================== MSH 命令 ======================== */
//#define QF_USING_MSH
#if defined(FINSH_USING_MSH) && defined(QF_USING_MSH)
static void qfpool(int argc, char **argv) {
    if (argc < 2) {
        qf_monitor_print_stats();
        return;
    }
    
    if (rt_strcmp(argv[1], "reset") == 0) {
        qf_monitor_reset_watermark();
        rt_kprintf("Watermark reset\n");
    }
    else if (rt_strcmp(argv[1], "help") == 0) {
        rt_kprintf("\nUsage:\n");
        rt_kprintf("  qfpool              - Full statistics\n");
        rt_kprintf("  qfpool reset        - Reset watermark\n");
        rt_kprintf("\nMarkers: *=warn(>=%u%%) !=critical(>=%u%%)\n",
                   POOL_WARN_THRESHOLD, POOL_CRIT_THRESHOLD);
    } else {
        rt_kprintf("Unknown: %s (try 'qfpool help')\n", argv[1]);
    }
}
MSH_CMD_EXPORT(qfpool, QP/C pool monitor [reset|help]);

#endif /* FINSH_USING_MSH */
