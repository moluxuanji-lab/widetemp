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
#define MODBUS_UPTIME_RESPONSE_CAPACITY 21
#define MODBUS_CCU_SNAPSHOT_VALID 0x8000u
typedef struct {
    uint16_t status;
    uint16_t faults;
    uint32_t uptime;
} modbus_diagnostic_snapshot;

/* The maintenance server owns this state in one worker. It is not reset per socket. */
struct modbus_uptime_counters {
    uint32_t accepted_requests;
    uint32_t exception_responses;
};
#define MODBUS_CONFIG_RESPONSE_CAPACITY MODBUS_UPTIME_RESPONSE_CAPACITY
#define MODBUS_VERSION_RESPONSE_CAPACITY 21
#define MODBUS_CONFIG_DEFAULT_NODE 'A'

/* Durable writer returns 0 on verified success, 4 on failure, or 6 when busy. */
typedef uint8_t (*ModbusConfigStoreNode)(uint8_t node);

/* Returns zero for an invalid MBAP header. The returned size includes the header. */
size_t modbus_uptime_request_size(const uint8_t header[MODBUS_TCP_HEADER_SIZE]);

/* FC03 only; supports each aligned pair or a single read of all four registers. */
size_t modbus_diagnostic_reply(const uint8_t *request, size_t request_size,
                               const modbus_diagnostic_snapshot *snapshot,
                               struct modbus_uptime_counters *counters,
                               uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY]);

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

/* FC03 0x0100..0x0102: schema 1, configured A/B, startup-applied A/B.
 * A/B values are ASCII 0x41/0x42, or zero when unavailable. */
size_t modbus_config_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds, uint8_t configured_node, uint8_t active_node,
                          struct modbus_uptime_counters *counters,
                          uint8_t response[MODBUS_CONFIG_RESPONSE_CAPACITY]);

/* A non-null writer enables schema 2 and FC06 at 0x0103 only.
 * 'A'/'B' writes the business position; zero restores the built-in position. */
size_t modbus_config_reply_with_writer(const uint8_t *request, size_t request_size,
                                      uint32_t uptime_seconds, uint8_t configured_node,
                                      uint8_t active_node, ModbusConfigStoreNode writer,
                                      struct modbus_uptime_counters *counters,
                                      uint8_t response[MODBUS_CONFIG_RESPONSE_CAPACITY]);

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
size_t modbus_config_versioned_reply(const uint8_t *request, size_t request_size,
                                     const modbus_diagnostic_snapshot *snapshot, uint8_t configured_node, uint8_t active_node,
                                     ModbusConfigStoreNode writer, uint16_t application_version,
                                     const struct modbus_boot_version *boot,
                                     struct modbus_uptime_counters *counters,
                                     uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY]);

#ifdef WIDETEMP_MODBUS_BENCH
/* Board-side snapshots and explicitly enabled bench persistence. */
void modbus_note_configured_node(uint8_t node);
void modbus_note_active_node(uint8_t node);
#ifdef WIDETEMP_MODBUS_CONFIG_WRITE_BENCH
uint8_t paras_modbus_config_store_node(uint8_t node);
uint8_t paras_modbus_config_saved_node(void);
#endif
#endif

size_t modbus_status_versioned_reply(const uint8_t *request, size_t request_size,
                                     const modbus_diagnostic_snapshot *snapshot,
                                     uint16_t application_version, const struct modbus_boot_version *boot,
                                     struct modbus_uptime_counters *counters,
                                     uint8_t response[MODBUS_VERSION_RESPONSE_CAPACITY]);

#ifdef __cplusplus
}
#endif
#endif
