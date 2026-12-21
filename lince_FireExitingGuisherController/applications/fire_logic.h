// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef FIRE_LOGIC_H
#define FIRE_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FIRE_LOGIC_CH_NUM               2U
#define FIRE_LOGIC_VALVE_SPRAY_TIME_S   30U
#define FIRE_LOGIC_CMD_FB_TIMEOUT_S     10U
#define FIRE_LOGIC_UNCMD_ACT_TIMEOUT_S  1U
#define FIRE_LOGIC_UNCMD_PRS_TIMEOUT_S  3U

/* Fault bitmasks matching events.h FAULT_* definitions. */
#define FIRE_FAULT_NONE                 0x00U
#define FIRE_FAULT_UNCMD_ACT_FB         0x01U
#define FIRE_FAULT_UNCMD_PRS_FB         0x02U
#define FIRE_FAULT_CMD_NO_ACT           0x04U
#define FIRE_FAULT_ACT_SENSOR           0x08U
#define FIRE_FAULT_PRS_SENSOR           0x10U

typedef enum {
    FIRE_CYL_PRIORITY_NORMAL = 0,
    FIRE_CYL_PRIORITY_ACTION_FAULT,
    FIRE_CYL_PRIORITY_UNAVAILABLE
} FireCylPriority;

typedef enum {
    FIRE_CYL_STATE_NORMAL = 0,
    FIRE_CYL_STATE_ACTION_FAULT,
    FIRE_CYL_STATE_PRS_FAULT,
    FIRE_CYL_STATE_EMPTY
} FireCylState;

typedef enum {
    FIRE_RECHECK_NORMAL = 0,
    FIRE_RECHECK_IMMEDIATE
} FireRecheckType;

typedef enum {
    FIRE_RECHECK_REASON_NONE = 0U,
    FIRE_RECHECK_REASON_FAULT_BEFORE_ACTION = 1U,
    FIRE_RECHECK_REASON_FB_ABNORMAL_10S = 2U,
    FIRE_RECHECK_REASON_NO_LOW_PRS_10S = 3U
} FireRecheckReason;

typedef enum {
    FIRE_MODE_IDLE = 0,
    FIRE_MODE_L1_ACT,
    FIRE_MODE_L1_RECHECK,
    FIRE_MODE_L2_ACT,
    FIRE_MODE_L2_RECHECK
} FireModeState;

typedef struct {
    uint8_t sprayTimer;
    uint8_t cmdFbTimer;
    uint8_t uncmdActTimer;
    uint8_t uncmdPrsTimer;

    uint8_t state;
    uint8_t fault;

    uint8_t valveCmd             : 1;
    uint8_t valveFb              : 1;
    uint8_t cylLowPrs            : 1;
    uint8_t fb10sChecked         : 1;
    uint8_t fb10sLowPrsOk        : 1;
    uint8_t fb10sFbOk            : 1;
    uint8_t hadFaultBeforeAction : 1;
    uint8_t reserved             : 1;
} FireChannelState;

uint8_t fire_logic_combine_alarm(uint8_t bms_level,
                                 const uint8_t *det_levels,
                                 uint8_t det_count);

/* Defensive contract: all helpers accept NULL pointers or count == 0 safely,
 * returning UNAVAILABLE / 0 / -1 / NORMAL / false or performing a no-op. */
FireCylPriority fire_logic_cyl_priority(const FireChannelState *ch);
uint8_t fire_logic_cyl_available(const FireChannelState *ch);
int8_t fire_logic_select_one_cyl(const FireChannelState *chs, uint8_t count);
uint8_t fire_logic_select_two_cyl(const FireChannelState *chs,
                                  uint8_t count,
                                  uint8_t *idx0,
                                  uint8_t *idx1);
uint8_t fire_logic_count_available_cyl(const FireChannelState *chs, uint8_t count);
uint8_t fire_logic_count_active_cyl(const FireChannelState *chs, uint8_t count);

FireModeState fire_logic_next_from_idle(uint8_t alarm_level,
                                        const FireChannelState *chs,
                                        uint8_t count,
                                        bool *publish_alarm_only);

FireModeState fire_logic_upgrade_to_l2(const FireChannelState *chs,
                                       uint8_t count,
                                       bool *publish_l2_only);

FireModeState fire_logic_recheck_decision(FireModeState current_recheck,
                                          uint8_t alarm_level,
                                          const FireChannelState *chs,
                                          uint8_t count);

/* Returns true if the 10s commanded check completed on this tick. */
bool fire_logic_check_cmd_fault_1s(FireChannelState *ch, uint8_t *added_fault);

/* Returns true if ch->fault changed on this tick. Preserves FIRE_CYL_STATE_EMPTY. */
bool fire_logic_check_uncmd_fault_1s(FireChannelState *ch,
                                     uint8_t *old_fault_out,
                                     uint8_t *old_state_out);

bool fire_logic_l1_10s_needs_backup(const FireChannelState *ch);

FireRecheckType fire_logic_eval_recheck_detail(const FireChannelState *chs,
                                               uint8_t count,
                                               uint8_t *trigger_ch,
                                               FireRecheckReason *reason);

FireRecheckType fire_logic_eval_recheck_type(const FireChannelState *chs,
                                             uint8_t count);

void fire_logic_soft_reset_channels(FireChannelState *chs, uint8_t count);
void fire_logic_reset_for_new_action(FireChannelState *chs, uint8_t count);
void fire_logic_hard_reset_channels(FireChannelState *chs, uint8_t count);

#ifdef __cplusplus
}
#endif

#endif /* FIRE_LOGIC_H */
