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

static void test_read_only_config(void)
{
    uint8_t request[] = {0x12, 0x34, 0, 0, 0, 6, 1, 3, 1, 0, 0, 3};
    uint8_t response[MODBUS_CONFIG_RESPONSE_CAPACITY];
    struct modbus_uptime_counters counters = {0};
    const uint8_t expected[] = {0x12, 0x34, 0, 0, 0, 9, 1, 3, 6, 0, 1, 0, 'B', 0, 'A'};
    assert(modbus_config_reply(request, sizeof(request), 12, 'B', 'A', &counters, response) == sizeof(expected));
    assert(memcmp(response, expected, sizeof(expected)) == 0);
    assert(modbus_config_reply(request, sizeof(request), 12, 'X', 0, &counters, response) == sizeof(expected));
    assert(response[12] == 0 && response[14] == 0);
    assert(modbus_uptime_reply(request, sizeof(request), 12, &counters, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[7] = 6;
    assert(modbus_config_reply(request, sizeof(request), 12, 'A', 'A', &counters, response) == 9);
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
    struct modbus_uptime_counters counters = {0};
#define CALL() modbus_config_reply_with_writer(r, sizeof(r), 42, saved, 'A', save_node, &counters, out)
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
        0x12345678
    };
    const uint8_t all[] = {
        0xab, 0xcd, 0, 0, 0, 11, 1, 3, 8,
        0x80, 0x02, 0x81, 0x00, 0x12, 0x34, 0x56, 0x78
    };
    request[9] = 0x40;
    request[11] = 4;
    assert(modbus_diagnostic_reply(request, sizeof(request), &diag, &counters, response) == sizeof(all));
    assert(memcmp(all, response, sizeof(all)) == 0);

    request[11] = 2;
    for (unsigned pair = 0; pair < 2; ++pair) {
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
    request[7] = 3;
    request[9] = 0x44;
    assert(modbus_diagnostic_reply(request, sizeof(request), &diag, &counters, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
    request[9] = 0x40;
    request[11] = 6;
    assert(modbus_diagnostic_reply(request, sizeof(request), &diag, &counters, response) == 9);
    assert(response[7] == 0x83 && response[8] == 2);
}

static void check_combined_status_and_versions(void)
{
    uint8_t request[12] = {0xab, 0xcd, 0, 0, 0, 6, 1, 3, 0, 4, 0, 6};
    uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY];
    const struct modbus_boot_version boot = {1, 2, 3};
    const modbus_diagnostic_snapshot board = {0, 0, 42};
    struct modbus_uptime_counters counters = {0};
    assert(modbus_status_versioned_reply(request, sizeof(request), &board, 101, &boot, &counters, response) == 21);
    assert(response[12] == 101 && response[14] == 1 && response[16] == 1 && response[18] == 2 && response[20] == 3);
    request[9] = 0x40;
    request[11] = 4;
    assert(modbus_status_versioned_reply(request, sizeof(request), &board, 101, &boot, &counters, response) == 17);
    assert(response[16] == 42);
    request[8] = 3;
    request[9] = 0;
    request[11] = 4;
    assert(modbus_status_versioned_reply(request, sizeof(request), &board, 101, &boot, &counters, response) == 17);
    assert(response[12] == 3 && response[16] == 0);
}

static void observation_state_test(void)
{
    enum { AGE = 10 };
    ModbusDetectorState state[2] = { 0 };
    const ModbusDetectorReading zero = { 0, 0, 0, 0 };
    const ModbusDetectorReading sample = { -15, 62, 130, 0x0C };
    ModbusDetectorSnapshot snapshot;

    modbus_detector_snapshot(state, 2, 0, AGE, &snapshot);
    assert(snapshot.count == 2 && snapshot.detectors[0].flags == 0);
    modbus_detector_note_reply(&state[0], 2, 0, &zero); /* Unknown port. */
    modbus_detector_snapshot(state, 2, 0, AGE, &snapshot);
    assert(snapshot.detectors[0].flags == 0);

    modbus_detector_note_reply(&state[0], 0, 0, &zero);
    modbus_detector_snapshot(state, 2, AGE, AGE, &snapshot);
    assert(snapshot.detectors[0].flags == (MODBUS_DETECTOR_ONLINE | MODBUS_DETECTOR_CURRENT));
    assert(snapshot.detectors[0].reading.temperature_c == 0 &&
           snapshot.detectors[0].reading.smoke_mg_m3 == 0 &&
           snapshot.detectors[0].reading.co_ppm == 0 &&
           snapshot.detectors[0].reading.fault_bits == 0);
    modbus_detector_note_reply(&state[0], 1, AGE, &zero); /* Same values refresh. */
    modbus_detector_snapshot(state, 2, AGE + 1, AGE, &snapshot);
    assert(snapshot.detectors[0].flags == (MODBUS_DETECTOR_ONLINE | MODBUS_DETECTOR_CURRENT));

    modbus_detector_invalidate(&state[0]); /* Reset: link remains known. */
    modbus_detector_snapshot(state, 2, AGE + 1, AGE, &snapshot);
    assert(snapshot.detectors[0].flags == MODBUS_DETECTOR_ONLINE);

    modbus_detector_note_reply(&state[0], 1, AGE + 2, &sample);
    modbus_detector_snapshot(state, 2, AGE + 2, AGE, &snapshot);
    assert(snapshot.detectors[0].reading.temperature_c == -15 &&
           snapshot.detectors[0].reading.smoke_mg_m3 == 62 &&
           snapshot.detectors[0].reading.co_ppm == 130 &&
           snapshot.detectors[0].reading.fault_bits == 0x0C);
    modbus_detector_note_reply(&state[0], 0, AGE + 3, NULL); /* Short frame. */
    modbus_detector_snapshot(state, 2, AGE + 3, AGE, &snapshot);
    assert(snapshot.detectors[0].flags == MODBUS_DETECTOR_ONLINE);
    assert(snapshot.detectors[0].reading.temperature_c == 0);

    modbus_detector_note_reply(&state[0], 1, AGE + 4, &sample);
    modbus_detector_set_masked(&state[0], 1);
    modbus_detector_note_reply(&state[0], 0, AGE + 5, &sample);
    modbus_detector_snapshot(state, 2, AGE + 5, AGE, &snapshot);
    assert(snapshot.detectors[0].flags == MODBUS_DETECTOR_MASKED);
    modbus_detector_set_masked(&state[0], 0);
    modbus_detector_snapshot(state, 2, AGE + 5, AGE, &snapshot);
    assert(snapshot.detectors[0].flags == 0);

    modbus_detector_note_reply(&state[1], 0, UINT32_MAX - 3, &sample);
    modbus_detector_snapshot(state, 2, 4, AGE, &snapshot);
    assert(snapshot.detectors[1].flags == (MODBUS_DETECTOR_ONLINE | MODBUS_DETECTOR_CURRENT));
    modbus_detector_snapshot(state, 2, 7, AGE, &snapshot);
    assert(snapshot.detectors[1].flags == 0);
    modbus_detector_expire(&state[1], 7, AGE);
    modbus_detector_snapshot(state, 2, UINT32_MAX - 1, AGE, &snapshot);
    assert(snapshot.detectors[1].flags == 0); /* No revival after a full tick wrap. */
}

static uint16_t at_word(const uint8_t *response, unsigned offset)
{
    return (uint16_t)(((uint16_t)response[9 + 2 * offset] << 8) | response[10 + 2 * offset]);
}

static void detector_wire_test(void)
{
    uint8_t request[] = { 0xAB, 0xCD, 0, 0, 0, 6, 1, 3, 0, MODBUS_DETECTOR_ADDRESS, 0,
                          MODBUS_DETECTOR_REGISTERS };
    uint8_t response[MODBUS_DETECTOR_REPLY_CAPACITY + 1];
    ModbusDetectorSnapshot snapshot = { 0 };
    snapshot.count = 8;
    snapshot.detectors[0].flags = MODBUS_DETECTOR_ONLINE | MODBUS_DETECTOR_CURRENT;
    snapshot.detectors[0].reading = (ModbusDetectorReading){ -40, 516, 2047, 0x1f };
    snapshot.detectors[7].flags = MODBUS_DETECTOR_ONLINE | MODBUS_DETECTOR_CURRENT;
    snapshot.detectors[7].reading.fault_bits = 0x08;

    assert(modbus_detector_request(request, sizeof(request)));
    memset(response, 0xa5, sizeof(response));
    assert(modbus_readonly_reply(request, sizeof(request), 0, &snapshot, response,
                                 MODBUS_DETECTOR_REPLY_CAPACITY - 1) == 0);
    for (unsigned i = 0; i < sizeof(response); ++i)
        assert(response[i] == 0xa5);
    assert(modbus_readonly_reply(request, sizeof(request), 0, &snapshot, response,
                                 MODBUS_DETECTOR_REPLY_CAPACITY) == MODBUS_DETECTOR_REPLY_CAPACITY);
    assert(response[0] == 0xAB && response[1] == 0xCD && response[2] == 0 && response[3] == 0 &&
           response[4] == 0 && response[5] == 87 && response[6] == 1 &&
           response[7] == 3 && response[8] == 84 && response[93] == 0xa5);
    assert(at_word(response, 0) == 1 && at_word(response, 1) == 8);
    assert(at_word(response, 2) == 5 && at_word(response, 3) == 0xffd8 &&
           at_word(response, 4) == 516 && at_word(response, 5) == 2047 &&
           at_word(response, 6) == 0x1f);
    assert(at_word(response, 41) == 0x08);

    request[9] = 0xA9;
    request[11] = 1;
    assert(modbus_detector_request(request, sizeof(request)));
    assert(modbus_readonly_reply(request, sizeof(request), 0, &snapshot, response,
                                 sizeof(response)) == 11);
    assert(at_word(response, 0) == 0x08);

    request[11] = 2; /* Includes a reserved address. */
    assert(!modbus_detector_request(request, sizeof(request)));
    assert(modbus_readonly_reply(request, sizeof(request), 0, &snapshot, response,
                                 sizeof(response)) == 9 && response[8] == 2);
    request[9] = 0x7F; /* Starts outside the published range. */
    assert(modbus_readonly_reply(request, sizeof(request), 0, &snapshot, response,
                                 sizeof(response)) == 9 && response[8] == 2);
    request[9] = 0xAA;
    assert(modbus_readonly_reply(request, sizeof(request), 0, &snapshot, response,
                                 sizeof(response)) == 9 && response[8] == 2);
    request[9] = MODBUS_DETECTOR_ADDRESS;
    request[11] = 126;
    assert(modbus_readonly_reply(request, sizeof(request), 0, &snapshot, response,
                                 sizeof(response)) == 9 && response[8] == 3);
    request[11] = 1;
    request[7] = 6;
    assert(!modbus_detector_request(request, sizeof(request)));
    assert(modbus_readonly_reply(request, sizeof(request), 0, &snapshot, response,
                                 sizeof(response)) == 9 && response[7] == 0x86 && response[8] == 1);

    request[7] = 3;
    snapshot.count = 1;
    request[9] = 0xA9;
    assert(modbus_readonly_reply(request, sizeof(request), 0, &snapshot, response,
                                 sizeof(response)) == 11 && at_word(response, 0) == 0);
    assert(modbus_readonly_reply(request, sizeof(request), 0, NULL, response,
                                 sizeof(response)) == 9 && response[8] == 2);
}

static void test_config_and_versions_on_one_responder(void)
{
    uint8_t request[] = {0, 1, 0, 0, 0, 6, 1, 3, 0, 4, 0, 6};
    uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY];
    struct modbus_uptime_counters counters = {0};
    const modbus_diagnostic_snapshot snapshot = { .status = 0x8003, .faults = 0x0200, .uptime = 42 };
    assert(modbus_config_versioned_reply(request, sizeof(request), &snapshot, 'B', 'A', NULL, 101, NULL,
           &counters, response) == 21);
    assert(response[12] == 101 && response[14] == 0 && counters.accepted_requests == 1);
    request[8] = 1;
    request[9] = 0;
    request[11] = 3;
    assert(modbus_config_versioned_reply(request, sizeof(request), &snapshot, 'B', 'A', NULL, 101, NULL,
           &counters, response) == 15);
    assert(response[10] == 1 && response[12] == 'B' && response[14] == 'A');
    request[8] = 0;
    request[9] = 0x40;
    request[11] = 4;
    assert(modbus_config_versioned_reply(request, sizeof(request), &snapshot, 'B', 'A', NULL, 101, NULL,
           &counters, response) == 17);
    assert(at_word(response, 0) == 0x8003 && at_word(response, 1) == 0x0200 && at_word(response, 3) == 42);
    request[7] = 6;
    request[8] = 1;
    request[9] = 3;
    assert(modbus_config_versioned_reply(request, sizeof(request), &snapshot, 'B', 'A', NULL, 101, NULL,
           &counters, response) == 9);
    assert(response[7] == 0x86 && response[8] == 1 && counters.accepted_requests == 4);
}

static void test_boot_version_threshold(void)
{
    const struct modbus_boot_version v100 = {1, 0, 0};
    const struct modbus_boot_version v109 = {1, 0, 9};
    const struct modbus_boot_version v110 = {1, 1, 0};
    const struct modbus_boot_version v200 = {2, 0, 0};
    assert(!modbus_boot_version_at_least(NULL, 1, 1, 0));
    assert(!modbus_boot_version_at_least(&v100, 1, 1, 0));
    assert(!modbus_boot_version_at_least(&v109, 1, 1, 0));
    assert(modbus_boot_version_at_least(&v110, 1, 1, 0));
    assert(modbus_boot_version_at_least(&v200, 1, 1, 0));
    assert(!modbus_boot_version_at_least(&v110, 1, 1, 1));
}

int main(void)
{
    test_installed_bootloader_record();
    test_boot_version_threshold();
    test_version_block();
    test_read_only_config();
    test_bench_config_writer();
    check_uptime_and_exceptions();
    test_config_and_versions_on_one_responder();
    check_diagnostics();
    check_board_status();
    check_combined_status_and_versions();
    observation_state_test();
    detector_wire_test();
    puts("Modbus uptime and diagnostics protocol tests passed");
    return 0;
}
