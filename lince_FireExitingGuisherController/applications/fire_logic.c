// SPDX-License-Identifier: GPL-3.0-or-later
#include "fire_logic.h"
#include "fire_alarm_eval.h"
#include <string.h>

uint8_t fire_logic_combine_alarm(uint8_t bms_level,
                                 const uint8_t *det_levels,
                                 uint8_t det_count)
{
    uint8_t max_level = bms_level;
    if (det_levels != NULL) {
        for (uint8_t i = 0U; i < det_count; i++) {
            if (det_levels[i] > max_level) {
                max_level = det_levels[i];
            }
        }
    }
    return max_level;
}

FireCylPriority fire_logic_cyl_priority(const FireChannelState *ch)
{
    if (ch == NULL || ch->state >= FIRE_CYL_STATE_PRS_FAULT) {
        return FIRE_CYL_PRIORITY_UNAVAILABLE;
    }
    if (ch->state == FIRE_CYL_STATE_ACTION_FAULT) {
        return FIRE_CYL_PRIORITY_ACTION_FAULT;
    }
    return FIRE_CYL_PRIORITY_NORMAL;
}

uint8_t fire_logic_cyl_available(const FireChannelState *ch)
{
    if (ch == NULL) {
        return 0U;
    }
    return (ch->state < FIRE_CYL_STATE_PRS_FAULT) ? 1U : 0U;
}

int8_t fire_logic_select_one_cyl(const FireChannelState *chs, uint8_t count)
{
    int8_t fault_cyl = -1;

    if (chs == NULL || count == 0U) {
        return -1;
    }
    for (uint8_t i = 0U; i < count; i++) {
        if (chs[i].valveCmd) {
            continue;
        }
        FireCylPriority prio = fire_logic_cyl_priority(&chs[i]);
        if (prio == FIRE_CYL_PRIORITY_NORMAL) {
            return (int8_t)i;
        }
        if (prio == FIRE_CYL_PRIORITY_ACTION_FAULT && fault_cyl < 0) {
            fault_cyl = (int8_t)i;
        }
    }
    return fault_cyl;
}

uint8_t fire_logic_select_two_cyl(const FireChannelState *chs,
                                  uint8_t count,
                                  uint8_t *idx0,
                                  uint8_t *idx1)
{
    uint8_t selected_count = 0U;
    uint8_t selected[2] = {0U, 0U};

    if (chs == NULL || count == 0U) {
        return 0U;
    }
    for (uint8_t i = 0U; i < count && selected_count < 2U; i++) {
        if (!chs[i].valveCmd && fire_logic_cyl_priority(&chs[i]) == FIRE_CYL_PRIORITY_NORMAL) {
            selected[selected_count++] = i;
        }
    }

    for (uint8_t i = 0U; i < count && selected_count < 2U; i++) {
        if (!chs[i].valveCmd && fire_logic_cyl_priority(&chs[i]) == FIRE_CYL_PRIORITY_ACTION_FAULT) {
            selected[selected_count++] = i;
        }
    }

    if (selected_count > 0U && idx0 != NULL) {
        *idx0 = selected[0];
    }
    if (selected_count > 1U && idx1 != NULL) {
        *idx1 = selected[1];
    }
    return selected_count;
}

uint8_t fire_logic_count_available_cyl(const FireChannelState *chs, uint8_t count)
{
    uint8_t avail = 0U;
    if (chs == NULL || count == 0U) {
        return 0U;
    }
    for (uint8_t i = 0U; i < count; i++) {
        if (!chs[i].valveCmd && fire_logic_cyl_available(&chs[i])) {
            avail++;
        }
    }
    return avail;
}

uint8_t fire_logic_count_active_cyl(const FireChannelState *chs, uint8_t count)
{
    uint8_t active = 0U;
    if (chs == NULL || count == 0U) {
        return 0U;
    }
    for (uint8_t i = 0U; i < count; i++) {
        if (chs[i].valveCmd) {
            active++;
        }
    }
    return active;
}

FireModeState fire_logic_next_from_idle(uint8_t alarm_level,
                                        const FireChannelState *chs,
                                        uint8_t count,
                                        bool *publish_alarm_only)
{
    if (publish_alarm_only != NULL) {
        *publish_alarm_only = false;
    }

    if (alarm_level == FIRE_ALARM_L2) {
        if (fire_logic_count_active_cyl(chs, count) > 0U ||
            fire_logic_count_available_cyl(chs, count) > 0U) {
            return FIRE_MODE_L2_ACT;
        }
        if (publish_alarm_only != NULL) {
            *publish_alarm_only = true;
        }
        return FIRE_MODE_IDLE;
    }

    if (alarm_level == FIRE_ALARM_L1) {
        if (fire_logic_count_available_cyl(chs, count) > 0U) {
            return FIRE_MODE_L1_ACT;
        }
        if (publish_alarm_only != NULL) {
            *publish_alarm_only = true;
        }
        return FIRE_MODE_IDLE;
    }

    return FIRE_MODE_IDLE;
}

FireModeState fire_logic_upgrade_to_l2(const FireChannelState *chs,
                                       uint8_t count,
                                       bool *publish_l2_only)
{
    if (fire_logic_count_active_cyl(chs, count) > 0U ||
        fire_logic_count_available_cyl(chs, count) > 0U) {
        if (publish_l2_only != NULL) {
            *publish_l2_only = false;
        }
        return FIRE_MODE_L2_ACT;
    }

    if (publish_l2_only != NULL) {
        *publish_l2_only = true;
    }
    return FIRE_MODE_IDLE;
}

FireModeState fire_logic_recheck_decision(FireModeState current_recheck,
                                          uint8_t alarm_level,
                                          const FireChannelState *chs,
                                          uint8_t count)
{
    if (alarm_level < FIRE_ALARM_L1) {
        return FIRE_MODE_IDLE;
    }

    if (current_recheck == FIRE_MODE_L2_RECHECK) {
        if (fire_logic_count_active_cyl(chs, count) > 0U ||
            fire_logic_count_available_cyl(chs, count) > 0U) {
            return FIRE_MODE_L2_ACT;
        }
        return FIRE_MODE_IDLE;
    }

    if (fire_logic_count_available_cyl(chs, count) > 0U) {
        return FIRE_MODE_L1_ACT;
    }
    return FIRE_MODE_IDLE;
}

bool fire_logic_check_cmd_fault_1s(FireChannelState *ch, uint8_t *added_fault)
{
    if (added_fault != NULL) {
        *added_fault = FIRE_FAULT_NONE;
    }
    if (ch == NULL || !ch->valveCmd) {
        return false;
    }

    uint8_t timer = ch->cmdFbTimer;
    if (timer >= FIRE_LOGIC_CMD_FB_TIMEOUT_S) {
        return false;
    }

    ch->cmdFbTimer = ++timer;
    ch->fb10sLowPrsOk |= ch->cylLowPrs;
    ch->fb10sFbOk |= ch->valveFb;

    if (timer != FIRE_LOGIC_CMD_FB_TIMEOUT_S) {
        return false;
    }

    ch->fb10sChecked = 1U;
    uint8_t fb  = ch->fb10sFbOk;
    uint8_t prs = ch->fb10sLowPrsOk;
    uint8_t fault = FIRE_FAULT_NONE;

    if (!fb && !prs) {
        fault = FIRE_FAULT_CMD_NO_ACT;
    } else if (!fb && prs) {
        fault = FIRE_FAULT_ACT_SENSOR;
    } else if (fb && !prs) {
        fault = FIRE_FAULT_PRS_SENSOR;
    }

    ch->fault |= fault;
    if (added_fault != NULL) {
        *added_fault = fault;
    }
    return true;
}

bool fire_logic_check_uncmd_fault_1s(FireChannelState *ch,
                                     uint8_t *old_fault_out,
                                     uint8_t *old_state_out)
{
    if (ch == NULL) {
        return false;
    }

    uint8_t old_fault = ch->fault;
    uint8_t old_state = ch->state;

    if (old_fault_out != NULL) {
        *old_fault_out = old_fault;
    }
    if (old_state_out != NULL) {
        *old_state_out = old_state;
    }

    /* Action feedback check */
    if (ch->valveFb) {
        if (ch->uncmdActTimer < FIRE_LOGIC_UNCMD_ACT_TIMEOUT_S) {
            ch->uncmdActTimer++;
            if (ch->uncmdActTimer >= FIRE_LOGIC_UNCMD_ACT_TIMEOUT_S) {
                ch->fault |= FIRE_FAULT_UNCMD_ACT_FB;
            }
        }
    } else {
        ch->uncmdActTimer = 0U;
        ch->fault &= (uint8_t)~FIRE_FAULT_UNCMD_ACT_FB;
    }

    /* Low pressure signal check */
    if (ch->cylLowPrs) {
        if (ch->uncmdPrsTimer < FIRE_LOGIC_UNCMD_PRS_TIMEOUT_S) {
            ch->uncmdPrsTimer++;
            if (ch->uncmdPrsTimer >= FIRE_LOGIC_UNCMD_PRS_TIMEOUT_S) {
                ch->fault |= FIRE_FAULT_UNCMD_PRS_FB;
            }
        }
    } else {
        ch->uncmdPrsTimer = 0U;
        ch->fault &= (uint8_t)~FIRE_FAULT_UNCMD_PRS_FB;
    }

    if (ch->fault == old_fault) {
        return false;
    }

    /* Empty cylinders stay EMPTY even after fault set/clear to prevent reuse. */
    if (old_state != FIRE_CYL_STATE_EMPTY) {
        if (ch->fault & FIRE_FAULT_UNCMD_PRS_FB) {
            ch->state = FIRE_CYL_STATE_PRS_FAULT;
        } else if (ch->fault & FIRE_FAULT_UNCMD_ACT_FB) {
            ch->state = FIRE_CYL_STATE_ACTION_FAULT;
        } else {
            ch->state = FIRE_CYL_STATE_NORMAL;
        }
    }

    return true;
}

bool fire_logic_l1_10s_needs_backup(const FireChannelState *ch)
{
    if (ch == NULL) {
        return false;
    }
    return (!ch->fb10sLowPrsOk || !ch->fb10sFbOk);
}

FireRecheckType fire_logic_eval_recheck_detail(const FireChannelState *chs,
                                               uint8_t count,
                                               uint8_t *trigger_ch,
                                               FireRecheckReason *reason)
{
    if (trigger_ch != NULL) {
        *trigger_ch = 0U;
    }
    if (reason != NULL) {
        *reason = FIRE_RECHECK_REASON_NONE;
    }
    if (chs == NULL) {
        return FIRE_RECHECK_NORMAL;
    }

    for (uint8_t i = 0U; i < count; i++) {
        if (chs[i].state != FIRE_CYL_STATE_EMPTY) {
            continue;
        }
        if (chs[i].hadFaultBeforeAction) {
            if (trigger_ch != NULL) {
                *trigger_ch = i;
            }
            if (reason != NULL) {
                *reason = FIRE_RECHECK_REASON_FAULT_BEFORE_ACTION;
            }
            return FIRE_RECHECK_IMMEDIATE;
        }
        if (!chs[i].fb10sFbOk) {
            if (trigger_ch != NULL) {
                *trigger_ch = i;
            }
            if (reason != NULL) {
                *reason = FIRE_RECHECK_REASON_FB_ABNORMAL_10S;
            }
            return FIRE_RECHECK_IMMEDIATE;
        }
        if (!chs[i].fb10sLowPrsOk) {
            if (trigger_ch != NULL) {
                *trigger_ch = i;
            }
            if (reason != NULL) {
                *reason = FIRE_RECHECK_REASON_NO_LOW_PRS_10S;
            }
            return FIRE_RECHECK_IMMEDIATE;
        }
    }
    return FIRE_RECHECK_NORMAL;
}

FireRecheckType fire_logic_eval_recheck_type(const FireChannelState *chs,
                                             uint8_t count)
{
    return fire_logic_eval_recheck_detail(chs, count, NULL, NULL);
}

static void reset_action_fields(FireChannelState *ch)
{
    ch->valveCmd = 0U;
    ch->sprayTimer = 0U;
    ch->cmdFbTimer = 0U;
    ch->fb10sChecked = 0U;
    ch->fb10sLowPrsOk = 0U;
    ch->fb10sFbOk = 0U;
    ch->hadFaultBeforeAction = 0U;
}

void fire_logic_soft_reset_channels(FireChannelState *chs, uint8_t count)
{
    if (chs == NULL || count == 0U) {
        return;
    }
    for (uint8_t i = 0U; i < count; i++) {
        reset_action_fields(&chs[i]);
        chs[i].uncmdActTimer = 0U;
        chs[i].uncmdPrsTimer = 0U;
    }
}

void fire_logic_reset_for_new_action(FireChannelState *chs, uint8_t count)
{
    if (chs == NULL || count == 0U) {
        return;
    }
    for (uint8_t i = 0U; i < count; i++) {
        reset_action_fields(&chs[i]);
    }
}

void fire_logic_hard_reset_channels(FireChannelState *chs, uint8_t count)
{
    if (chs == NULL || count == 0U) {
        return;
    }
    memset(chs, 0, (size_t)count * sizeof(chs[0]));
}
