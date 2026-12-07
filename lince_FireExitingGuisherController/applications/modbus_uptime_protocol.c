// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"
#include "../libraries/HAL_Drivers/widetemp_reset_origin.h"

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

uint16_t modbus_boot_cause(uint16_t flags)
{
    /* Raw sticky flags may include prior resets on a first upgrade or if
     * execution never reached the application. Do not select by priority. */
    switch (flags) {
    case 0x02: return MODBUS_BOOT_CAUSE_BROWNOUT;
    case 0x04: return MODBUS_BOOT_CAUSE_PIN;
    case 0x08: return MODBUS_BOOT_CAUSE_POWER_ON;
    case 0x0a: /* POR can also assert BOR. */
    case 0x0e: return MODBUS_BOOT_CAUSE_POWER_ON; /* RM0090 §7.3.21: power-reset RCC_CSR 0x0E000000. */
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

/* F407 vector table: 16 core vectors plus 82 external IRQs. The anchor
 * lies in the first erase sector, so legacy images cannot inherit it after
 * a normal sector-erasing bootloader reflash. */
#define BOOT_FLASH_BASE UINT32_C(0x08000000)
#define BOOT_FLASH_SIZE UINT32_C(0x00020000)
#define BOOT_ANCHOR (98u * 4u)
#define BOOT_RECORD_SIZE 40u

static uint32_t read_le_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void write_u16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static int version_component(const uint8_t **cursor, const uint8_t *end, uint16_t *value)
{
    const uint8_t *p = *cursor;
    uint32_t decimal = 0;
    if (p == end || *p < '0' || *p > '9')
        return 0;
    do {
        decimal = decimal * 10u + (uint32_t)(*p++ - '0');
        if (decimal > UINT16_MAX)
            return 0;
    } while (p < end && *p >= '0' && *p <= '9');
    *cursor = p;
    *value = (uint16_t)decimal;
    return 1;
}

int modbus_read_boot_version(const uint8_t *flash, size_t size,
                             struct modbus_boot_version *version)
{
    static const char prefix[] = "WTBOOT1:";
    const uint8_t *record, *p, *end;
    struct modbus_boot_version parsed = {0, 0, 0};
    uint32_t address, offset;
    if (!flash || !version || size < BOOT_ANCHOR + 12u || size > BOOT_FLASH_SIZE ||
        read_le_u32(flash + BOOT_ANCHOR) != UINT32_C(0x57544256) ||
        read_le_u32(flash + BOOT_ANCHOR + 4u) != UINT32_C(0xD4A01C37))
        return 0;
    address = read_le_u32(flash + BOOT_ANCHOR + 8u);
    if (address < BOOT_FLASH_BASE + BOOT_ANCHOR + 12u)
        return 0;
    offset = address - BOOT_FLASH_BASE;
    if (offset > size || size - offset < BOOT_RECORD_SIZE)
        return 0;
    record = flash + offset;
    for (size_t i = 0; i < sizeof(prefix) - 1u; ++i)
        if (record[i] != (uint8_t)prefix[i])
            return 0;
    p = record + sizeof(prefix) - 1u;
    end = p;
    while (end < record + BOOT_RECORD_SIZE && *end != 0)
        ++end;
    if (end == record + BOOT_RECORD_SIZE || p == end || (*p != 'v' && *p != 'V'))
        return 0;
    ++p;
    if (!version_component(&p, end, &parsed.major) || p == end || *p++ != '.' ||
        !version_component(&p, end, &parsed.minor))
        return 0;
    if (p < end && *p == '.') {
        ++p;
        if (!version_component(&p, end, &parsed.patch))
            return 0;
    }
    /* The existing product version may append a date after a space. */
    if (p < end && *p != ' ')
        return 0;
    *version = parsed;
    return 1;
}

static size_t reply(const uint8_t *request, size_t request_size,
                    const modbus_diagnostic_snapshot *snapshot, int uptime_only,
                    int version_supported, uint16_t application_version, const struct modbus_boot_version *boot,
                    struct modbus_uptime_counters *counters,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY])
{
    uint8_t function;
    uint8_t exception = 0;
    uint8_t data_bytes = UPTIME_REGISTERS * 2;
    int diagnostics = 0;
    int versions = 0;
    uint16_t address = UPTIME_ADDRESS;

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
        address = read_u16(request + 8);
        const uint16_t quantity = read_u16(request + 10);
        if (version_supported && address == 0x0004 && quantity == 6) {
            versions = 1;
        } else if (address == DIAGNOSTICS_ADDRESS && quantity == DIAGNOSTICS_REGISTERS) {
            diagnostics = 1;
            data_bytes = DIAGNOSTICS_REGISTERS * 2;
        } else if (!uptime_only && ((address == 0x0040 && quantity == 6) ||
                   (address >= 0x0040 && address <= 0x0044 && (address & 1) == 0 && quantity == 2))) {
            data_bytes = (uint8_t)(2 * quantity);
        }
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

    if (versions) {
        response[5] = 15;
        response[7] = READ_HOLDING_REGISTERS;
        response[8] = 12;
        response[9] = 0;
        response[10] = 1; /* schema */
        response[11] = (uint8_t)(application_version >> 8);
        response[12] = (uint8_t)application_version;
        write_u16(response + 13, boot != NULL);
        write_u16(response + 15, boot ? boot->major : 0);
        write_u16(response + 17, boot ? boot->minor : 0);
        write_u16(response + 19, boot ? boot->patch : 0);
        return MODBUS_VERSION_RESPONSE_CAPACITY;
    }
    response[5] = 3 + data_bytes;
    response[7] = READ_HOLDING_REGISTERS;
    response[8] = data_bytes;
    if (diagnostics) {
        const struct modbus_uptime_counters snapshot = *counters;
        write_u32(response + 9, snapshot.accepted_requests);
        write_u32(response + 13, snapshot.exception_responses);
    } else {
        const uint16_t registers[] = {snapshot->status, snapshot->faults,
            (uint16_t)(snapshot->uptime >> 16), (uint16_t)snapshot->uptime,
            snapshot->boot_cause, snapshot->reset_flags};
        for (unsigned i = 0; i < data_bytes / 2u; ++i) {
            const uint16_t value = registers[address - 0x0040 + i];
            response[9 + 2 * i] = (uint8_t)(value >> 8);
            response[10 + 2 * i] = (uint8_t)value;
        }
    }
    return 9 + data_bytes;
}

void modbus_uptime_response_sent(struct modbus_uptime_counters *counters,
                                const uint8_t *response, size_t response_size)
{
    if (response_size == EXCEPTION_RESPONSE_SIZE && (response[7] & EXCEPTION_MASK) != 0)
        ++counters->exception_responses;
}

size_t modbus_diagnostic_reply(const uint8_t *request, size_t request_size,
                               const modbus_diagnostic_snapshot *snapshot,
                               struct modbus_uptime_counters *counters,
                               uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY])
{
    return reply(request, request_size, snapshot, 0, 0, 0, NULL, counters, response);
}

size_t modbus_uptime_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds, struct modbus_uptime_counters *counters,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY])
{
    const modbus_diagnostic_snapshot snapshot = { .uptime = uptime_seconds };
    return reply(request, request_size, &snapshot, 1, 0, 0, NULL, counters, response);
}

size_t modbus_versioned_reply(const uint8_t *request, size_t request_size,
                             uint32_t uptime_seconds, uint16_t application_version,
                             const struct modbus_boot_version *boot,
                             struct modbus_uptime_counters *counters,
                             uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY])
{
    const modbus_diagnostic_snapshot snapshot = { .uptime = uptime_seconds };
    return reply(request, request_size, &snapshot, 1, 1, application_version, boot, counters, response);
}

size_t modbus_status_versioned_reply(const uint8_t *request, size_t request_size,
                                     const modbus_diagnostic_snapshot *snapshot,
                                     uint16_t application_version, const struct modbus_boot_version *boot,
                                     struct modbus_uptime_counters *counters,
                                     uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY])
{
    return reply(request, request_size, snapshot, 0, 1, application_version, boot, counters, response);
}
