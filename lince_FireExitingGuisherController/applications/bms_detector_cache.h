// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_BMS_DETECTOR_CACHE_H
#define WIDETEMP_BMS_DETECTOR_CACHE_H

#include <stdint.h>

typedef struct {
    uint8_t isFire          : 1;
    uint8_t hasFltTemp      : 1;
    uint8_t hasFltCo        : 1;
    uint8_t hasFltSmoke     : 1;
    uint8_t hasFltComm      : 1;
    uint8_t masked          : 1;
    uint8_t temperature;
    uint8_t smokeVal;
    uint8_t coVal;
} BMS_DetCache;

static inline void bms_detector_status(BMS_DetCache *slot, uint8_t masked,
                                       uint8_t online, uint8_t alarm, uint8_t fault)
{
    if (masked) {
        /* Only a system reset may release a previously latched fire. */
        *slot = (BMS_DetCache){ .masked = 1, .isFire = slot->isFire };
        return;
    }
    slot->masked = 0;
    if (alarm) slot->isFire = 1;
    slot->hasFltTemp = !!(fault & 0x08U);
    slot->hasFltCo = !!(fault & 0x04U);
    slot->hasFltSmoke = !!(fault & 0x02U);
    slot->hasFltComm = !online;
}

static inline void bms_detector_sample(BMS_DetCache *slot, int temperature,
                                       unsigned co, unsigned smoke)
{
    if (slot->masked) return;
    slot->temperature = (uint8_t)(temperature + 40);
    slot->coVal = (uint8_t)(co / 10);
    slot->smokeVal = (uint8_t)(smoke / 3);
}

#endif
