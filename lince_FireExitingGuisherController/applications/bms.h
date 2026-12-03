 /*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef __BMS_H
#define __BMS_H

#define BMS_CAN_ID_UPLOAD               0x18FF301D
#define BMS_CAN_ID_TEMP                 0x10FE0000
#define BMS_CAN_ID_TIME                 0x10FF0000

#define BMS_IS_VALID_ID(id)             (((id) == BMS_CAN_ID_TEMP) || ((id) == BMS_CAN_ID_TIME))

extern QActive * const AO_BMS;

void BMS_ctor(void);
void BMS_start(QPrioSpec const prioSpec,
    QEvt const * * const qSto,
    uint_fast16_t const qLen,
    void * const stkSto,
    uint_fast16_t const stkSize,
    void const * const name);

#endif
