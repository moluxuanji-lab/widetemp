// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"

#ifdef NDEBUG
#undef NDEBUG /* Keep the protocol checks active in a Release test build. */
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void check_uptime_and_exceptions(void)
{
    uint8_t request[12] = { 0xAB, 0xCD, 0, 0, 0, 6, 1, 3, 0, 0x42, 0, 2 };
    uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY];
    struct modbus_uptime_counters counters = {0};
    const uint8_t expected[] = { 0xAB, 0xCD, 0, 0, 0, 7, 1, 3, 4, 0x12, 0x34, 0x56, 0x78 };

    assert(modbus_uptime_request_size(request) == sizeof(request));
    assert(modbus_uptime_reply(request, sizeof(request), 0x12345678, &counters, response) == sizeof(expected));
    assert(memcmp(expected, response, sizeof(expected)) == 0);
    assert(modbus_uptime_reply(request, sizeof(request) - 1, 0, &counters, response) == 0);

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
    assert(modbus_uptime_reply(request, sizeof(request), 0, &counters, response) == 9);
    assert(response[0] == 0xAB && response[1] == 0xCD &&
           response[5] == 3 && response[6] == 1 && response[7] == 0x86 && response[8] == 1);
    request[7] = 16;
    assert(modbus_uptime_reply(request, sizeof(request), 0, &counters, response) == 9);
    assert(response[7] == 0x90 && response[8] == 1);
    request[7] = 3;
    request[9] = 0x44; /* Different address is not exposed. */
    assert(modbus_uptime_reply(request, sizeof(request), 0, &counters, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[9] = 0x42;
    request[11] = 1; /* Reading partial uptime is not exposed. */
    assert(modbus_uptime_reply(request, sizeof(request), 0, &counters, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[11] = 0;
    assert(modbus_uptime_reply(request, sizeof(request), 0, &counters, response) == 9);
    assert(response[7] == 0x83 && response[8] == 3);
    assert(counters.accepted_requests == 6);
    /* Constructing exceptions alone does not imply that TCP accepted them. */
    assert(counters.exception_responses == 0);
}

static void check_diagnostics(void)
{
    uint8_t request[] = { 0xFE, 0xDC, 0, 0, 0, 6, 1, 3, 0x03, 0, 0, 4 };
    uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY];
    struct modbus_uptime_counters counters = { 0x12345677u, 0x01020304u };
    const uint8_t expected[] = { 0xFE, 0xDC, 0, 0, 0, 11, 1, 3, 8,
                                 0x12, 0x34, 0x56, 0x78, 1, 2, 3, 4 };

    size_t size = modbus_uptime_reply(request, sizeof(request), 99, &counters, response);
    assert(size == sizeof(expected));
    assert(memcmp(expected, response, sizeof(expected)) == 0);
    modbus_uptime_response_sent(&counters, response, size);
    assert(counters.exception_responses == 0x01020304u);

    /* Neither invalid framing nor an incoming exception is an accepted request. */
    request[3] = 1;
    assert(modbus_uptime_reply(request, sizeof(request), 0, &counters, response) == 0);
    request[3] = 0;
    request[7] = 0x83;
    assert(modbus_uptime_reply(request, sizeof(request), 0, &counters, response) == 0);
    request[7] = 0;
    assert(modbus_uptime_reply(request, sizeof(request), 0, &counters, response) == 0);
    assert(counters.accepted_requests == 0x12345678u);

    request[7] = 6; /* A write targeting the diagnostics block is still illegal. */
    size = modbus_uptime_reply(request, sizeof(request), 0, &counters, response);
    assert(size == 9 && response[7] == 0x86 && response[8] == 1);
    assert(counters.accepted_requests == 0x12345679u);
    assert(counters.exception_responses == 0x01020304u);
    modbus_uptime_response_sent(&counters, response, size);
    assert(counters.exception_responses == 0x01020305u);

    /* Partial or out-of-range diagnostics reads cannot produce an ambiguous snapshot. */
    request[7] = 3;
    request[11] = 2;
    assert(modbus_uptime_reply(request, sizeof(request), 0, &counters, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[9] = 1;
    request[11] = 4;
    assert(modbus_uptime_reply(request, sizeof(request), 0, &counters, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);

    counters.accepted_requests = UINT32_MAX;
    counters.exception_responses = UINT32_MAX;
    size = modbus_uptime_reply(request, sizeof(request), 0, &counters, response);
    assert(size == 9 && counters.accepted_requests == 0);
    modbus_uptime_response_sent(&counters, response, size);
    assert(counters.exception_responses == 0);

    request[9] = 0;
    size = modbus_uptime_reply(request, sizeof(request), 0, &counters, response);
    assert(size == sizeof(expected));
    assert(memcmp(response + 9, (const uint8_t[]){0, 0, 0, 1, 0, 0, 0, 0}, 8) == 0);
}

int main(void)
{
    check_uptime_and_exceptions();
    check_diagnostics();
    puts("Modbus uptime and diagnostics protocol tests passed");
    return 0;
}
