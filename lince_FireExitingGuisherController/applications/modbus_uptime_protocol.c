// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"

enum {
    READ_HOLDING_REGISTERS = 0x03,
    UPTIME_ADDRESS = 0x0042,
    UPTIME_REGISTERS = 2,
    DIAGNOSTICS_ADDRESS = 0x0300,
    DIAGNOSTICS_REGISTERS = 4,
    EXCEPTION_MASK = 0x80,
    EXCEPTION_RESPONSE_SIZE = 9,
    ILLEGAL_FUNCTION = 1,
    ILLEGAL_DATA_ADDRESS = 2,
    ILLEGAL_DATA_VALUE = 3
};

static uint16_t read_u16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

static void write_u32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

size_t modbus_uptime_request_size(const uint8_t header[MODBUS_TCP_HEADER_SIZE])
{
    uint16_t length = read_u16(header + 4);
    if (read_u16(header + 2) != 0 || length < 2 || length > MODBUS_TCP_MAX_ADU_SIZE - 6)
        return 0;
    return 6 + length;
}

static void write_u16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static int contains_detector_range(uint16_t start, uint16_t count)
{
    unsigned end = MODBUS_DETECTOR_ADDRESS + MODBUS_DETECTOR_REGISTERS;
    return count != 0 && start >= MODBUS_DETECTOR_ADDRESS && start < end && count <= end - start;
}

int modbus_detector_request(const uint8_t *request, size_t request_size)
{
    return request != NULL && request_size == 12 &&
           modbus_uptime_request_size(request) == request_size &&
           request[7] == READ_HOLDING_REGISTERS &&
           contains_detector_range(read_u16(request + 8), read_u16(request + 10));
}

static uint16_t detector_word(const ModbusDetectorSnapshot *snapshot, unsigned offset)
{
    const ModbusDetectorSlot *slot;
    unsigned index;
    unsigned word;

    if (offset == 0)
        return MODBUS_DETECTOR_VERSION;
    if (offset == 1)
        return snapshot->count;

    offset -= MODBUS_DETECTOR_HEADER;
    index = offset / MODBUS_DETECTOR_STRIDE;
    word = offset % MODBUS_DETECTOR_STRIDE;
    if (index >= snapshot->count)
        return 0;

    slot = &snapshot->detectors[index];
    if (word == 0)
        return slot->flags;
    if (slot->flags != (MODBUS_DETECTOR_ONLINE | MODBUS_DETECTOR_CURRENT))
        return 0;

    switch (word) {
    case 1: return (uint16_t)slot->reading.temperature_c;
    case 2: return slot->reading.smoke_mg_m3;
    case 3: return slot->reading.co_ppm;
    case 4: return slot->reading.fault_bits;
    default: return 0;
    }
}

size_t modbus_readonly_reply(const uint8_t *request, size_t request_size,
                            uint32_t uptime_seconds, const ModbusDetectorSnapshot *detectors,
                            uint8_t *response, size_t response_capacity)
{
    uint8_t function;
    uint8_t exception = 0;
    int detector_range = 0;
    uint16_t start = 0, count = 0, i;
    size_t response_length;

    if (request == NULL || response == NULL || request_size < MODBUS_TCP_HEADER_SIZE + 1 ||
        request_size != modbus_uptime_request_size(request))
        return 0;

    function = request[7];
    if (function == 0 || function >= 0x80)
        return 0;
    if (function != READ_HOLDING_REGISTERS) {
        exception = ILLEGAL_FUNCTION;
    } else if (request_size != 12) {
        exception = ILLEGAL_DATA_VALUE;
    } else {
        start = read_u16(request + 8);
        count = read_u16(request + 10);
        if (count == 0 || count > 125) {
            exception = ILLEGAL_DATA_VALUE;
        } else if (start != UPTIME_ADDRESS || count != UPTIME_REGISTERS) {
            if (contains_detector_range(start, count) && detectors != NULL &&
                detectors->count > 0 && detectors->count <= MODBUS_DETECTOR_MAX)
                detector_range = 1;
            else
                exception = ILLEGAL_DATA_ADDRESS;
        }
    }

    response_length = exception ? 9 : 9 + 2 * (size_t)count;
    if (response_length > response_capacity)
        return 0;

    response[0] = request[0];
    response[1] = request[1];
    response[2] = response[3] = 0;
    write_u16(response + 4, (uint16_t)(response_length - 6));
    response[6] = request[6];

    if (exception) {
        response[7] = function | 0x80;
        response[8] = exception;
    } else {
        response[7] = READ_HOLDING_REGISTERS;
        response[8] = (uint8_t)(2 * count);
        if (detector_range) {
            unsigned offset = (unsigned)start - MODBUS_DETECTOR_ADDRESS;
            for (i = 0; i < count; ++i)
                write_u16(response + 9 + 2 * i,
                          detector_word(detectors, offset + i));
        } else {
            write_u16(response + 9, (uint16_t)(uptime_seconds >> 16));
            write_u16(response + 11, (uint16_t)uptime_seconds);
        }
    }
    return response_length;
}

size_t modbus_uptime_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds, struct modbus_uptime_counters *counters,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY])
{
    uint8_t function;
    uint8_t exception = 0;
    uint8_t data_bytes = UPTIME_REGISTERS * 2;

    if (request_size < MODBUS_TCP_HEADER_SIZE + 1 ||
        request_size != modbus_uptime_request_size(request))
        return 0;

    function = request[7];
    if (function == 0 || function >= EXCEPTION_MASK)
        return 0;
    ++counters->accepted_requests;
    if (function != READ_HOLDING_REGISTERS) {
        exception = ILLEGAL_FUNCTION;
    } else if (request_size != 12 || read_u16(request + 10) == 0 ||
               read_u16(request + 10) > 125) {
        exception = ILLEGAL_DATA_VALUE;
    } else {
        const uint16_t address = read_u16(request + 8);
        const uint16_t quantity = read_u16(request + 10);
        if (address == DIAGNOSTICS_ADDRESS && quantity == DIAGNOSTICS_REGISTERS)
            data_bytes = DIAGNOSTICS_REGISTERS * 2;
        else if (address != UPTIME_ADDRESS || quantity != UPTIME_REGISTERS)
            exception = ILLEGAL_DATA_ADDRESS;
    }

    response[0] = request[0];
    response[1] = request[1];
    response[2] = response[3] = response[4] = 0;
    response[6] = request[6];

    if (exception) {
        response[5] = 3;
        response[7] = function | EXCEPTION_MASK;
        response[8] = exception;
        return EXCEPTION_RESPONSE_SIZE;
    }

    response[5] = 3 + data_bytes;
    response[7] = READ_HOLDING_REGISTERS;
    response[8] = data_bytes;
    if (data_bytes == DIAGNOSTICS_REGISTERS * 2) {
        const struct modbus_uptime_counters snapshot = *counters;
        write_u32(response + 9, snapshot.accepted_requests);
        write_u32(response + 13, snapshot.exception_responses);
    } else {
        write_u32(response + 9, uptime_seconds);
    }
    return 9 + data_bytes;
}

void modbus_uptime_response_sent(struct modbus_uptime_counters *counters,
                                const uint8_t *response, size_t response_size)
{
    if (response_size == EXCEPTION_RESPONSE_SIZE && (response[7] & EXCEPTION_MASK) != 0)
        ++counters->exception_responses;
}
