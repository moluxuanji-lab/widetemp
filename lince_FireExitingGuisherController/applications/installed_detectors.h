// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_INSTALLED_DETECTORS_H
#define WIDETEMP_INSTALLED_DETECTORS_H

#include <stdint.h>

/* Word 7 used to contain a location (1..3). Never infer a reduced
 * installation from a legacy record. The live setting stores one byte. */
enum { DETECTOR_COUNT_TAG = 0x80, DETECTOR_CAPACITY = 8 };

static inline int detector_count_tagged(uint16_t word)
{
    return word > DETECTOR_COUNT_TAG && word <= DETECTOR_COUNT_TAG + DETECTOR_CAPACITY;
}

static inline unsigned installed_detectors(uint16_t word)
{
    return detector_count_tagged(word) ? word - DETECTOR_COUNT_TAG : DETECTOR_CAPACITY;
}

static inline int detector_excluded(uint16_t word, uint32_t mask, unsigned index)
{
    return index >= installed_detectors(word) || ((mask >> index) & 1U);
}

#endif
