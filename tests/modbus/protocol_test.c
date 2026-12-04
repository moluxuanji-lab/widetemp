// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"

#ifdef NDEBUG
#undef NDEBUG /* Keep the protocol checks active in a Release test build. */
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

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
    observation_state_test();
    detector_wire_test();
    puts("Modbus uptime and detector protocol tests passed");
    return 0;
}
