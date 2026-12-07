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
