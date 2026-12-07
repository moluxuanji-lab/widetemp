// SPDX-License-Identifier: GPL-3.0-or-later
#include "modbus_detector_telemetry.h"

#include <stddef.h>
#include <string.h>

void modbus_detector_note_reply(ModbusDetectorState *state, unsigned port, uint32_t now,
                                const ModbusDetectorReading *reading)
{
    if (port >= 2 || state->masked)
        return;

    state->port_tick[port] = now;
    state->live_ports |= (uint8_t)(1u << port);
    state->has_sample = reading != NULL;
    if (reading != NULL) {
        state->sample_tick = now;
        state->reading = *reading;
    }
}

void modbus_detector_invalidate(ModbusDetectorState *state)
{
    state->has_sample = 0;
}

void modbus_detector_set_masked(ModbusDetectorState *state, int masked)
{
    uint8_t value = masked != 0;
    if (state->masked == value)
        return;

    state->masked = value;
    state->live_ports = 0;
    modbus_detector_invalidate(state);
}

void modbus_detector_expire(ModbusDetectorState *state, uint32_t now, uint32_t max_age)
{
    unsigned port;
    for (port = 0; port < 2; ++port) {
        if ((now - state->port_tick[port]) > max_age)
            state->live_ports &= (uint8_t)~(1u << port);
    }
    if (!state->live_ports || (now - state->sample_tick) > max_age)
        modbus_detector_invalidate(state);
}

void modbus_detector_snapshot(const ModbusDetectorState *states, unsigned count,
                               uint32_t now, uint32_t max_age, ModbusDetectorSnapshot *snapshot)
{
    unsigned index;
    memset(snapshot, 0, sizeof(*snapshot));
    if (count > MODBUS_DETECTOR_MAX)
        return;

    snapshot->count = (uint16_t)count;
    for (index = 0; index < count; ++index) {
        ModbusDetectorState state = states[index];
        ModbusDetectorSlot *slot = &snapshot->detectors[index];

        modbus_detector_expire(&state, now, max_age);
        if (state.masked) {
            slot->flags = MODBUS_DETECTOR_MASKED;
        } else if (state.live_ports) {
            slot->flags = MODBUS_DETECTOR_ONLINE;
            if (state.has_sample) {
                slot->flags |= MODBUS_DETECTOR_CURRENT;
                slot->reading = state.reading;
            }
        }
    }
}
