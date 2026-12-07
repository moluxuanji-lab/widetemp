// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_MODBUS_DETECTOR_TELEMETRY_H
#define WIDETEMP_MODBUS_DETECTOR_TELEMETRY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MODBUS_DETECTOR_ADDRESS = 0x0080,
    MODBUS_DETECTOR_VERSION = 1,
    MODBUS_DETECTOR_MAX = 8,
    MODBUS_DETECTOR_HEADER = 2,
    MODBUS_DETECTOR_STRIDE = 5,
    MODBUS_DETECTOR_REGISTERS = MODBUS_DETECTOR_HEADER + MODBUS_DETECTOR_MAX * MODBUS_DETECTOR_STRIDE,
    MODBUS_DETECTOR_REPLY_CAPACITY = 9 + 2 * MODBUS_DETECTOR_REGISTERS,
    MODBUS_DETECTOR_ONLINE = 0x01,
    MODBUS_DETECTOR_MASKED = 0x02,
    MODBUS_DETECTOR_CURRENT = 0x04
};

typedef struct {
    int16_t temperature_c;
    uint16_t smoke_mg_m3;
    uint16_t co_ppm;
    uint16_t fault_bits;
} ModbusDetectorReading;

typedef struct {
    uint16_t flags;
    ModbusDetectorReading reading;
} ModbusDetectorSlot;

typedef struct {
    uint16_t count;
    ModbusDetectorSlot detectors[MODBUS_DETECTOR_MAX];
} ModbusDetectorSnapshot;

/* Separate from control state. A zero-initialized record has never received a reply. */
typedef struct {
    ModbusDetectorReading reading;
    uint32_t port_tick[2];
    uint32_t sample_tick;
    uint8_t live_ports;
    uint8_t has_sample;
    uint8_t masked;
} ModbusDetectorState;

/* Record an observed data reply from port index 0 or 1. NULL means fields were incomplete. */
void modbus_detector_note_reply(ModbusDetectorState *state, unsigned port, uint32_t now,
                                const ModbusDetectorReading *reading);
/* Drop the sample but do not imply that the detector disconnected. */
void modbus_detector_invalidate(ModbusDetectorState *state);
/* A mask transition clears the old observation and requires a new reply. */
void modbus_detector_set_masked(ModbusDetectorState *state, int masked);
void modbus_detector_expire(ModbusDetectorState *state, uint32_t now, uint32_t max_age);
void modbus_detector_snapshot(const ModbusDetectorState *states, unsigned count,
                               uint32_t now, uint32_t max_age, ModbusDetectorSnapshot *snapshot);

#ifdef WIDETEMP_MODBUS_BENCH
/* Copies the detector AO's bench-only observations under a short interrupt lock. */
void Detector_getModbusSnapshot(ModbusDetectorSnapshot *snapshot);
#endif

#ifdef __cplusplus
}
#endif

#endif
