/*
 * Copyright (c) 2025 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2026-01-12     moluxuanji   	1.0.0		first version
 */

#include <rtthread.h>
#include <rtdevice.h>
#include <board.h>
#include "app.h"

int main(void)
{
    QF_init();
    App_init();
    App_Start();
    return QF_run();
}
