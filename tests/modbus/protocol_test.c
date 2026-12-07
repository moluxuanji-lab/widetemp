// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"
#include "../../lince_FireExitingGuisherController/libraries/HAL_Drivers/widetemp_reset_origin.h"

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

static void check_board_status(void)
{
    uint8_t request[12] = {0xAB, 0xCD, 0, 0, 0, 6, 1, 3, 0, 0, 0, 0};
    uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY];
    struct modbus_uptime_counters counters = {0};
    const modbus_diagnostic_snapshot diag = {
        MODBUS_CCU_SNAPSHOT_VALID | 2, MODBUS_CCU_SNAPSHOT_VALID | 0x100,
        0x12345678, modbus_boot_cause(0x0e), 0x0e
    };
    const uint8_t all[] = {
        0xab, 0xcd, 0, 0, 0, 15, 1, 3, 12,
        0x80, 0x02, 0x81, 0x00, 0x12, 0x34, 0x56, 0x78, 0, 3, 0, 0x0e
    };
    request[9] = 0x40;
    request[11] = 6;
    assert(modbus_diagnostic_reply(request, sizeof(request), &diag, &counters, response) == sizeof(all));
    assert(memcmp(all, response, sizeof(all)) == 0);

    request[11] = 2;
    for (unsigned pair = 0; pair < 3; ++pair) {
        request[9] = (uint8_t)(0x40 + pair * 2);
        assert(modbus_diagnostic_reply(request, sizeof(request), &diag, &counters, response) == 13);
        assert(memcmp(all + 9 + pair * 4, response + 9, 4) == 0);
    }
    request[9] = 0x41; /* No overlapping or unaligned reads. */
    assert(modbus_diagnostic_reply(request, sizeof(request), &diag, &counters, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[9] = 0x40;
    request[7] = 6;
    assert(modbus_diagnostic_reply(request, sizeof(request), &diag, &counters, response) == 9);
    assert(response[7] == 0x86 && response[8] == 1);
    const uint16_t causes[] = {
        MODBUS_BOOT_CAUSE_BROWNOUT, MODBUS_BOOT_CAUSE_PIN, MODBUS_BOOT_CAUSE_POWER_ON,
        MODBUS_BOOT_CAUSE_SOFTWARE, MODBUS_BOOT_CAUSE_IWDG, MODBUS_BOOT_CAUSE_WWDG,
        MODBUS_BOOT_CAUSE_LOW_POWER
    };
    for (unsigned bit = 1; bit <= 7; ++bit)
        assert(modbus_boot_cause((uint16_t)(1u << bit)) == causes[bit - 1]);
    assert(modbus_boot_cause(0x0e) == MODBUS_BOOT_CAUSE_POWER_ON);
    assert(modbus_boot_cause(0x1e) == MODBUS_BOOT_CAUSE_UNKNOWN);
    assert(modbus_boot_cause(0x2e) == MODBUS_BOOT_CAUSE_UNKNOWN);
    assert(modbus_boot_cause(0x4e) == MODBUS_BOOT_CAUSE_UNKNOWN);
    assert(modbus_boot_cause(0x8e) == MODBUS_BOOT_CAUSE_UNKNOWN);
    assert(modbus_boot_cause_from_origin(0x14, 0) == MODBUS_BOOT_CAUSE_SOFTWARE);
    assert(modbus_boot_cause(0x0a) == MODBUS_BOOT_CAUSE_POWER_ON);
    assert(modbus_boot_cause(0) == MODBUS_BOOT_CAUSE_UNKNOWN);
    assert(modbus_boot_cause(0x0c) == MODBUS_BOOT_CAUSE_UNKNOWN);
    assert(modbus_boot_cause(0x30) == MODBUS_BOOT_CAUSE_UNKNOWN);
    assert(modbus_boot_cause(0x06) == MODBUS_BOOT_CAUSE_UNKNOWN);
    const uint32_t pending = WIDETEMP_RESET_APP_PENDING | WIDETEMP_RESET_FROM_BUTTON;
    const uint32_t handoff = WIDETEMP_RESET_BOOT_HANDOFF | WIDETEMP_RESET_FROM_BUTTON;
    const uint32_t handoff_host = WIDETEMP_RESET_BOOT_HANDOFF | WIDETEMP_RESET_FROM_HOST;
    const uint32_t handoff_ccu = WIDETEMP_RESET_BOOT_HANDOFF | WIDETEMP_RESET_FROM_CCU;
    assert(widetemp_reset_origin(0x10, WIDETEMP_RESET_APP_PENDING, pending, ~pending) ==
           WIDETEMP_RESET_FROM_BUTTON);
    assert(widetemp_reset_origin(0x10, WIDETEMP_RESET_BOOT_HANDOFF, handoff, ~handoff) ==
           WIDETEMP_RESET_FROM_BUTTON);
    /* Simulated interruption, stale stages, missing marker and competing flags. */
    assert(widetemp_reset_origin(0x10, WIDETEMP_RESET_APP_PENDING, handoff, ~handoff) == 0);
    assert(widetemp_reset_origin(0x10, WIDETEMP_RESET_BOOT_HANDOFF, pending, ~pending) == 0);
    assert(widetemp_reset_origin(0x10, WIDETEMP_RESET_BOOT_HANDOFF, handoff, 0) == 0);
    assert(widetemp_reset_origin(0x10, WIDETEMP_RESET_BOOT_HANDOFF, 0, 0) == 0);
    assert(widetemp_reset_origin(0x30, WIDETEMP_RESET_BOOT_HANDOFF, handoff, ~handoff) == 0);
    assert(widetemp_reset_origin(0x04, WIDETEMP_RESET_BOOT_HANDOFF, handoff, ~handoff) == 0);
    assert(widetemp_reset_origin(0x14, WIDETEMP_RESET_BOOT_HANDOFF, handoff_host, ~handoff_host) ==
           WIDETEMP_RESET_FROM_HOST);
    assert(widetemp_reset_origin(0x10, WIDETEMP_RESET_BOOT_HANDOFF, handoff_ccu, ~handoff_ccu) ==
           WIDETEMP_RESET_FROM_CCU);
    assert(modbus_boot_cause_from_origin(0x10, WIDETEMP_RESET_FROM_BUTTON) == MODBUS_BOOT_CAUSE_BUTTON);
    assert(modbus_boot_cause_from_origin(0x10, WIDETEMP_RESET_FROM_HOST) == MODBUS_BOOT_CAUSE_HOST);
    assert(modbus_boot_cause_from_origin(0x10, WIDETEMP_RESET_FROM_CCU) == MODBUS_BOOT_CAUSE_CCU);
    assert(modbus_boot_cause_from_origin(0x10, 0) == MODBUS_BOOT_CAUSE_SOFTWARE);
    assert(modbus_boot_cause_from_origin(0x20, WIDETEMP_RESET_FROM_BUTTON) == MODBUS_BOOT_CAUSE_IWDG);
}

int main(void)
{
    check_uptime_and_exceptions();
    check_diagnostics();
    check_board_status();
    puts("Modbus uptime and diagnostics protocol tests passed");
    return 0;
}
