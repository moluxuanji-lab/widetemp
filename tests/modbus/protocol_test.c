// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"

#ifdef NDEBUG
#undef NDEBUG /* Keep the protocol checks active in a Release test build. */
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_read_only_config(void)
{
    uint8_t request[] = {0x12, 0x34, 0, 0, 0, 6, 1, 3, 1, 0, 0, 3};
    uint8_t response[MODBUS_CONFIG_RESPONSE_CAPACITY];
    const uint8_t expected[] = {0x12, 0x34, 0, 0, 0, 9, 1, 3, 6, 0, 1, 0, 'B', 0, 'A'};
    assert(modbus_config_reply(request, sizeof(request), 12, 'B', 'A', response) == sizeof(expected));
    assert(memcmp(response, expected, sizeof(expected)) == 0);
    assert(modbus_config_reply(request, sizeof(request), 12, 'X', 0, response) == sizeof(expected));
    assert(response[12] == 0 && response[14] == 0);
    assert(modbus_uptime_reply(request, sizeof(request), 12, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[7] = 6;
    assert(modbus_config_reply(request, sizeof(request), 12, 'A', 'A', response) == 9);
    assert(response[7] == 0x86 && response[8] == 1);
}

static unsigned writes;
static uint8_t saved;
static uint8_t storage_result;

static uint8_t save_node(uint8_t node)
{
    ++writes;
    if (storage_result == 0)
        saved = node;
    return storage_result;
}

static void test_bench_config_writer(void)
{
    uint8_t r[] = {0x12, 0x34, 0, 0, 0, 6, 1, 6, 1, 3, 0, 'B'};
    uint8_t out[MODBUS_CONFIG_RESPONSE_CAPACITY];
#define CALL() modbus_config_reply_with_writer(r, sizeof(r), 42, saved, 'A', save_node, out)
    assert(CALL() == sizeof(r) && !memcmp(r, out, sizeof(r)));
    assert(writes == 1 && saved == 'B');
    r[11] = 0;
    storage_result = 4;
    assert(CALL() == 9 && out[7] == 0x86 && out[8] == 4);
    assert(writes == 2 && saved == 'B');
    storage_result = 6;
    assert(CALL() == 9 && out[8] == 6);
    assert(writes == 3 && saved == 'B');
    storage_result = 0;
    assert(CALL() == sizeof(r) && saved == 'A');
    r[11] = 'X';
    assert(CALL() == 9 && out[8] == 3 && writes == 4);
    r[11] = 'B';
    r[6] = 0;
    assert(CALL() == 9 && out[8] == 3 && writes == 4);
    r[6] = 1;
    r[9] = 0x42;
    assert(CALL() == 9 && out[8] == 2 && writes == 4);
    r[7] = 3;
    r[9] = 0x00;
    r[11] = 3;
    assert(CALL() == 15 && out[10] == 2 && out[12] == 'A' && out[14] == 'A');
#undef CALL
}

int main(void)
{
    test_read_only_config();
    test_bench_config_writer();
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
