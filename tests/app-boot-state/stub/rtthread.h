#ifndef WIDETEMP_HOST_RTTHREAD_H
#define WIDETEMP_HOST_RTTHREAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef int rt_err_t;
typedef uint8_t rt_uint8_t;
typedef uint32_t rt_uint32_t;

#define RT_EOK 0
#define RT_ERROR 1
#define RT_ENOMEM 5
#define RT_IPC_FLAG_PRIO 0x01
#define RT_WAITING_FOREVER (-1)
#define RT_NULL NULL
#define RT_UNUSED(x) ((void)(x))

struct rt_mutex {
    int initialized;
    int locked;
};

struct rt_thread {
    void *entry;
    void *parameter;
};

typedef struct rt_thread *rt_thread_t;

rt_err_t rt_mutex_init(struct rt_mutex *mutex, const char *name, rt_uint8_t flag);
rt_err_t rt_mutex_take(struct rt_mutex *mutex, int32_t timeout);
rt_err_t rt_mutex_release(struct rt_mutex *mutex);
rt_thread_t rt_thread_create(const char *name, void (*entry)(void *), void *parameter,
                             uint32_t stack_size, rt_uint8_t priority, uint32_t tick);
rt_err_t rt_thread_startup(rt_thread_t thread);
void rt_thread_mdelay(uint32_t ms);

/* Registration macros retain otherwise-static init functions. */
#define INIT_ENV_EXPORT(fn) int (*fn##_env_export_ref)(void) = (fn)
#define INIT_APP_EXPORT(fn) int (*fn##_app_export_ref)(void) = (fn)

#endif
