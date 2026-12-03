 /*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef __LOGXFER_H
#define __LOGXFER_H

extern QActive * const AO_LogXfer;

void LogXfer_ctor(void);
void LogXfer_start(QPrioSpec const prioSpec,
                   QEvt const * * const qSto,
                   uint_fast16_t const qLen,
                   void * const stkSto,
                   uint_fast16_t const stkSize,
                   void const * const name);
    

#endif
