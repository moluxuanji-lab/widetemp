// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_INSTALLED_DETECTORS_H
#define WIDETEMP_INSTALLED_DETECTORS_H

#include <stdint.h>

enum { DETECTOR_CAPACITY = 8 };

static inline int detector_count_valid(uint16_t count)
{
    return count >= 1U && count <= DETECTOR_CAPACITY;
}

static inline unsigned installed_detectors(uint16_t count)
{
    return detector_count_valid(count) ? count : DETECTOR_CAPACITY;
}

static inline int detector_excluded(uint16_t count, uint32_t mask, unsigned index)
{
    return index >= installed_detectors(count) || ((mask >> index) & 1U);
}

#endif
