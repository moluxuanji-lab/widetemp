// SPDX-License-Identifier: GPL-3.0-or-later
#include "fire_alarm_eval.h"
#include <stddef.h>

FireAlarmEvalResult fire_alarm_eval_sample(FireAlarmState *state,
                                           bool enabled,
                                           int16_t temperature,
                                           int16_t temp_warn,
                                           int16_t temp_alarm)
{
    FireAlarmEvalResult res = {0};

    if (state == NULL) {
        return res;
    }

    res.prev_level = state->alarm_level;
    res.new_level  = state->alarm_level;

    if (!enabled) {
        return res;
    }

    /* L2 evaluation */
    if (temperature >= temp_alarm) {
        if (!state->pending_l2 && state->alarm_level < FIRE_ALARM_L2) {
            state->pending_l2 = 1U;
            res.arm_l2 = true;
        }
    } else {
        if (state->pending_l2) {
            state->pending_l2 = 0U;
            res.disarm_l2 = true;
        }
        if (state->alarm_level == FIRE_ALARM_L2) {
            state->alarm_level = FIRE_ALARM_L1;
        }
    }

    /* L1 evaluation */
    if (temperature >= temp_warn) {
        if (!state->pending_l1 && state->alarm_level < FIRE_ALARM_L1) {
            state->pending_l1 = 1U;
            res.arm_l1 = true;
        }
    } else {
        if (state->pending_l1) {
            state->pending_l1 = 0U;
            res.disarm_l1 = true;
        }
        if (state->alarm_level == FIRE_ALARM_L1) {
            state->alarm_level = FIRE_ALARM_NORM;
        }
    }

    res.new_level = state->alarm_level;
    res.level_changed = (res.new_level != res.prev_level);
    return res;
}

bool fire_alarm_confirm_l1(FireAlarmState *state)
{
    if (state == NULL || !state->pending_l1) {
        return false;
    }

    state->pending_l1 = 0U;
    if (state->alarm_level < FIRE_ALARM_L1) {
        state->alarm_level = FIRE_ALARM_L1;
        return true;
    }
    return false;
}

bool fire_alarm_confirm_l2(FireAlarmState *state)
{
    if (state == NULL || !state->pending_l2) {
        return false;
    }

    state->pending_l2 = 0U;
    if (state->alarm_level < FIRE_ALARM_L2) {
        state->alarm_level = FIRE_ALARM_L2;
        return true;
    }
    return false;
}

void fire_alarm_clear_pending(FireAlarmState *state)
{
    if (state == NULL) {
        return;
    }
    state->pending_l1 = 0U;
    state->pending_l2 = 0U;
}

void fire_alarm_reset(FireAlarmState *state)
{
    if (state == NULL) {
        return;
    }
    state->alarm_level = FIRE_ALARM_NORM;
    state->pending_l1  = 0U;
    state->pending_l2  = 0U;
}
