#include <rtthread.h>
#include <rthw.h>
#include <ulog.h>
#include "qpc.h"

static rt_timer_t qpc_tick_timer;

//void QF_onClockTick(void *parameter) {
//    QF_TICK_X(0U, (void *)0);  /* perform the QF clock tick processing */
//}
void QF_onClockTick(void){
    QF_TICK_X(0U, (void *)0);  /* perform the QF clock tick processing */
}
void QF_onStartup(void) {
//    qpc_tick_timer = rt_timer_create("qpc_tick", QF_onClockTick,
//                                            RT_NULL, 10,
//                                            RT_TIMER_FLAG_PERIODIC);
//    rt_timer_start(qpc_tick_timer);
    rt_tick_sethook(QF_onClockTick);
}

void QF_onCleanup(void) {
    rt_timer_stop(qpc_tick_timer);
}

void Q_onAssert(char const * const module, int loc) {
    static volatile rt_bool_t in_assert = RT_FALSE;
    rt_base_t level = rt_hw_interrupt_disable();
    rt_bool_t reentered = in_assert;
    in_assert = RT_TRUE;
    rt_hw_interrupt_enable(level);

    const char *mod = (module != RT_NULL) ? module : "unknown";
    /* Always emit assertion location over rt_kprintf first so diagnostics survive
     * even if ulog's async ring-block buffer is full or busy. */
    rt_kprintf("[A/qpc] Q_onAssert: %s:%d\n", mod, loc);
    /* Only touch ulog/DFS in non-reentered thread context with scheduler available;
     * ISR, scheduler-locked, or reentered assertions must never take ulog/FS locks. */
    if (!reentered && rt_interrupt_get_nest() == 0 && rt_scheduler_is_available()) {
        ulog_output(LOG_LVL_ASSERT, "qpc", RT_TRUE, "Q_onAssert: %s:%d", mod, loc);
        ulog_flush();
    }

    /* Lock scheduler in thread context so syswatch (prio 0) cannot keep feeding
     * IWDG while rt_assert_handler() spins; IWDG then resets the board in ~5s. */
    if (rt_interrupt_get_nest() == 0) {
        rt_enter_critical();
    }
    rt_assert_handler(mod, "", loc);
    rt_hw_interrupt_disable();
    while (1) {
        /* Hold for IWDG reset per design (do not force immediate reset or close valves). */
    }
}
