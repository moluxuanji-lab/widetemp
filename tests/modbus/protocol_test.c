// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"

#ifdef NDEBUG
#undef NDEBUG /* Keep the protocol checks active in a Release test build. */
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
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
    const modbus_diagnostic_snapshot diag = {
        MODBUS_CCU_SNAPSHOT_VALID | 2, MODBUS_CCU_SNAPSHOT_VALID | 0x100,
        0x12345678, MODBUS_BOOT_CAUSE_UNKNOWN, 0x0c
    };
    const uint8_t all[] = {
        0xab, 0xcd, 0, 0, 0, 15, 1, 3, 12,
        0x80, 0x02, 0x81, 0x00, 0x12, 0x34, 0x56, 0x78, 0, 0, 0, 0x0c
    };
    request[9] = 0x40;
    request[11] = 6;
    assert(modbus_diagnostic_reply(request, sizeof(request), &diag, response) == sizeof(all));
    assert(memcmp(all, response, sizeof(all)) == 0);

    request[11] = 2;
    for (unsigned pair = 0; pair < 3; ++pair) {
        request[9] = (uint8_t)(0x40 + pair * 2);
        assert(modbus_diagnostic_reply(request, sizeof(request), &diag, response) == sizeof(expected));
        assert(memcmp(all + 9 + pair * 4, response + 9, 4) == 0);
    }
    request[9] = 0x41; /* No overlapping or unaligned reads. */
    assert(modbus_diagnostic_reply(request, sizeof(request), &diag, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[9] = 0x40;
    request[7] = 6;
    assert(modbus_diagnostic_reply(request, sizeof(request), &diag, response) == 9);
    assert(response[7] == 0x86 && response[8] == 1);
    const uint16_t causes[] = {
        MODBUS_BOOT_CAUSE_BROWNOUT, MODBUS_BOOT_CAUSE_PIN, MODBUS_BOOT_CAUSE_POWER_ON,
        MODBUS_BOOT_CAUSE_SOFTWARE, MODBUS_BOOT_CAUSE_IWDG, MODBUS_BOOT_CAUSE_WWDG,
        MODBUS_BOOT_CAUSE_LOW_POWER
    };
    for (unsigned bit = 1; bit <= 7; ++bit)
        assert(modbus_boot_cause((uint16_t)(1u << bit)) == causes[bit - 1]);
    assert(modbus_boot_cause(0x0a) == MODBUS_BOOT_CAUSE_POWER_ON);
    assert(modbus_boot_cause(0) == MODBUS_BOOT_CAUSE_UNKNOWN);
    assert(modbus_boot_cause(0x0c) == MODBUS_BOOT_CAUSE_UNKNOWN);
    assert(modbus_boot_cause(0x30) == MODBUS_BOOT_CAUSE_UNKNOWN);
    assert(modbus_boot_cause(0x06) == MODBUS_BOOT_CAUSE_UNKNOWN);
    puts("Modbus uptime, diagnostics and reset-cause protocol tests passed");
    return 0;
}
