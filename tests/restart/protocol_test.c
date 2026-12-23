// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_restart.h"
#include "modbus_factory_restore.h"

#undef NDEBUG
#include <assert.h>
#include <string.h>

static bool test_restore_result = true;
static int restore_calls;
static bool test_restore(void)
{
    ++restore_calls;
    return test_restore_result;
}

int main(void)
{
    uint8_t request[12] = {0x12,0x34,0,0,0,6,1,3,3,0x10,0,1};
    uint8_t response[13];
    int restart;
    assert(wd_restart_reply(request, sizeof request, response, &restart) == 11);
    assert(response[0] == 0x12 && response[1] == 0x34 && response[5] == 5 &&
           response[7] == 3 && response[8] == 2 && response[9] == 0 && response[10] == 1 && !restart);
    request[7] = 6;
    assert(wd_restart_reply(request, sizeof request, response, &restart) == sizeof request);
    assert(!memcmp(response, request, sizeof request) && restart);
    request[11] = 2;
    assert(wd_restart_reply(request, sizeof request, response, &restart) == 9);
    assert(response[7] == 0x86 && response[8] == 3 && !restart);
    request[6] = 2;
    assert(wd_restart_reply(request, sizeof request, response, &restart) == 0 && !restart);
    request[6] = 1;
    request[9] = 0x11;
    assert(wd_restart_reply(request, sizeof request, response, &restart) == 0 && !restart);
    request[9] = 0x10;
    request[5] = 5;
    assert(wd_restart_reply(request, sizeof request, response, &restart) == 0 && !restart);
    assert(wd_restart_reply(request, 7, response, &restart) == 0 && !restart);

    uint8_t factory[12] = {0x34, 0x56, 0, 0, 0, 6, 1, 3, 3, 0x11, 0, 1};
    int factory_reset;
    assert(wd_factory_restore_reply(factory, sizeof factory, response, true, test_restore, &factory_reset) == 11);
    assert(response[0] == 0x34 && response[1] == 0x56 && response[5] == 5 &&
           response[7] == 3 && response[8] == 2 && response[9] == 0 && response[10] == 1 && !factory_reset);
    factory[7] = 6;
    restore_calls = 0;
    assert(wd_factory_restore_reply(factory, sizeof factory, response, true, test_restore, &factory_reset) == sizeof factory);
    assert(!memcmp(response, factory, sizeof factory) && factory_reset && restore_calls == 1);
    factory[11] = 2;
    assert(wd_factory_restore_reply(factory, sizeof factory, response, true, test_restore, &factory_reset) == 9);
    assert(response[7] == 0x86 && response[8] == 3 && !factory_reset);
    factory[11] = 1;
    test_restore_result = false;
    assert(wd_factory_restore_reply(factory, sizeof factory, response, true, test_restore, &factory_reset) == 9);
    assert(response[7] == 0x86 && response[8] == 4 && !factory_reset);
    test_restore_result = true;
    factory[6] = 2;
    assert(wd_factory_restore_reply(factory, sizeof factory, response, true, test_restore, &factory_reset) == 0 && !factory_reset);
    factory[6] = 1;
    factory[9] = 0x10;
    assert(wd_factory_restore_reply(factory, sizeof factory, response, true, test_restore, &factory_reset) == 0 && !factory_reset);
    factory[9] = 0x11;
    factory[5] = 5;
    assert(wd_factory_restore_reply(factory, sizeof factory, response, true, test_restore, &factory_reset) == 0 && !factory_reset);
    assert(wd_factory_restore_reply(factory, 11, response, true, test_restore, &factory_reset) == 0 && !factory_reset);

    /* Bootloaders before v1.1.0 report the register as unimplemented (02). */
    factory[5] = 6;
    factory[6] = 1;
    factory[7] = 3;
    factory[9] = 0x11;
    factory[11] = 1;
    restore_calls = 0;
    assert(wd_factory_restore_reply(factory, sizeof factory, response, false, test_restore, &factory_reset) == 9);
    assert(response[7] == 0x83 && response[8] == 2 && !factory_reset && restore_calls == 0);
    factory[7] = 6;
    assert(wd_factory_restore_reply(factory, sizeof factory, response, false, test_restore, &factory_reset) == 9);
    assert(response[7] == 0x86 && response[8] == 2 && !factory_reset && restore_calls == 0);
    return 0;
}
