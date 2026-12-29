/*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef __CANBUS_H
#define __CANBUS_H

typedef enum {
    CAN_PORT_1 = 0,
    CAN_PORT_2,
    CAN_PORT_NUM,
    CAN_PORT_ALL = 0xFF
} CanPort;

typedef enum {
    CAN_MATCH_EXACT = 0,            /* æ´»∑∆•≈‰ */
    CAN_MATCH_MASK,                 /* —⁄¬Î∆•≈‰ */
    CAN_MATCH_RANGE,                /* ∑∂Œß∆•≈‰ */
} CanMatchMode_t;

extern QActive * const AO_Canbus;

void Canbus_ctor(void);

void Canbus_start(QPrioSpec const prioSpec,
    QEvt const * * const qSto,
    uint_fast16_t const qLen,
    void * const stkSto,
    uint_fast16_t const stkSize,
    void const * const name);

void Canbus_getPortStats(uint8_t port,
    rt_uint32_t *rx,
    rt_uint32_t *tx,
    rt_uint32_t *err);

#endif /* __CANBUS_H */
