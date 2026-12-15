 /*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef _PARAS_H
#define _PARAS_H


#include <stdbool.h>

extern QActive * const AO_Paras;

/* MSH writers: refuse and explain a boot-time recovery before posting. */
bool Paras_check_legacy_edit(void);

void Paras_ctor(void);
void Paras_start(QPrioSpec const prioSpec,
                 QEvt const * * const qSto,
                 uint_fast16_t const qLen,
                 void * const stkSto,
                 uint_fast16_t const stkSize,
                 void const * const name);

#endif
