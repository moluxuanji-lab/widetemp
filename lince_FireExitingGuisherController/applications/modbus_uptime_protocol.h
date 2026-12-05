// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_MODBUS_UPTIME_PROTOCOL_H
#define WIDETEMP_MODBUS_UPTIME_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define MODBUS_TCP_HEADER_SIZE 7
#define MODBUS_TCP_MAX_ADU_SIZE 260
#define MODBUS_UPTIME_RESPONSE_CAPACITY 13
#define MODBUS_VERSION_RESPONSE_CAPACITY 21

/* Returns zero for an invalid MBAP header. The returned size includes the header. */
size_t modbus_uptime_request_size(const uint8_t header[MODBUS_TCP_HEADER_SIZE]);

/* Returns zero for invalid framing, otherwise a normal or exception response. */
size_t modbus_uptime_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY]);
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
                              uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY]);
#endif
