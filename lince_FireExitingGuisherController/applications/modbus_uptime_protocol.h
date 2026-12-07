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
#define MODBUS_UPTIME_RESPONSE_CAPACITY 17

/* The bench server owns this state in one worker. It is not reset per socket. */
struct modbus_uptime_counters {
    uint32_t accepted_requests;
    uint32_t exception_responses;
};

/* Returns zero for an invalid MBAP header. The returned size includes the header. */
size_t modbus_uptime_request_size(const uint8_t header[MODBUS_TCP_HEADER_SIZE]);

int modbus_detector_request(const uint8_t *request, size_t request_size);
size_t modbus_readonly_reply(const uint8_t *request, size_t request_size,
                            uint32_t uptime_seconds, const ModbusDetectorSnapshot *detectors,
                            uint8_t *response, size_t response_capacity);

/* A nonzero result counts one accepted request, including a diagnostics read. */
size_t modbus_uptime_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds, struct modbus_uptime_counters *counters,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY]);

/* Call only after the complete returned response was handed to the TCP stack. */
void modbus_uptime_response_sent(struct modbus_uptime_counters *counters,
                                const uint8_t *response, size_t response_size);
#ifdef __cplusplus
}
#endif
#endif
