// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_MODBUS_UPTIME_PROTOCOL_H
#define WIDETEMP_MODBUS_UPTIME_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define MODBUS_TCP_HEADER_SIZE 7
#define MODBUS_TCP_MAX_ADU_SIZE 260
#define MODBUS_UPTIME_RESPONSE_CAPACITY 21
#define MODBUS_CCU_SNAPSHOT_VALID 0x8000u
#define MODBUS_BOOT_CAUSE_UNKNOWN 0u

typedef struct {
    uint16_t status;
    uint16_t faults;
    uint32_t uptime;
    uint16_t boot_cause;
    uint16_t reset_flags;
} modbus_diagnostic_snapshot;

/* Returns zero for an invalid MBAP header. The returned size includes the header. */
size_t modbus_uptime_request_size(const uint8_t header[MODBUS_TCP_HEADER_SIZE]);

/* FC03 only; supports each aligned pair or a single read of all six registers. */
size_t modbus_diagnostic_reply(const uint8_t *request, size_t request_size,
                               const modbus_diagnostic_snapshot *snapshot,
                               uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY]);

/* Compatibility helper for uptime-only consumers and their tests. */
size_t modbus_uptime_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY]);
#endif
