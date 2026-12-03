 /*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef __DETECTOR_H
#define __DETECTOR_H

#define CAN_ID_DETECTOR_REQ_BASE            0x0000FE00	/* MCUÇëÇóÌ½²âÆ÷ */
#define CAN_ID_DETECTOR_RSP_BASE            0x1000FE00	/* Ì½²âÆ÷ÏìÓ¦ */

#define CAN_ID_DETECTOR_REQ(id)             (CAN_ID_DETECTOR_REQ_BASE + (id))
#define CAN_ID_DETECTOR_RSP(id)             (CAN_ID_DETECTOR_RSP_BASE + (id))

#define IS_DETECTOR_REQ_ID(id)              ((id) > CAN_ID_DETECTOR_REQ_BASE &&                     \
                                            (id) <= CAN_ID_DETECTOR_REQ_BASE + DETECTOR_DEF_NUM)
#define IS_DETECTOR_RSP_ID(id)              ((id) > CAN_ID_DETECTOR_RSP_BASE &&                     \
                                            (id) <= CAN_ID_DETECTOR_RSP_BASE + DETECTOR_DEF_NUM)

#define GET_DETECTOR_ID_FROM_REQ(can_id)    ((can_id) - CAN_ID_DETECTOR_REQ_BASE)
#define GET_DETECTOR_ID_FROM_RSP(can_id)    ((can_id) - CAN_ID_DETECTOR_RSP_BASE)

extern QActive * const AO_Detector;

void Detector_ctor(void);
void Detector_start(QPrioSpec const prioSpec,
    QEvt const * * const qSto,
    uint_fast16_t const qLen,
    void * const stkSto,
    uint_fast16_t const stkSize,
    void const * const name);
    

#endif
