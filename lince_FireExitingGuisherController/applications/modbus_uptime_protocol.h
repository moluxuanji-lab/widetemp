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

/* The bench server owns this state in one worker. It is not reset per socket. */
struct modbus_uptime_counters {
    uint32_t accepted_requests;
    uint32_t exception_responses;
};

/* Returns zero for an invalid MBAP header. The returned size includes the header. */
size_t modbus_uptime_request_size(const uint8_t header[MODBUS_TCP_HEADER_SIZE]);

/* FC03 only; supports each aligned pair or a single read of all six registers. */
size_t modbus_diagnostic_reply(const uint8_t *request, size_t request_size,
                               const modbus_diagnostic_snapshot *snapshot,
                               struct modbus_uptime_counters *counters,
                               uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY]);

/* A nonzero result counts one accepted request, including a diagnostics read. */
size_t modbus_uptime_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds, struct modbus_uptime_counters *counters,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY]);

/* Call only after the complete returned response was handed to the TCP stack. */
void modbus_uptime_response_sent(struct modbus_uptime_counters *counters,
                                const uint8_t *response, size_t response_size);
#define MODBUS_VERSION_RESPONSE_CAPACITY MODBUS_UPTIME_RESPONSE_CAPACITY
/* FC03 0x0004..0x0009: schema, app raw version, boot-valid flags,
 * Bootloader major/minor/patch. Absent metadata clears the validity flag. */
struct modbus_boot_version {
    uint16_t major, minor, patch;
};

/* Decode the installed STM32F407 Bootloader image, not the application. */
int modbus_read_boot_version(const uint8_t *flash, size_t size,
                             struct modbus_boot_version *version);

size_t modbus_versioned_reply(const uint8_t *request, size_t request_size,
                              uint32_t uptime_seconds, uint16_t application_version,
                              const struct modbus_boot_version *boot,
                              struct modbus_uptime_counters *counters,
                              uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY]);

size_t modbus_status_versioned_reply(const uint8_t *request, size_t request_size,
                                     const modbus_diagnostic_snapshot *snapshot,
                                     uint16_t application_version, const struct modbus_boot_version *boot,
                                     struct modbus_uptime_counters *counters,
                                     uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY]);
#endif
