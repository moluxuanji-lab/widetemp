// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_MODBUS_UPTIME_PROTOCOL_H
#define WIDETEMP_MODBUS_UPTIME_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define MODBUS_TCP_HEADER_SIZE 7
#define MODBUS_TCP_MAX_ADU_SIZE 260
#define MODBUS_UPTIME_RESPONSE_CAPACITY 21
#define MODBUS_CCU_SNAPSHOT_VALID 0x8000u
enum modbus_boot_cause_code {
    MODBUS_BOOT_CAUSE_UNKNOWN = 0,
    MODBUS_BOOT_CAUSE_BROWNOUT = 1,
    MODBUS_BOOT_CAUSE_PIN = 2,
    MODBUS_BOOT_CAUSE_POWER_ON = 3,
    MODBUS_BOOT_CAUSE_SOFTWARE = 4,
    MODBUS_BOOT_CAUSE_IWDG = 5,
    MODBUS_BOOT_CAUSE_WWDG = 6,
    MODBUS_BOOT_CAUSE_LOW_POWER = 7,
    MODBUS_BOOT_CAUSE_BUTTON = 8,
    MODBUS_BOOT_CAUSE_HOST = 9,
    MODBUS_BOOT_CAUSE_CCU = 10
};

/* Input is RCC_CSR bits 31:24 with RMVF masked out. */
uint16_t modbus_boot_cause(uint16_t flags);
uint16_t modbus_boot_cause_from_origin(uint16_t flags, uint16_t origin);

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
