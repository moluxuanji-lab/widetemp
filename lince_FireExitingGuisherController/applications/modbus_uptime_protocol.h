// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_MODBUS_UPTIME_PROTOCOL_H
#define WIDETEMP_MODBUS_UPTIME_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define MODBUS_TCP_HEADER_SIZE 7
#define MODBUS_TCP_MAX_ADU_SIZE 260
#define MODBUS_UPTIME_RESPONSE_CAPACITY 13
#define MODBUS_CONFIG_RESPONSE_CAPACITY 15

/* Returns zero for an invalid MBAP header. The returned size includes the header. */
size_t modbus_uptime_request_size(const uint8_t header[MODBUS_TCP_HEADER_SIZE]);

/* Returns zero for invalid framing, otherwise a normal or exception response. */
size_t modbus_uptime_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds,
                          uint8_t response[MODBUS_UPTIME_RESPONSE_CAPACITY]);
/* FC03 0x0100..0x0102: schema 1, configured A/B, startup-applied A/B.
 * A/B values are ASCII 0x41/0x42, or zero when unavailable. */
size_t modbus_config_reply(const uint8_t *request, size_t request_size,
                          uint32_t uptime_seconds, uint8_t configured_node, uint8_t active_node,
                          uint8_t response[MODBUS_CONFIG_RESPONSE_CAPACITY]);

#ifdef WIDETEMP_MODBUS_BENCH
/* Snapshots only: no hardware, parameter or persistence operations. */
void modbus_note_configured_node(uint8_t node);
void modbus_note_active_node(uint8_t node);
#endif
#endif
