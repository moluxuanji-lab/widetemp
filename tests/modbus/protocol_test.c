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

    assert(modbus_versioned_reply(request, sizeof(request), 33, 0x1234, NULL, response)
           == sizeof(expected));
    assert(memcmp(response, expected, sizeof(expected)) == 0);
    assert(modbus_uptime_reply(request, sizeof(request), 33, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[11] = 5;
    assert(modbus_versioned_reply(request, sizeof(request), 33, 0x1234, NULL, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[7] = 6;
    assert(modbus_versioned_reply(request, sizeof(request), 33, 0x1234, NULL, response) == 9);
    assert(response[7] == 0x86 && response[8] == 1);
}

static void test_installed_bootloader_record(void)
{
    uint8_t flash[640] = {0};
    struct modbus_boot_version version = {99, 99, 99};
    uint8_t request[] = {0x12, 0x34, 0, 0, 0, 6, 1, 3, 0, 4, 0, 6};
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
    assert(modbus_versioned_reply(request, sizeof(request), 33, 0x1234, &version, response)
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

int main(void)
{
    test_installed_bootloader_record();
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
