// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_MODBUS_FACTORY_RESTORE_H
#define WIDETEMP_MODBUS_FACTORY_RESTORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WD_FACTORY_RESTORE_REG 0x0311u
#define WD_FACTORY_RESTORE_VALUE 0x0001u

/* Returns true only when the pending restore state was persisted. */
typedef bool (*ModbusFactoryRestoreRequest)(void);

/* FC03 0x0311 qty 1 reports capability value 1 when the installed bootloader
 * supports boot-state restore. FC06 0x0311 value 1 persists the bootloader
 * restore request and sets reset. When unsupported, the register behaves as
 * unimplemented (exception 02) and FC06 never writes the state. */
static inline size_t wd_factory_restore_reply(const uint8_t *request, size_t len,
                                              uint8_t response[13],
                                              bool supported,
                                              ModbusFactoryRestoreRequest request_restore,
                                              int *reset)
{
    size_t i;
    *reset = 0;
    if (len != 12 || request[2] != 0 || request[3] != 0 ||
        request[4] != 0 || request[5] != 6 || request[6] != 1 ||
        request[8] != (WD_FACTORY_RESTORE_REG >> 8) ||
        request[9] != (WD_FACTORY_RESTORE_REG & 0xff))
        return 0;

    if (request[7] != 3 && request[7] != 6)
        return 0;
    for (i = 0; i < 7; ++i)
        response[i] = request[i];
    response[7] = request[7];

    if (!supported) {
        response[5] = 3;
        response[7] |= 0x80;
        response[8] = 0x02;
        return 9;
    }

    if (request[10] == 0 && request[11] == 1) {
        if (request[7] == 3) {
            response[5] = 5;
            response[8] = 2;
            response[9] = 0;
            response[10] = 1;
            return 11;
        }
        if (request_restore != NULL && request_restore()) {
            for (i = 8; i < 12; ++i)
                response[i] = request[i];
            *reset = 1;
            return 12;
        }
        response[5] = 3;
        response[7] |= 0x80;
        response[8] = 0x04;
        return 9;
    }
    response[5] = 3;
    response[7] |= 0x80;
    response[8] = 0x03;
    return 9;
}

#endif
