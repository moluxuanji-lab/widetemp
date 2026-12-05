// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_MODBUS_RESTART_BENCH_H
#define WIDETEMP_MODBUS_RESTART_BENCH_H

#include <stddef.h>
#include <stdint.h>

#define WD_RESTART_REG 0x0310u

/* Applies only to fully framed requests from the current TCP connection.
 * Returns 0 to let the existing read-only implementation handle other addresses. */
static inline size_t wd_restart_reply(const uint8_t *request, size_t len, int armed,
                                      uint8_t response[13], int *restart)
{
    size_t i;
    *restart = 0;
    if (len != 12 || request[2] != 0 || request[3] != 0 ||
        request[4] != 0 || request[5] != 6 || request[6] != 1 || request[8] != (WD_RESTART_REG >> 8) ||
        request[9] != (WD_RESTART_REG & 0xff))
        return 0;

    if (request[7] != 3 && request[7] != 6)
        return 0;
    for (i = 0; i < 7; ++i)
        response[i] = request[i];
    response[7] = request[7];
    if (request[10] == 0 && request[11] == 1) {
        if (request[7] == 3) {
            response[5] = 5;
            response[8] = 2;
            response[9] = 0;
            response[10] = armed ? 1 : 0;
            return 11;
        }
        if (armed) {
            for (i = 8; i < 12; ++i)
                response[i] = request[i];
            *restart = 1;
            return 12;
        }
    }
    response[5] = 3;
    response[7] |= 0x80;
    response[8] = (request[10] == 0 && request[11] == 1) ? 0x06 : 0x03;
    return 9;
}
#endif
