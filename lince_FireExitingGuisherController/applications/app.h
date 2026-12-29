/*
 * Copyright (c) 2025 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */

#ifndef __APP_H
#define __APP_H

#include "qpc.h"

typedef enum {
    APP_REBOOT_NONE     = 0,
    APP_REBOOT_BTN      = 1,
    APP_REBOOT_MODBUS   = 2,
    APP_REBOOT_FACTORY  = 3,
    APP_REBOOT_OTA      = 4,
    APP_REBOOT_MSH      = 5,
    APP_REBOOT_SYSWATCH = 6,
    APP_REBOOT_ASSERT   = 7,
} AppRebootReason;

void App_setRebootReason(AppRebootReason reason);
rt_bool_t App_isLogReady(void);
rt_err_t App_ulogFlush(rt_int32_t timeout_ms);
void App_init(void);
void App_Start(void);

#endif
