// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_uptime_protocol.h"

enum {
    READ_HOLDING_REGISTERS = 0x03,
    WRITE_SINGLE_REGISTER = 0x06,
    CONFIG_NODE_COMMAND = 0x0103,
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

int modbus_boot_version_at_least(const struct modbus_boot_version *version,
                                 uint16_t major, uint16_t minor, uint16_t patch)
{
    if (version == NULL)
        return 0;
    if (version->major != major)
        return version->major > major;
    if (version->minor != minor)
        return version->minor > minor;
    return version->patch >= patch;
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

static size_t reply(const uint8_t *request, size_t request_size,
                    const modbus_diagnostic_snapshot *snapshot, int uptime_only,
                    uint8_t configured_node, uint8_t active_node, int config_supported,
                    ModbusConfigStoreNode writer,
                    int version_supported, uint16_t application_version, const struct modbus_boot_version *boot,
                    struct modbus_uptime_counters *counters,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY])
{
    uint8_t function;
    uint8_t exception = 0;
    int config_request = 0;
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
    else if (function != READ_HOLDING_REGISTERS) {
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
        } else if (!uptime_only && (address == 0x0040 && (quantity == 2 || quantity == 4))) {
            data_bytes = (uint8_t)(2 * quantity);
        } else if (config_supported && address == 0x0100 && quantity == 3) {
            config_request = 1;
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
        return 15;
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
            (uint16_t)(snapshot->uptime >> 16), (uint16_t)snapshot->uptime};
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
    return reply(request, request_size, snapshot, 0, 0, 0, 0, NULL, 0, 0, NULL, counters, response);
}

size_t modbus_uptime_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds, struct modbus_uptime_counters *counters,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY])
{
    const modbus_diagnostic_snapshot snapshot = { .uptime = uptime_seconds };
    return reply(request, request_size, &snapshot, 1, 0, 0, 0, NULL, 0, 0, NULL, counters, response);
}

size_t modbus_config_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds, uint8_t configured_node, uint8_t active_node,
                          struct modbus_uptime_counters *counters,
                          uint8_t response[MODBUS_CONFIG_RESPONSE_CAPACITY])
{
    const modbus_diagnostic_snapshot snapshot = { .uptime = uptime_seconds };
    return reply(request, request_size, &snapshot, 1, configured_node, active_node, 1, NULL, 0, 0, NULL, counters, response);
}


size_t modbus_config_reply_with_writer(const uint8_t *request, size_t request_size,
                                      uint32_t uptime_seconds, uint8_t configured_node,
                                      uint8_t active_node, ModbusConfigStoreNode writer,
                                      struct modbus_uptime_counters *counters,
                                      uint8_t response[MODBUS_CONFIG_RESPONSE_CAPACITY])
{
    const modbus_diagnostic_snapshot snapshot = { .uptime = uptime_seconds };
    return reply(request, request_size, &snapshot, 1, configured_node, active_node, 1, writer, 0, 0, NULL, counters, response);
}

size_t modbus_versioned_reply(const uint8_t *request, size_t request_size,
                             uint32_t uptime_seconds, uint16_t application_version,
                             const struct modbus_boot_version *boot,
                             struct modbus_uptime_counters *counters,
                             uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY])
{
    const modbus_diagnostic_snapshot snapshot = { .uptime = uptime_seconds };
    return reply(request, request_size, &snapshot, 1, 0, 0, 0, NULL, 1, application_version, boot, counters, response);
}

size_t modbus_status_versioned_reply(const uint8_t *request, size_t request_size,
                                     const modbus_diagnostic_snapshot *snapshot,
                                     uint16_t application_version, const struct modbus_boot_version *boot,
                                     struct modbus_uptime_counters *counters,
                                     uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY])
{
    return reply(request, request_size, snapshot, 0, 0, 0, 0, NULL, 1, application_version, boot, counters, response);
}

size_t modbus_config_versioned_reply(const uint8_t *request, size_t request_size,
                                     const modbus_diagnostic_snapshot *snapshot, uint8_t configured_node, uint8_t active_node,
                                     ModbusConfigStoreNode writer, uint16_t application_version,
                                     const struct modbus_boot_version *boot,
                                     struct modbus_uptime_counters *counters,
                                     uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY])
{
    return reply(request, request_size, snapshot, 0, configured_node, active_node, 1,
                 writer, 1, application_version, boot, counters, response);
}
