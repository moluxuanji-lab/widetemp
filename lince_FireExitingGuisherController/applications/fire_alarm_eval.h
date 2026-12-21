// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef FIRE_ALARM_EVAL_H
#define FIRE_ALARM_EVAL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    FIRE_ALARM_NORM = 0,
    FIRE_ALARM_L1   = 1,
    FIRE_ALARM_L2   = 2
};

typedef struct {
    uint8_t alarm_level;
    uint8_t pending_l1;
    uint8_t pending_l2;
} FireAlarmState;

typedef struct {
    bool arm_l1;
    bool disarm_l1;
    bool arm_l2;
    bool disarm_l2;
    bool level_changed;
    uint8_t prev_level;
    uint8_t new_level;
} FireAlarmEvalResult;

/* Evaluate one temperature sample in real-time mode (single-sample clear). */
FireAlarmEvalResult fire_alarm_eval_sample(FireAlarmState *state,
                                           bool enabled,
                                           int16_t temperature,
                                           int16_t temp_warn,
                                           int16_t temp_alarm);

/* Confirm pending L1 timer expiry; returns true if alarm_level increased to L1. */
bool fire_alarm_confirm_l1(FireAlarmState *state);

/* Confirm pending L2 timer expiry; returns true if alarm_level increased to L2. */
bool fire_alarm_confirm_l2(FireAlarmState *state);

/* Clear pending L1/L2 flags while keeping confirmed alarm_level. */
void fire_alarm_clear_pending(FireAlarmState *state);

/* Reset confirmed alarm_level and pending flags to normal. */
void fire_alarm_reset(FireAlarmState *state);

#ifdef __cplusplus
}
#endif

#endif /* FIRE_ALARM_EVAL_H */
