// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"

#ifdef NDEBUG
#undef NDEBUG /* Keep the protocol checks active in a Release test build. */
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_version_block(void)
{
    uint8_t request[] = {0x12, 0x34, 0, 0, 0, 6, 1, 3, 0, 4, 0, 6};
    uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY];
    const uint8_t expected[] = {0x12, 0x34, 0, 0, 0, 15, 1, 3, 12,
                                0, 1, 0x12, 0x34, 0, 0, 0, 0, 0, 0, 0, 0};

    assert(modbus_versioned_reply(request, sizeof(request), 33, 0x1234, response)
           == sizeof(expected));
    assert(memcmp(response, expected, sizeof(expected)) == 0);
    assert(modbus_uptime_reply(request, sizeof(request), 33, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[11] = 5;
    assert(modbus_versioned_reply(request, sizeof(request), 33, 0x1234, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[7] = 6;
    assert(modbus_versioned_reply(request, sizeof(request), 33, 0x1234, response) == 9);
    assert(response[7] == 0x86 && response[8] == 1);
}

int main(void)
{
    test_version_block();
    uint8_t request[12] = { 0xAB, 0xCD, 0, 0, 0, 6, 1, 3, 0, 0x42, 0, 2 };
    uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY];
    const uint8_t expected[] = { 0xAB, 0xCD, 0, 0, 0, 7, 1, 3, 4, 0x12, 0x34, 0x56, 0x78 };

    assert(modbus_uptime_request_size(request) == sizeof(request));
    assert(modbus_uptime_reply(request, sizeof(request), 0x12345678, response) == sizeof(expected));
    assert(memcmp(expected, response, sizeof(expected)) == 0);
    assert(modbus_uptime_reply(request, sizeof(request) - 1, 0, response) == 0);

    request[3] = 1; /* Not Modbus. */
    assert(modbus_uptime_request_size(request) == 0);
    request[3] = 0;
    request[4] = 2; /* Too large. */
    assert(modbus_uptime_request_size(request) == 0);
    request[4] = 0;
    request[5] = 1; /* No function byte. */
    assert(modbus_uptime_request_size(request) == 0);
    request[5] = 6;

    request[7] = 6; /* Register write is not supported. */
    assert(modbus_uptime_reply(request, sizeof(request), 0, response) == 9);
    assert(response[0] == 0xAB && response[1] == 0xCD &&
           response[5] == 3 && response[6] == 1 && response[7] == 0x86 && response[8] == 1);
    request[7] = 16;
    assert(modbus_uptime_reply(request, sizeof(request), 0, response) == 9);
    assert(response[7] == 0x90 && response[8] == 1);
    request[7] = 3;
    request[9] = 0x44; /* Different address is not exposed. */
    assert(modbus_uptime_reply(request, sizeof(request), 0, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[9] = 0x42;
    request[11] = 1; /* Reading partial uptime is not exposed. */
    assert(modbus_uptime_reply(request, sizeof(request), 0, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[11] = 0;
    assert(modbus_uptime_reply(request, sizeof(request), 0, response) == 9);
    assert(response[7] == 0x83 && response[8] == 3);
    puts("Modbus uptime protocol tests passed");
    return 0;
}
