// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"
#include "../libraries/HAL_Drivers/widetemp_reset_origin.h"

enum {
    READ_HOLDING_REGISTERS = 0x03,
    FIRST_ADDRESS = 0x0040,
    LAST_PAIR_ADDRESS = 0x0044,
    REGISTER_COUNT = 6,
    ILLEGAL_FUNCTION = 1,
    ILLEGAL_DATA_ADDRESS = 2,
    ILLEGAL_DATA_VALUE = 3
};

uint16_t modbus_boot_cause(uint16_t flags)
{
    /* Raw sticky flags may include prior resets on a first upgrade or if
     * execution never reached the application. Do not select by priority. */
    switch (flags) {
    case 0x02: return MODBUS_BOOT_CAUSE_BROWNOUT;
    case 0x04: return MODBUS_BOOT_CAUSE_PIN;
    case 0x08: return MODBUS_BOOT_CAUSE_POWER_ON;
    case 0x0a: return MODBUS_BOOT_CAUSE_POWER_ON; /* POR can also assert BOR. */
    case 0x10:
    case 0x14: return MODBUS_BOOT_CAUSE_SOFTWARE;
    case 0x20: return MODBUS_BOOT_CAUSE_IWDG;
    case 0x40: return MODBUS_BOOT_CAUSE_WWDG;
    case 0x80: return MODBUS_BOOT_CAUSE_LOW_POWER;
    default: return MODBUS_BOOT_CAUSE_UNKNOWN;
    }
}

uint16_t modbus_boot_cause_from_origin(uint16_t flags, uint16_t origin)
{
    uint16_t cause = modbus_boot_cause(flags);
    if (cause == MODBUS_BOOT_CAUSE_SOFTWARE) {
        switch (origin) {
        case WIDETEMP_RESET_FROM_BUTTON: return MODBUS_BOOT_CAUSE_BUTTON;
        case WIDETEMP_RESET_FROM_HOST: return MODBUS_BOOT_CAUSE_HOST;
        case WIDETEMP_RESET_FROM_CCU: return MODBUS_BOOT_CAUSE_CCU;
        }
    }
    return cause;
}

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

static size_t reply(const uint8_t *request, size_t request_size,
                    const modbus_diagnostic_snapshot *snapshot, int uptime_only,
                    uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY])
{
    uint8_t function;
    uint8_t exception = 0;
    uint16_t addr = 0;
    uint16_t quantity = 0;

    if (request_size < MODBUS_TCP_HEADER_SIZE + 1 ||
        request_size != modbus_uptime_request_size(request))
        return 0;

    function = request[7];
    if (function == 0 || function >= 0x80)
        return 0;
    if (function != READ_HOLDING_REGISTERS)
        exception = ILLEGAL_FUNCTION;
    else if (request_size != 12 || read_u16(request + 10) == 0 ||
             read_u16(request + 10) > 125)
        exception = ILLEGAL_DATA_VALUE;
    else {
        addr = read_u16(request + 8);
        quantity = read_u16(request + 10);
        if (uptime_only ? (addr != 0x0042 || quantity != 2)
                        : !((addr == FIRST_ADDRESS && quantity == REGISTER_COUNT) ||
                            (addr >= FIRST_ADDRESS && addr <= LAST_PAIR_ADDRESS &&
                             (addr - FIRST_ADDRESS) % 2 == 0 && quantity == 2)))
            exception = ILLEGAL_DATA_ADDRESS;
    }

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

    const uint16_t registers[REGISTER_COUNT] = {
        snapshot->status, snapshot->faults,
        (uint16_t)(snapshot->uptime >> 16), (uint16_t)snapshot->uptime,
        snapshot->boot_cause, snapshot->reset_flags
    };

    response[5] = (uint8_t)(3 + quantity * 2);
    response[7] = READ_HOLDING_REGISTERS;
    response[8] = (uint8_t)(quantity * 2);
    for (unsigned i = 0; i < quantity; ++i) {
        const uint16_t value = registers[addr - FIRST_ADDRESS + i];
        response[9 + i * 2] = (uint8_t)(value >> 8);
        response[10 + i * 2] = (uint8_t)value;
    }
    return (size_t)(9 + quantity * 2);
}

size_t modbus_diagnostic_reply(const uint8_t *request, size_t request_size,
                               const modbus_diagnostic_snapshot *snapshot,
                               uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY])
{
    return reply(request, request_size, snapshot, 0, response);
}

size_t modbus_uptime_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY])
{
    const modbus_diagnostic_snapshot snapshot = { .uptime = uptime_seconds };
    return reply(request, request_size, &snapshot, 1, response);
}
