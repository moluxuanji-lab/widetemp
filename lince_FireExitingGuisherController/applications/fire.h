 /*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef __FIRE_H
#define __FIRE_H

extern QActive * const AO_Fire;

void Fire_ctor(void);
void Fire_start(QPrioSpec const prioSpec,
    QEvt const * * const qSto,
    uint_fast16_t const qLen,
    void * const stkSto,
    uint_fast16_t const stkSize,
    void const * const name);

#endif /* FIRE_HSM_H */
