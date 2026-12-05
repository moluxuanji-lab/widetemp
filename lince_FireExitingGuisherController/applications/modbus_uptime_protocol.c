// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"

enum {
    READ_HOLDING_REGISTERS = 0x03,
    WRITE_SINGLE_REGISTER = 0x06,
    CONFIG_NODE_COMMAND = 0x0103,
    UPTIME_ADDRESS = 0x0042,
    UPTIME_REGISTERS = 2,
    ILLEGAL_FUNCTION = 1,
    ILLEGAL_DATA_ADDRESS = 2,
    ILLEGAL_DATA_VALUE = 3
};

static uint16_t read_u16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

size_t modbus_uptime_request_size(const uint8_t header[MODBUS_TCP_HEADER_SIZE])
{
    uint16_t length = read_u16(header + 4);
    if (read_u16(header + 2) != 0 || length < 2 || length > MODBUS_TCP_MAX_ADU_SIZE - 6)
        return 0;
    return 6 + length;
}

static size_t reply(const uint8_t *request, size_t request_size, uint32_t uptime_seconds,
                    uint8_t configured_node, uint8_t active_node, int config_supported,
                    ModbusConfigStoreNode writer, uint8_t *response)
{
    uint8_t function;
    uint8_t exception = 0;
    int config_request = 0;

    if (request_size < MODBUS_TCP_HEADER_SIZE + 1 ||
        request_size != modbus_uptime_request_size(request))
        return 0;

    function = request[7];
    if (function == 0 || function >= 0x80)
        return 0;
    if (function == WRITE_SINGLE_REGISTER && writer != NULL) {
        if (request_size != 12 || request[6] != 1)
            exception = ILLEGAL_DATA_VALUE;
        else if (read_u16(request + 8) != CONFIG_NODE_COMMAND)
            exception = ILLEGAL_DATA_ADDRESS;
        else {
            const uint16_t value = read_u16(request + 10);
            if (value != 'A' && value != 'B' && value != 0)
                exception = ILLEGAL_DATA_VALUE;
            else {
                const uint8_t result = writer(value == 0 ? MODBUS_CONFIG_DEFAULT_NODE : (uint8_t)value);
                if (result == 0) {
                    for (size_t i = 0; i < 12; ++i)
                        response[i] = request[i];
                    return 12;
                }
                exception = result == 6 ? 6 : 4;
            }
        }
    }
    else if (function != READ_HOLDING_REGISTERS)
        exception = ILLEGAL_FUNCTION;
    else if (request_size != 12 || read_u16(request + 10) == 0 ||
             read_u16(request + 10) > 125)
        exception = ILLEGAL_DATA_VALUE;
    else if (config_supported && read_u16(request + 8) == 0x0100 && read_u16(request + 10) == 3)
        config_request = 1;
    else if (read_u16(request + 8) != UPTIME_ADDRESS ||
             read_u16(request + 10) != UPTIME_REGISTERS)
        exception = ILLEGAL_DATA_ADDRESS;

    response[0] = request[0];
    response[1] = request[1];
    response[2] = response[3] = response[4] = 0;
    response[6] = request[6];

    if (exception) {
        response[5] = 3;
        response[7] = function | 0x80;
        response[8] = exception;
        return 9;
    }

    if (config_request) {
        response[5] = 9;
        response[7] = READ_HOLDING_REGISTERS;
        response[8] = 6;
        response[9] = 0;
        response[10] = writer != NULL ? 2 : 1;
        response[11] = 0;
        response[12] = configured_node == 'A' || configured_node == 'B' ? configured_node : 0;
        response[13] = 0;
        response[14] = active_node == 'A' || active_node == 'B' ? active_node : 0;
        return MODBUS_CONFIG_RESPONSE_CAPACITY;
    }

    response[5] = 7;
    response[7] = READ_HOLDING_REGISTERS;
    response[8] = 4;
    response[9] = (uint8_t)(uptime_seconds >> 24);
    response[10] = (uint8_t)(uptime_seconds >> 16);
    response[11] = (uint8_t)(uptime_seconds >> 8);
    response[12] = (uint8_t)uptime_seconds;
    return MODBUS_UPTIME_RESPONSE_CAPACITY;
}

size_t modbus_uptime_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY])
{
    return reply(request, request_size, uptime_seconds, 0, 0, 0, NULL, response);
}

size_t modbus_config_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds, uint8_t configured_node, uint8_t active_node,
                          uint8_t response[MODBUS_CONFIG_RESPONSE_CAPACITY])
{
    return reply(request, request_size, uptime_seconds, configured_node, active_node, 1, NULL, response);
}


size_t modbus_config_reply_with_writer(const uint8_t *request, size_t request_size,
                                      uint32_t uptime_seconds, uint8_t configured_node,
                                      uint8_t active_node, ModbusConfigStoreNode writer,
                                      uint8_t response[MODBUS_CONFIG_RESPONSE_CAPACITY])
{
    return reply(request, request_size, uptime_seconds, configured_node, active_node, 1, writer, response);
}
