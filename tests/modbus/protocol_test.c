// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"
#include "../../lince_FireExitingGuisherController/libraries/HAL_Drivers/widetemp_reset_origin.h"

#ifdef NDEBUG
#undef NDEBUG /* Keep the protocol checks active in a Release test build. */
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_version_block(void)
{
    uint8_t request[] = {0x12, 0x34, 0, 0, 0, 6, 1, 3, 0, 4, 0, 6};
    struct modbus_uptime_counters counters = {0};
    uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY];
    const uint8_t expected[] = {0x12, 0x34, 0, 0, 0, 15, 1, 3, 12,
                                0, 1, 0x12, 0x34, 0, 0, 0, 0, 0, 0, 0, 0};

    assert(modbus_versioned_reply(request, sizeof(request), 33, 0x1234, NULL, &counters, response)
           == sizeof(expected));
    assert(memcmp(response, expected, sizeof(expected)) == 0);
    assert(modbus_uptime_reply(request, sizeof(request), 33, &counters, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[11] = 5;
    assert(modbus_versioned_reply(request, sizeof(request), 33, 0x1234, NULL, &counters, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[7] = 6;
    assert(modbus_versioned_reply(request, sizeof(request), 33, 0x1234, NULL, &counters, response) == 9);
    assert(response[7] == 0x86 && response[8] == 1);
}

static void test_installed_bootloader_record(void)
{
    uint8_t flash[640] = {0};
    struct modbus_boot_version version = {99, 99, 99};
    uint8_t request[] = {0x12, 0x34, 0, 0, 0, 6, 1, 3, 0, 4, 0, 6};
    struct modbus_uptime_counters counters = {0};
    uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY] = {0};
    const uint8_t anchor[] = {0x56, 0x42, 0x54, 0x57, 0x37, 0x1c, 0xa0, 0xd4,
                              0x00, 0x02, 0x00, 0x08};
    const char firmware_version[] = "WTBOOT1:v12.34.56 2025.04.28";

    memcpy(flash + 512, firmware_version, sizeof(firmware_version));
    assert(!modbus_read_boot_version(flash, sizeof(flash), &version)); /* stale payload */
    assert(version.major == 99);
    memcpy(flash + 392, anchor, sizeof(anchor));
    assert(!modbus_read_boot_version(flash, 551, &version)); /* truncated payload */
    assert(modbus_read_boot_version(flash, 552, &version)); /* exact bound */
    assert(version.major == 12 && version.minor == 34 && version.patch == 56);
    assert(modbus_versioned_reply(request, sizeof(request), 33, 0x1234, &version, &counters, response)
           == sizeof(response));
    assert(response[13] == 0 && response[14] == 1);
    assert(response[15] == 0 && response[16] == 12);
    assert(response[17] == 0 && response[18] == 34);
    assert(response[19] == 0 && response[20] == 56);

    memcpy(flash + 512, "WTBOOT1:v1.00 2025.04.28", sizeof("WTBOOT1:v1.00 2025.04.28"));
    assert(modbus_read_boot_version(flash, sizeof(flash), &version));
    assert(version.major == 1 && version.minor == 0 && version.patch == 0);
    memcpy(flash + 512, "WTBOOT1:v65536.0", sizeof("WTBOOT1:v65536.0"));
    assert(!modbus_read_boot_version(flash, sizeof(flash), &version));
    memset(flash + 520, '9', 32);
    assert(!modbus_read_boot_version(flash, sizeof(flash), &version));
    flash[401] = 0xf0; /* relocated address beyond the end of the image */
    assert(!modbus_read_boot_version(flash, sizeof(flash), &version));
    flash[403] = 0; /* address below Flash */
    assert(!modbus_read_boot_version(flash, sizeof(flash), &version));
}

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
    const uint32_t handoff = widetemp_boot_handoff_token(0x14, WIDETEMP_RESET_FROM_BUTTON);
    uint16_t origin = 0;
    assert(widetemp_reset_origin(0x10, WIDETEMP_RESET_APP_PENDING, pending, ~pending) ==
           WIDETEMP_RESET_FROM_BUTTON);
    assert(widetemp_reset_origin(0x10, WIDETEMP_RESET_APP_PENDING, handoff, ~handoff) == 0);
    assert(widetemp_reset_origin(0x30, WIDETEMP_RESET_APP_PENDING, pending, ~pending) == 0);
    assert(widetemp_reset_origin(0x04, WIDETEMP_RESET_APP_PENDING, pending, ~pending) == 0);
    assert(widetemp_decode_boot_handoff(0, handoff, ~handoff, 1, &origin) == 0x14);
    assert(modbus_boot_cause_from_origin(0x14, origin) == MODBUS_BOOT_CAUSE_BUTTON);
    assert(widetemp_decode_boot_handoff(0, pending, ~pending, 1, &origin) == 0 && origin == 0);
    assert(widetemp_decode_boot_handoff(0, handoff, 0, 1, &origin) == 0 && origin == 0);
    assert(widetemp_decode_boot_handoff(0, handoff, ~handoff, 0, &origin) == 0 && origin == 0);
    assert(widetemp_decode_boot_handoff(0x04, handoff, ~handoff, 1, &origin) == 0x04 && origin == 0);
    assert(widetemp_decode_boot_handoff(0x14, handoff, ~handoff, 1, &origin) == 0x14 && origin == 0);
    const uint32_t ambiguous = widetemp_boot_handoff_token(0x30, WIDETEMP_RESET_FROM_HOST);
    assert(widetemp_decode_boot_handoff(0, ambiguous, ~ambiguous, 1, &origin) == 0x30 && origin == 0);
    assert(modbus_boot_cause_from_origin(0x30, origin) == MODBUS_BOOT_CAUSE_UNKNOWN);
    const uint32_t por = widetemp_boot_handoff_token(0x0a, 0);
    assert(widetemp_decode_boot_handoff(0, por, ~por, 1, &origin) == 0x0a && origin == 0);
    assert(modbus_boot_cause_from_origin(0x0a, origin) == MODBUS_BOOT_CAUSE_POWER_ON);
    assert(modbus_boot_cause_from_origin(0x10, WIDETEMP_RESET_FROM_HOST) == MODBUS_BOOT_CAUSE_HOST);
    assert(modbus_boot_cause_from_origin(0x10, WIDETEMP_RESET_FROM_CCU) == MODBUS_BOOT_CAUSE_CCU);
    assert(modbus_boot_cause_from_origin(0x10, 0) == MODBUS_BOOT_CAUSE_SOFTWARE);
    assert(modbus_boot_cause_from_origin(0x20, WIDETEMP_RESET_FROM_BUTTON) == MODBUS_BOOT_CAUSE_IWDG);
}

static void check_combined_status_and_versions(void)
{
    uint8_t request[12] = {0xab, 0xcd, 0, 0, 0, 6, 1, 3, 0, 4, 0, 6};
    uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY];
    const struct modbus_boot_version boot = {1, 2, 3};
    const modbus_diagnostic_snapshot board = {0, 0, 42, MODBUS_BOOT_CAUSE_POWER_ON, 0x0e};
    struct modbus_uptime_counters counters = {0};
    assert(modbus_status_versioned_reply(request, sizeof(request), &board, 101, &boot, &counters, response) == 21);
    assert(response[12] == 101 && response[14] == 1 && response[16] == 1 && response[18] == 2 && response[20] == 3);
    request[9] = 0x40;
    assert(modbus_status_versioned_reply(request, sizeof(request), &board, 101, &boot, &counters, response) == 21);
    assert(response[16] == 42 && response[18] == MODBUS_BOOT_CAUSE_POWER_ON && response[20] == 0x0e);
    request[8] = 3;
    request[9] = 0;
    request[11] = 4;
    assert(modbus_status_versioned_reply(request, sizeof(request), &board, 101, &boot, &counters, response) == 17);
    assert(response[12] == 3 && response[16] == 0);
}

int main(void)
{
    test_installed_bootloader_record();
    test_version_block();
    check_uptime_and_exceptions();
    check_diagnostics();
    check_board_status();
    check_combined_status_and_versions();
    puts("Modbus uptime and diagnostics protocol tests passed");
    return 0;
}
