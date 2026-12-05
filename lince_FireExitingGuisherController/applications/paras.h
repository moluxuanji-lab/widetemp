 /*
 * Copyright (c) 2026 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */
 
#ifndef _PARAS_H
#define _PARAS_H

#if defined(WIDETEMP_MODBUS_BENCH) && defined(WIDETEMP_MODBUS_CONFIG_WRITE_BENCH)
#include "config_store.h"
/* Staged snapshot only; callers must not represent it as active settings. */
ConfigStoreResult paras_config_store_load(ConfigStore *out);
ConfigStoreResult paras_config_store_save(const ConfigStore *next);
#endif

extern QActive * const AO_Paras;

void Paras_ctor(void);
void Paras_start(QPrioSpec const prioSpec,
                 QEvt const * * const qSto,
                 uint_fast16_t const qLen,
                 void * const stkSto,
                 uint_fast16_t const stkSize,
                 void const * const name);

#endif
