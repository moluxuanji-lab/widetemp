// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_restart_bench.h"

#undef NDEBUG
#include <assert.h>
#include <string.h>

int main(void)
{
    uint8_t request[12] = {0x12,0x34,0,0,0,6,1,3,3,0x10,0,1};
    uint8_t response[13];
    int restart;
    assert(wd_restart_reply(request, sizeof request, 0, response, &restart) == 11);
    assert(response[0] == 0x12 && response[1] == 0x34 && response[5] == 5 &&
           response[7] == 3 && response[8] == 2 && response[9] == 0 && response[10] == 0 && !restart);
    assert(wd_restart_reply(request, sizeof request, 1, response, &restart) == 11);
    assert(response[10] == 1 && !restart);
    request[7] = 6;
    assert(wd_restart_reply(request, sizeof request, 0, response, &restart) == 9);
    assert(response[7] == 0x86 && response[8] == 6 && !restart);
    assert(wd_restart_reply(request, sizeof request, 1, response, &restart) == sizeof request);
    assert(!memcmp(response, request, sizeof request) && restart);
    request[11] = 2;
    assert(wd_restart_reply(request, sizeof request, 1, response, &restart) == 9);
    assert(response[7] == 0x86 && response[8] == 3 && !restart);
    request[6] = 2;
    assert(wd_restart_reply(request, sizeof request, 1, response, &restart) == 0 && !restart);
    request[6] = 1;
    request[9] = 0x11;
    assert(wd_restart_reply(request, sizeof request, 1, response, &restart) == 0 && !restart);
    request[9] = 0x10;
    request[5] = 5;
    assert(wd_restart_reply(request, sizeof request, 1, response, &restart) == 0 && !restart);
    assert(wd_restart_reply(request, 7, 1, response, &restart) == 0 && !restart);
    return 0;
}
