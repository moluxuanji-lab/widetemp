// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_MODBUS_UPTIME_PROTOCOL_H
#define WIDETEMP_MODBUS_UPTIME_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>
#include "modbus_detector_telemetry.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MODBUS_TCP_HEADER_SIZE 7
#define MODBUS_TCP_MAX_ADU_SIZE 260
#define MODBUS_UPTIME_RESPONSE_CAPACITY 13

/* Returns zero for an invalid MBAP header. The returned size includes the header. */
size_t modbus_uptime_request_size(const uint8_t header[MODBUS_TCP_HEADER_SIZE]);

/* True only for an FC03 request fully inside the allocated detector window. */
int modbus_detector_request(const uint8_t *request, size_t request_size);

/* No writes to the output buffer on invalid framing or insufficient capacity. */
size_t modbus_readonly_reply(const uint8_t *request, size_t request_size,
                            uint32_t uptime_seconds, const ModbusDetectorSnapshot *detectors,
                            uint8_t *response, size_t response_capacity);

/* Uptime-only compatibility helper for established callers. */
size_t modbus_uptime_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY]);

#ifdef __cplusplus
}
#endif
#endif
