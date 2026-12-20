// SPDX-License-Identifier: GPL-3.0-or-later
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t rt_uint8_t, enum_t, rt_bool_t;
typedef uint16_t rt_uint16_t;
typedef uint32_t rt_uint32_t, rt_tick_t;
typedef uint64_t rt_uint64_t;
typedef int rt_err_t, QState, QSignal, QTimeEvt, QPrioSpec;
typedef struct { int prio; } QActive;
typedef struct { QSignal sig; } QEvt;
struct rt_can_msg { uint32_t id; uint8_t ide, rtr, len, data[8]; };
enum { RT_EOK, RT_ERROR, RT_EEMPTY, RT_EIO, RT_EINVAL };
enum { Q_ENTRY_SIG = 1, Q_EXIT_SIG, Q_USER_SIG = 4 };
#define RT_NULL NULL
#define RT_UNUSED(x) ((void)(x))
#define RT_FALSE 0
#define RT_TRUE 1
#define Q_EVT_CAST(type) ((const type *)e)
#define Q_HANDLED() 1
#define Q_SUPER(...) 0
#define Q_NEW(type, signal) (&(type){.super = {signal}})
#define LOG_D(...) ((void)0)
#define LOG_I(...) ((void)0)
#define LOG_W(...) ((void)0)
#define LOG_E(...) ((void)0)
#include "config.h"
#include "signals.h"
#include "events.h"
