// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "fire_alarm_eval.h"
#include "fire_logic.h"
#include "status_logic.h"
#include "bms_codec.h"
#include "bms_detector_cache.h"
#include "installed_detectors.h"

/* Always evaluated even in Release (-DNDEBUG) builds. */
#define CHECK(expr) do {                                                \
    if (!(expr)) {                                                      \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1);                                                        \
    }                                                                   \
} while (0)

static void test_fire_alarm_eval(void)
{
    FireAlarmState s = {0};
    FireAlarmEvalResult r;

    /* Disabled sample (masked or offline) does nothing */
    r = fire_alarm_eval_sample(&s, false, 120, 60, 80);
    CHECK(!r.arm_l1 && !r.arm_l2 && !r.level_changed);
    CHECK(s.alarm_level == FIRE_ALARM_NORM && !s.pending_l1 && !s.pending_l2);

    /* Below L1 threshold */
    r = fire_alarm_eval_sample(&s, true, 59, 60, 80);
    CHECK(!r.arm_l1 && !r.arm_l2 && !r.level_changed);

    /* Reach L1 threshold -> arms L1 timer */
    r = fire_alarm_eval_sample(&s, true, 60, 60, 80);
    CHECK(r.arm_l1 && !r.arm_l2 && !r.disarm_l1 && s.pending_l1);
    CHECK(s.alarm_level == FIRE_ALARM_NORM);

    /* Repeated sample while pending does not re-arm */
    r = fire_alarm_eval_sample(&s, true, 65, 60, 80);
    CHECK(!r.arm_l1 && !r.arm_l2 && s.pending_l1);

    /* Drop below L1 before confirm -> disarms L1 */
    r = fire_alarm_eval_sample(&s, true, 59, 60, 80);
    CHECK(r.disarm_l1 && !s.pending_l1 && s.alarm_level == FIRE_ALARM_NORM);

    /* Arm and confirm L1 */
    r = fire_alarm_eval_sample(&s, true, 62, 60, 80);
    CHECK(r.arm_l1);
    CHECK(fire_alarm_confirm_l1(&s));
    CHECK(s.alarm_level == FIRE_ALARM_L1 && !s.pending_l1);
    CHECK(!fire_alarm_confirm_l1(&s));

    /* Jump to L2 threshold -> arms L2 only (already at L1) */
    r = fire_alarm_eval_sample(&s, true, 80, 60, 80);
    CHECK(!r.arm_l1 && r.arm_l2 && s.pending_l2);
    CHECK(fire_alarm_confirm_l2(&s));
    CHECK(s.alarm_level == FIRE_ALARM_L2 && !s.pending_l2);

    /* Single-sample clear L2 -> L1 */
    r = fire_alarm_eval_sample(&s, true, 75, 60, 80);
    CHECK(r.level_changed && r.prev_level == FIRE_ALARM_L2 && r.new_level == FIRE_ALARM_L1);
    CHECK(s.alarm_level == FIRE_ALARM_L1);

    /* Single-sample clear L1 -> NORM */
    r = fire_alarm_eval_sample(&s, true, 50, 60, 80);
    CHECK(r.level_changed && r.prev_level == FIRE_ALARM_L1 && r.new_level == FIRE_ALARM_NORM);
    CHECK(s.alarm_level == FIRE_ALARM_NORM);

    /* Direct L2 -> NORM drop on a single sample */
    s.alarm_level = FIRE_ALARM_L2;
    r = fire_alarm_eval_sample(&s, true, 40, 60, 80);
    CHECK(r.level_changed && r.prev_level == FIRE_ALARM_L2 && r.new_level == FIRE_ALARM_NORM);
    CHECK(s.alarm_level == FIRE_ALARM_NORM);

    /* Clear pending preserves confirmed level */
    s.alarm_level = FIRE_ALARM_L1;
    s.pending_l2 = 1U;
    fire_alarm_clear_pending(&s);
    CHECK(s.alarm_level == FIRE_ALARM_L1 && !s.pending_l1 && !s.pending_l2);

    /* Reset clears everything */
    s.pending_l1 = 1U;
    s.pending_l2 = 1U;
    fire_alarm_reset(&s);
    CHECK(s.alarm_level == FIRE_ALARM_NORM && !s.pending_l1 && !s.pending_l2);

    /* L2 pending cancel (disarm_l2) and repeated sample while already at L2 */
    s.alarm_level = FIRE_ALARM_L1;
    r = fire_alarm_eval_sample(&s, true, 85, 60, 80);
    CHECK(r.arm_l2 && s.pending_l2);
    r = fire_alarm_eval_sample(&s, true, 70, 60, 80);
    CHECK(r.disarm_l2 && !s.pending_l2 && s.alarm_level == FIRE_ALARM_L1);

    s.alarm_level = FIRE_ALARM_L2;
    r = fire_alarm_eval_sample(&s, true, 90, 60, 80);
    CHECK(!r.arm_l1 && !r.arm_l2 && !s.pending_l2 && !r.level_changed);

    /* Disabled sample preserves existing pending flags */
    s.alarm_level = FIRE_ALARM_NORM;
    s.pending_l1 = 1U;
    r = fire_alarm_eval_sample(&s, false, 20, 60, 80);
    CHECK(!r.disarm_l1 && s.pending_l1 && !r.level_changed);

    /* NULL state safety */
    r = fire_alarm_eval_sample(NULL, true, 100, 60, 80);
    CHECK(!r.arm_l1 && !r.arm_l2 && !r.level_changed);
    CHECK(!fire_alarm_confirm_l1(NULL));
    CHECK(!fire_alarm_confirm_l2(NULL));
    fire_alarm_clear_pending(NULL);
    fire_alarm_reset(NULL);
}

static void test_fire_logic(void)
{
    /* Multi-source alarm combining */
    uint8_t dets[8] = {0, 0, 1, 0, 0, 0, 0, 0};
    CHECK(fire_logic_combine_alarm(0, dets, 8) == FIRE_ALARM_L1);
    CHECK(fire_logic_combine_alarm(2, dets, 8) == FIRE_ALARM_L2);
    dets[7] = 2;
    CHECK(fire_logic_combine_alarm(0, dets, 8) == FIRE_ALARM_L2);

    /* Cylinder priority and selection */
    FireChannelState chs[2];
    fire_logic_hard_reset_channels(chs, 2);
    CHECK(fire_logic_count_available_cyl(chs, 2) == 2);
    CHECK(fire_logic_count_active_cyl(chs, 2) == 0);
    CHECK(fire_logic_select_one_cyl(chs, 2) == 0);

    /* Action fault is 2nd priority; normal preferred over action fault */
    chs[0].state = FIRE_CYL_STATE_ACTION_FAULT;
    chs[1].state = FIRE_CYL_STATE_NORMAL;
    CHECK(fire_logic_select_one_cyl(chs, 2) == 1);
    uint8_t i0 = 99, i1 = 99;
    CHECK(fire_logic_select_two_cyl(chs, 2, &i0, &i1) == 2);
    CHECK(i0 == 1 && i1 == 0);

    /* Pressure fault and empty are unavailable */
    chs[0].state = FIRE_CYL_STATE_PRS_FAULT;
    chs[1].state = FIRE_CYL_STATE_EMPTY;
    CHECK(fire_logic_count_available_cyl(chs, 2) == 0);
    CHECK(fire_logic_select_one_cyl(chs, 2) == -1);
    CHECK(fire_logic_select_two_cyl(chs, 2, &i0, &i1) == 0);

    /* Active (valveCmd=1) NORMAL cylinder must be excluded from selection/availability (#8) */
    fire_logic_hard_reset_channels(chs, 2);
    chs[0].valveCmd = 1U;
    CHECK(fire_logic_count_available_cyl(chs, 2) == 1);
    CHECK(fire_logic_count_active_cyl(chs, 2) == 1);
    CHECK(fire_logic_select_one_cyl(chs, 2) == 1);
    i0 = 99;
    i1 = 99;
    CHECK(fire_logic_select_two_cyl(chs, 2, &i0, &i1) == 1 && i0 == 1);
    chs[1].valveCmd = 1U;
    CHECK(fire_logic_count_available_cyl(chs, 2) == 0);
    CHECK(fire_logic_count_active_cyl(chs, 2) == 2);
    CHECK(fire_logic_select_one_cyl(chs, 2) == -1);
    CHECK(fire_logic_select_two_cyl(chs, 2, &i0, &i1) == 0);

    /* L1 activation positive path (#1) and NORMAL idle control */
    fire_logic_hard_reset_channels(chs, 2);
    bool pub_only = true;
    CHECK(fire_logic_next_from_idle(FIRE_ALARM_NORM, chs, 2, &pub_only) == FIRE_MODE_IDLE && !pub_only);
    CHECK(fire_logic_next_from_idle(FIRE_ALARM_L1, chs, 2, &pub_only) == FIRE_MODE_L1_ACT && !pub_only);
    CHECK(fire_logic_recheck_decision(FIRE_MODE_L1_RECHECK, FIRE_ALARM_L1, chs, 2) == FIRE_MODE_L1_ACT);
    CHECK(fire_logic_recheck_decision(FIRE_MODE_L2_RECHECK, FIRE_ALARM_L1, chs, 2) == FIRE_MODE_L2_ACT);
    CHECK(fire_logic_recheck_decision(FIRE_MODE_L1_RECHECK, FIRE_ALARM_NORM, chs, 2) == FIRE_MODE_IDLE);

    /* Zero available cylinders stay in idle / return to idle without deadlock */
    chs[0].state = FIRE_CYL_STATE_PRS_FAULT;
    chs[1].state = FIRE_CYL_STATE_EMPTY;
    pub_only = false;
    CHECK(fire_logic_next_from_idle(FIRE_ALARM_L1, chs, 2, &pub_only) == FIRE_MODE_IDLE && pub_only);
    CHECK(fire_logic_next_from_idle(FIRE_ALARM_L2, chs, 2, &pub_only) == FIRE_MODE_IDLE && pub_only);
    CHECK(fire_logic_upgrade_to_l2(chs, 2, &pub_only) == FIRE_MODE_IDLE && pub_only);
    CHECK(fire_logic_recheck_decision(FIRE_MODE_L1_RECHECK, FIRE_ALARM_L1, chs, 2) == FIRE_MODE_IDLE);
    CHECK(fire_logic_recheck_decision(FIRE_MODE_L2_RECHECK, FIRE_ALARM_L2, chs, 2) == FIRE_MODE_IDLE);

    /* Active cylinder allows L2 upgrade/recheck even with 0 available */
    chs[0].valveCmd = 1U;
    CHECK(fire_logic_upgrade_to_l2(chs, 2, &pub_only) == FIRE_MODE_L2_ACT && !pub_only);
    CHECK(fire_logic_next_from_idle(FIRE_ALARM_L2, chs, 2, &pub_only) == FIRE_MODE_L2_ACT && !pub_only);
    CHECK(fire_logic_recheck_decision(FIRE_MODE_L2_RECHECK, FIRE_ALARM_L2, chs, 2) == FIRE_MODE_L2_ACT);

    /* Empty cylinder must stay EMPTY across uncommanded fault set and clear */
    fire_logic_hard_reset_channels(chs, 2);
    chs[0].state = FIRE_CYL_STATE_EMPTY;
    uint8_t old_fault = 0, old_state = 0;
    chs[0].valveFb = 1U;
    CHECK(fire_logic_check_uncmd_fault_1s(&chs[0], &old_fault, &old_state));
    CHECK(chs[0].fault == FIRE_FAULT_UNCMD_ACT_FB);
    CHECK(chs[0].state == FIRE_CYL_STATE_EMPTY);
    chs[0].valveFb = 0U;
    CHECK(fire_logic_check_uncmd_fault_1s(&chs[0], &old_fault, &old_state));
    CHECK(chs[0].fault == FIRE_FAULT_NONE);
    CHECK(chs[0].state == FIRE_CYL_STATE_EMPTY);

    /* Non-empty uncommanded action fault transitions to ACTION_FAULT and restores (#9) */
    chs[0].state = FIRE_CYL_STATE_NORMAL;
    chs[0].fault = FIRE_FAULT_NONE;
    chs[0].valveFb = 1U;
    CHECK(fire_logic_check_uncmd_fault_1s(&chs[0], &old_fault, &old_state));
    CHECK(chs[0].fault == FIRE_FAULT_UNCMD_ACT_FB);
    CHECK(chs[0].state == FIRE_CYL_STATE_ACTION_FAULT);
    chs[0].valveFb = 0U;
    CHECK(fire_logic_check_uncmd_fault_1s(&chs[0], &old_fault, &old_state));
    CHECK(chs[0].fault == FIRE_FAULT_NONE);
    CHECK(chs[0].state == FIRE_CYL_STATE_NORMAL);

    /* Non-empty uncommanded pressure fault takes 3 seconds, overrides ACTION_FAULT, and recovers */
    chs[1].valveFb = 1U;
    chs[1].cylLowPrs = 1U;
    CHECK(fire_logic_check_uncmd_fault_1s(&chs[1], &old_fault, &old_state));
    CHECK(chs[1].state == FIRE_CYL_STATE_ACTION_FAULT);
    CHECK(!fire_logic_check_uncmd_fault_1s(&chs[1], &old_fault, &old_state));
    CHECK(fire_logic_check_uncmd_fault_1s(&chs[1], &old_fault, &old_state));
    CHECK(chs[1].fault == (FIRE_FAULT_UNCMD_ACT_FB | FIRE_FAULT_UNCMD_PRS_FB));
    CHECK(chs[1].state == FIRE_CYL_STATE_PRS_FAULT);
    chs[1].cylLowPrs = 0U;
    CHECK(fire_logic_check_uncmd_fault_1s(&chs[1], &old_fault, &old_state));
    CHECK(chs[1].fault == FIRE_FAULT_UNCMD_ACT_FB);
    CHECK(chs[1].state == FIRE_CYL_STATE_ACTION_FAULT);
    chs[1].valveFb = 0U;
    CHECK(fire_logic_check_uncmd_fault_1s(&chs[1], &old_fault, &old_state));
    CHECK(chs[1].fault == FIRE_FAULT_NONE);
    CHECK(chs[1].state == FIRE_CYL_STATE_NORMAL);

    /* 10s commanded fault matrix */
    const struct {
        uint8_t fb;
        uint8_t prs;
        uint8_t expected_fault;
        bool expected_backup;
        FireRecheckType expected_recheck;
    } matrix[4] = {
        {0, 0, FIRE_FAULT_CMD_NO_ACT, true,  FIRE_RECHECK_IMMEDIATE},
        {0, 1, FIRE_FAULT_ACT_SENSOR, true,  FIRE_RECHECK_IMMEDIATE},
        {1, 0, FIRE_FAULT_PRS_SENSOR, true,  FIRE_RECHECK_IMMEDIATE},
        {1, 1, FIRE_FAULT_NONE,       false, FIRE_RECHECK_NORMAL},
    };
    for (size_t i = 0; i < 4; i++) {
        fire_logic_hard_reset_channels(chs, 2);
        chs[0].valveCmd = 1U;
        chs[0].valveFb = matrix[i].fb;
        chs[0].cylLowPrs = matrix[i].prs;
        uint8_t added = 0xFFU;
        for (int t = 0; t < 9; t++) {
            CHECK(!fire_logic_check_cmd_fault_1s(&chs[0], &added));
        }
        CHECK(fire_logic_check_cmd_fault_1s(&chs[0], &added));
        CHECK(added == matrix[i].expected_fault);
        CHECK(chs[0].fault == matrix[i].expected_fault);
        CHECK(fire_logic_l1_10s_needs_backup(&chs[0]) == matrix[i].expected_backup);
        chs[0].state = FIRE_CYL_STATE_EMPTY;
        CHECK(fire_logic_eval_recheck_type(chs, 2) == matrix[i].expected_recheck);
    }

    /* Detailed recheck evaluation: reasons, precedence, channel order, NULL safety */
    {
        uint8_t trig_ch = 0xFFU;
        FireRecheckReason reason = FIRE_RECHECK_REASON_NO_LOW_PRS_10S;

        /* NULL chs pointer safety */
        CHECK(fire_logic_eval_recheck_detail(NULL, 2, &trig_ch, &reason) == FIRE_RECHECK_NORMAL);
        CHECK(trig_ch == 0U && reason == FIRE_RECHECK_REASON_NONE);

        /* No EMPTY channel -> NORMAL even if hadFaultBeforeAction=1 */
        fire_logic_hard_reset_channels(chs, 2);
        chs[0].hadFaultBeforeAction = 1U;
        CHECK(fire_logic_eval_recheck_detail(chs, 2, &trig_ch, &reason) == FIRE_RECHECK_NORMAL);
        CHECK(trig_ch == 0U && reason == FIRE_RECHECK_REASON_NONE);

        /* Clean EMPTY channel -> NORMAL */
        chs[0].hadFaultBeforeAction = 0U;
        chs[0].state = FIRE_CYL_STATE_EMPTY;
        chs[0].fb10sFbOk = 1U;
        chs[0].fb10sLowPrsOk = 1U;
        CHECK(fire_logic_eval_recheck_detail(chs, 2, &trig_ch, &reason) == FIRE_RECHECK_NORMAL);
        CHECK(trig_ch == 0U && reason == FIRE_RECHECK_REASON_NONE);

        /* Non-EMPTY ch[0] with fault ignored while EMPTY ch[1] triggers */
        fire_logic_hard_reset_channels(chs, 2);
        chs[0].hadFaultBeforeAction = 1U;
        chs[1].state = FIRE_CYL_STATE_EMPTY;
        chs[1].fb10sFbOk = 1U;
        chs[1].fb10sLowPrsOk = 0U;
        CHECK(fire_logic_eval_recheck_detail(chs, 2, &trig_ch, &reason) == FIRE_RECHECK_IMMEDIATE);
        CHECK(trig_ch == 1U && reason == FIRE_RECHECK_REASON_NO_LOW_PRS_10S);

        /* Individual reasons & precedence on ch[1] */
        chs[1].fb10sFbOk = 0U;
        chs[1].fb10sLowPrsOk = 1U;
        CHECK(fire_logic_eval_recheck_detail(chs, 2, &trig_ch, &reason) == FIRE_RECHECK_IMMEDIATE);
        CHECK(trig_ch == 1U && reason == FIRE_RECHECK_REASON_FB_ABNORMAL_10S);

        chs[1].fb10sLowPrsOk = 0U;
        CHECK(fire_logic_eval_recheck_detail(chs, 2, &trig_ch, &reason) == FIRE_RECHECK_IMMEDIATE);
        CHECK(trig_ch == 1U && reason == FIRE_RECHECK_REASON_FB_ABNORMAL_10S);

        chs[1].hadFaultBeforeAction = 1U;
        CHECK(fire_logic_eval_recheck_detail(chs, 2, &trig_ch, &reason) == FIRE_RECHECK_IMMEDIATE);
        CHECK(trig_ch == 1U && reason == FIRE_RECHECK_REASON_FAULT_BEFORE_ACTION);

        /* Channel order: ch[0] checked before ch[1] */
        chs[0].state = FIRE_CYL_STATE_EMPTY;
        chs[0].hadFaultBeforeAction = 0U;
        chs[0].fb10sFbOk = 1U;
        chs[0].fb10sLowPrsOk = 0U;
        CHECK(fire_logic_eval_recheck_detail(chs, 2, &trig_ch, &reason) == FIRE_RECHECK_IMMEDIATE);
        CHECK(trig_ch == 0U && reason == FIRE_RECHECK_REASON_NO_LOW_PRS_10S);

        /* NULL output pointers safety */
        CHECK(fire_logic_eval_recheck_detail(chs, 2, NULL, NULL) == FIRE_RECHECK_IMMEDIATE);
    }

    /* Full-field verification for reset_for_new_action vs soft_reset vs hard_reset (#10) */
    fire_logic_hard_reset_channels(chs, 2);
    chs[0].state = FIRE_CYL_STATE_EMPTY;
    chs[0].fault = FIRE_FAULT_CMD_NO_ACT;
    chs[0].valveCmd = 1U;
    chs[0].sprayTimer = 15U;
    chs[0].cmdFbTimer = 7U;
    chs[0].fb10sChecked = 1U;
    chs[0].fb10sLowPrsOk = 1U;
    chs[0].fb10sFbOk = 1U;
    chs[0].hadFaultBeforeAction = 1U;
    chs[0].uncmdActTimer = 1U;
    chs[0].uncmdPrsTimer = 2U;

    /* reset_for_new_action clears 7 action fields, preserves uncmd timers + state + fault */
    fire_logic_reset_for_new_action(chs, 2);
    CHECK(chs[0].valveCmd == 0U && chs[0].sprayTimer == 0U && chs[0].cmdFbTimer == 0U);
    CHECK(chs[0].fb10sChecked == 0U && chs[0].fb10sLowPrsOk == 0U && chs[0].fb10sFbOk == 0U);
    CHECK(chs[0].hadFaultBeforeAction == 0U);
    CHECK(chs[0].uncmdActTimer == 1U && chs[0].uncmdPrsTimer == 2U);
    CHECK(chs[0].state == FIRE_CYL_STATE_EMPTY && chs[0].fault == FIRE_FAULT_CMD_NO_ACT);

    /* soft_reset clears 7 action fields AND uncmd timers, preserves state + fault */
    chs[0].valveCmd = 1U;
    chs[0].sprayTimer = 15U;
    chs[0].cmdFbTimer = 7U;
    chs[0].fb10sChecked = 1U;
    chs[0].fb10sLowPrsOk = 1U;
    chs[0].fb10sFbOk = 1U;
    chs[0].hadFaultBeforeAction = 1U;
    fire_logic_soft_reset_channels(chs, 2);
    CHECK(chs[0].valveCmd == 0U && chs[0].sprayTimer == 0U && chs[0].cmdFbTimer == 0U);
    CHECK(chs[0].fb10sChecked == 0U && chs[0].fb10sLowPrsOk == 0U && chs[0].fb10sFbOk == 0U);
    CHECK(chs[0].hadFaultBeforeAction == 0U);
    CHECK(chs[0].uncmdActTimer == 0U && chs[0].uncmdPrsTimer == 0U);
    CHECK(chs[0].state == FIRE_CYL_STATE_EMPTY && chs[0].fault == FIRE_FAULT_CMD_NO_ACT);

    fire_logic_hard_reset_channels(chs, 2);
    CHECK(chs[0].state == FIRE_CYL_STATE_NORMAL && chs[0].fault == FIRE_FAULT_NONE);

    /* Unified NULL / zero-count defensive contract (S9) */
    CHECK(fire_logic_combine_alarm(FIRE_ALARM_L1, NULL, 8U) == FIRE_ALARM_L1);
    CHECK(fire_logic_cyl_priority(NULL) == FIRE_CYL_PRIORITY_UNAVAILABLE);
    CHECK(fire_logic_cyl_available(NULL) == 0U);
    CHECK(fire_logic_select_one_cyl(NULL, 2U) == -1);
    CHECK(fire_logic_select_one_cyl(chs, 0U) == -1);
    CHECK(fire_logic_select_two_cyl(NULL, 2U, &i0, &i1) == 0U);
    CHECK(fire_logic_select_two_cyl(chs, 0U, &i0, &i1) == 0U);
    CHECK(fire_logic_count_available_cyl(NULL, 2U) == 0U);
    CHECK(fire_logic_count_active_cyl(NULL, 2U) == 0U);
    CHECK(!fire_logic_check_cmd_fault_1s(NULL, NULL));
    CHECK(!fire_logic_check_uncmd_fault_1s(NULL, NULL, NULL));
    CHECK(!fire_logic_l1_10s_needs_backup(NULL));
    fire_logic_soft_reset_channels(NULL, 2U);
    fire_logic_reset_for_new_action(NULL, 2U);
    fire_logic_hard_reset_channels(NULL, 2U);
}

static void test_status_logic(void)
{
    StatusEvalInput in;
    memset(&in, 0, sizeof(in));
    in.fire_ch_count = 2U;

    /* Clean system */
    CHECK(status_logic_eval_sys_fault(&in) == 0U);
    uint32_t diag = status_logic_pack_modbus_diag(&in);
    CHECK((uint16_t)(diag >> 16) == STATUS_MODBUS_VALID_BIT);
    CHECK((uint16_t)diag == STATUS_MODBUS_VALID_BIT);

    /* BMS checksum error alone sets both sys_fault and Modbus 0x0041 bit 1 */
    in.bms_checksum_err = 1U;
    CHECK(status_logic_eval_sys_fault(&in) == 1U);
    diag = status_logic_pack_modbus_diag(&in);
    CHECK(((uint16_t)diag & (1U << 1)) != 0U);

    /* Masking BMS suppresses both sys_fault and Modbus 0x0041 bit 1 */
    in.bms_masked = 1U;
    CHECK(status_logic_eval_sys_fault(&in) == 0U);
    diag = status_logic_pack_modbus_diag(&in);
    CHECK(((uint16_t)diag & (1U << 1)) == 0U);

    /* BMS offline unmasked sets both */
    in.bms_checksum_err = 0U;
    in.bms_offline = 1U;
    in.bms_masked = 0U;
    CHECK(status_logic_eval_sys_fault(&in) == 1U);
    diag = status_logic_pack_modbus_diag(&in);
    CHECK(((uint16_t)diag & (1U << 1)) != 0U);
    in.bms_offline = 0U;

    /* Detector fault respects mask bits */
    CHECK(status_logic_detector_is_fault(1U, 0U, 1U, 0xFFU) == 0U);
    CHECK(status_logic_detector_is_fault(0U, 0U, 0U, 0U) == 1U);
    CHECK(status_logic_detector_is_fault(0U, 1U, 1U, 0U) == 1U);
    CHECK(status_logic_detector_is_fault(0U, 1U, 0U, 0x04U) == 1U);
    CHECK(status_logic_detector_is_fault(0U, 1U, 0U, 0U) == 0U);

    in.detector_fault = (1U << 2);
    in.detector_masked_bits = (1U << 2);
    CHECK(status_logic_eval_sys_fault(&in) == 0U);
    in.detector_masked_bits = 0U;
    CHECK(status_logic_eval_sys_fault(&in) == 1U);

    /* Fire faults and alarms map to expected Modbus bits; retired bits 5..8 stay 0 */
    in.detector_fault = 0U;
    in.detector_bus_open_bits = 0x01U;
    in.fire_fault[0] = FIRE_FAULT_UNCMD_PRS_FB | FIRE_FAULT_CMD_NO_ACT;
    in.fire_fault[1] = FIRE_FAULT_UNCMD_ACT_FB;
    in.alarm_l1 = 1U;
    in.alarm_l2 = 1U;
    in.valve_on_bits = 0x02U;
    diag = status_logic_pack_modbus_diag(&in);
    uint16_t status = (uint16_t)(diag >> 16);
    uint16_t faults = (uint16_t)diag;
    CHECK(status == (STATUS_MODBUS_VALID_BIT | 0x0007U));
    CHECK(faults == (STATUS_MODBUS_VALID_BIT | 0x001DU));
    CHECK((faults & 0x01E0U) == 0U);

    /* eval_sys_fault with fire_fault alone (#11), NULL safety, and fire_ch_count clamping (S15) */
    CHECK(status_logic_eval_sys_fault(NULL) == 0U);
    CHECK(status_logic_pack_modbus_diag(NULL) == 0U);
    CHECK(status_logic_has_fire_fault(NULL, 2U) == 0U);

    memset(&in, 0, sizeof(in));
    in.fire_ch_count = 2U;
    in.fire_fault[1] = FIRE_FAULT_ACT_SENSOR;
    CHECK(status_logic_has_fire_fault(in.fire_fault, 2U) == 1U);
    CHECK(status_logic_eval_sys_fault(&in) == 1U);
    in.fire_fault[1] = 0U;
    CHECK(status_logic_eval_sys_fault(&in) == 0U);

    /* Out-of-range fire_ch_count safely clamps to STATUS_LOGIC_FIRE_CH_MAX */
    in.fire_ch_count = 10U;
    CHECK(status_logic_has_fire_fault(in.fire_fault, 10U) == 0U);
    CHECK(status_logic_eval_sys_fault(&in) == 0U);
    CHECK((uint16_t)status_logic_pack_modbus_diag(&in) == STATUS_MODBUS_VALID_BIT);

    /* Isolated single-bit checks for 0x0040 and 0x0041 */
    memset(&in, 0, sizeof(in));
    in.fire_ch_count = 2U;
    in.alarm_l1 = 1U;
    CHECK((uint16_t)(status_logic_pack_modbus_diag(&in) >> 16) == (STATUS_MODBUS_VALID_BIT | (1U << 0)));
    in.alarm_l1 = 0U;
    in.alarm_l2 = 1U;
    CHECK((uint16_t)(status_logic_pack_modbus_diag(&in) >> 16) == (STATUS_MODBUS_VALID_BIT | (1U << 1)));
    in.alarm_l2 = 0U;
    in.valve_on_bits = 1U;
    CHECK((uint16_t)(status_logic_pack_modbus_diag(&in) >> 16) == (STATUS_MODBUS_VALID_BIT | (1U << 2)));
    in.valve_on_bits = 0U;

    /* Masked bus-broken detector keeps 0x0041 bit 0 set while sys_fault stays 0 */
    in.detector_bus_open_bits = 0x01U;
    in.detector_masked_bits = 0x01U;
    in.detector_fault = 0x01U;
    CHECK(status_logic_eval_sys_fault(&in) == 0U);
    CHECK((uint16_t)status_logic_pack_modbus_diag(&in) == (STATUS_MODBUS_VALID_BIT | (1U << 0)));
    in.detector_bus_open_bits = 0U;
    in.detector_masked_bits = 0U;
    in.detector_fault = 0U;

    in.fire_fault[0] = FIRE_FAULT_UNCMD_PRS_FB;
    CHECK((uint16_t)status_logic_pack_modbus_diag(&in) == (STATUS_MODBUS_VALID_BIT | (1U << 2)));
    in.fire_fault[0] = FIRE_FAULT_CMD_NO_ACT;
    CHECK((uint16_t)status_logic_pack_modbus_diag(&in) == (STATUS_MODBUS_VALID_BIT | (1U << 3)));
    in.fire_fault[0] = FIRE_FAULT_UNCMD_ACT_FB;
    CHECK((uint16_t)status_logic_pack_modbus_diag(&in) == (STATUS_MODBUS_VALID_BIT | (1U << 4)));
}

static void test_bms_codec_and_versions(void)
{
    CHECK(SW_BASELINE_VER == 1U);
    CHECK(SW_BASELINE_VER <= 255U);
    CHECK(SW_REVISION == 100U);
    CHECK(SW_REVISION <= UINT16_MAX);

    CHECK(bms_codec_encode_sw_ver(SW_BASELINE_VER) == 1U);
    CHECK(bms_codec_encode_sw_ver(300U) == 255U);

    BmsUploadInput in = {
        .detector_id     = 3U,
        .is_init         = 0U,
        .any_flt_smoke   = 1U,
        .any_flt_co      = 1U,
        .any_flt_temp    = 1U,
        .is_dv_on        = 0U,
        .ext_leak        = 1U,
        .is_valve_on     = 1U,
        .any_det_offline = 1U,
        .fire_level      = 2U,
        .sw_baseline_ver = SW_BASELINE_VER,
        .heartbeat       = 0x5AU,
        .bms_offline     = 0U,
        .temp_val        = 65U,
        .co_val          = 12U,
        .flt_smoke       = 1U,
        .flt_co          = 1U,
        .flt_temp        = 1U,
        .det_offline     = 1U,
        .det_fire        = 1U,
        .det_no_sample   = 1U
    };
    uint8_t frame[8];

    /* Before is_init, fault/leak/offline flags are suppressed */
    bms_codec_pack_upload(&in, frame);
    CHECK(frame[0] == 3U);
    CHECK(frame[1] == (1U << 6)); /* fire=1 only */
    CHECK(frame[2] == ((1U << 2) | (2U << 6))); /* valve=1, fire_level=2 */
    CHECK(frame[3] == 65U);
    CHECK(frame[4] == 12U);
    CHECK(frame[5] == 1U); /* SW_BASELINE_VER -> 0.1 */
    CHECK(frame[6] == 0x5AU);
    CHECK(frame[7] == ((1U << 5) | (1U << 6)));

    /* After is_init, fault/leak/offline flags are exposed */
    in.is_init = 1U;
    in.bms_offline = 1U;
    in.is_dv_on = 1U;
    bms_codec_pack_upload(&in, frame);
    CHECK(frame[1] == ((1U << 1) | (1U << 2) | (1U << 3) | (1U << 4) | (1U << 5) | (1U << 6)));
    CHECK(frame[2] == ((1U << 2) | (1U << 5) | (2U << 6)));
    CHECK(frame[5] == 1U);
    CHECK(frame[7] == 0x7FU);

    /* Checksum verification */
    uint8_t rx[8] = {0x01, 0x02, 0x03, 0x40, 0x00, 0x00, 0x05, 0x00};
    rx[7] = bms_codec_checksum(rx, 7U);
    CHECK(rx[7] == 0x4BU);
    CHECK(bms_codec_verify_frame(rx));
    rx[7] ^= 0x01U;
    CHECK(!bms_codec_verify_frame(rx));

    /* NULL safety & sw_ver bounds */
    CHECK(bms_codec_checksum(NULL, 7U) == 0U);
    CHECK(!bms_codec_verify_frame(NULL));
    CHECK(bms_codec_encode_sw_ver(0U) == 0U);
    CHECK(bms_codec_encode_sw_ver(255U) == 255U);
    CHECK(bms_codec_encode_sw_ver(256U) == 255U);
    memset(frame, 0xAA, sizeof(frame));
    bms_codec_pack_upload(NULL, frame);
    for (size_t i = 0; i < 8; i++) {
        CHECK(frame[i] == 0U);
    }
    bms_codec_pack_upload(&in, NULL);

    /* fire_level clamping (S5): values > 2 clamp to 2 with fire flag set */
    memset(&in, 0, sizeof(in));
    in.fire_level = 3U;
    bms_codec_pack_upload(&in, frame);
    CHECK((frame[1] & (1U << 6)) != 0U && (frame[2] >> 6) == 2U);
    in.fire_level = 4U;
    bms_codec_pack_upload(&in, frame);
    CHECK((frame[1] & (1U << 6)) != 0U && (frame[2] >> 6) == 2U);

    /* Isolated single-bit walk for upload frame bytes 1, 2, and 7 */
    memset(&in, 0, sizeof(in));
    in.is_init = 1U;
    in.any_flt_smoke = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[1] == (1U << 1)); in.any_flt_smoke = 0U;
    in.any_flt_co    = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[1] == (1U << 2)); in.any_flt_co    = 0U;
    in.any_flt_temp  = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[1] == (1U << 3)); in.any_flt_temp  = 0U;
    in.is_dv_on      = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[1] == (1U << 4)); in.is_dv_on      = 0U;
    in.ext_leak      = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[1] == (1U << 5)); in.ext_leak      = 0U;
    in.is_valve_on     = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[2] == (1U << 2)); in.is_valve_on     = 0U;
    in.any_det_offline = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[2] == (1U << 5)); in.any_det_offline = 0U;
    in.bms_offline = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[7] == (1U << 0)); in.bms_offline = 0U;
    in.flt_smoke   = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[7] == (1U << 1)); in.flt_smoke   = 0U;
    in.flt_co      = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[7] == (1U << 2)); in.flt_co      = 0U;
    in.flt_temp    = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[7] == (1U << 3)); in.flt_temp    = 0U;
    in.det_offline = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[7] == (1U << 4)); in.det_offline = 0U;
    in.det_fire    = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[7] == (1U << 5)); in.det_fire    = 0U;
    in.det_no_sample = 1U; bms_codec_pack_upload(&in, frame); CHECK(frame[7] == (1U << 6)); in.det_no_sample = 0U;
}

static void test_bms_installation_change(void)
{
    BMS_DetCache slot = {0};
    bms_detector_status(&slot, 0, 1, 0, 0x0e);
    bms_detector_sample(&slot, 22, 80, 30);
    CHECK(slot.temperature == 62 && slot.hasFltCo && slot.coVal == 8);
    bms_detector_status(&slot, detector_excluded(2, 0, 2), 0, 0, 0x0e);
    bms_detector_sample(&slot, 30, 90, 60);
    CHECK(slot.masked && !slot.temperature && !slot.coVal && !slot.smokeVal);
    CHECK(!slot.hasFltComm && !slot.hasFltTemp && !slot.hasFltCo && !slot.hasFltSmoke);
    bms_detector_status(&slot, detector_excluded(8, 0, 2), 0, 0, 0);
    CHECK(!slot.masked && slot.hasFltComm && !slot.temperature);
    bms_detector_status(&slot, 0, 1, 1, 0);
    bms_detector_sample(&slot, 31, 90, 60);
    CHECK(!slot.hasFltComm && slot.temperature == 71 && slot.coVal == 9 && slot.smokeVal == 20);
    bms_detector_status(&slot, 1, 0, 0, 0);
    CHECK(slot.isFire);
}

static void test_detector_bus_state(void)
{
    /* Regression for the phantom "总线开路": the derive function must never
     * report broken with no port alive, and the AO stores the recomputed
     * value unconditionally so masked/unwired slots cannot keep a stale 1. */
    CHECK(status_logic_bus_broken(0U) == 0U);   /* never seen any port */
    CHECK(status_logic_bus_broken(3U) == 0U);   /* both redundant ports alive */
    CHECK(status_logic_bus_broken(1U) == 1U);   /* only Port1 alive */
    CHECK(status_logic_bus_broken(2U) == 1U);   /* only Port2 alive */
    CHECK(status_logic_bus_broken(0x80U) == 0U);/* stray bits are not a port */
}

int main(void)
{
    test_bms_installation_change();
    test_fire_alarm_eval();
    test_fire_logic();
    test_status_logic();
    test_bms_codec_and_versions();
    test_detector_bus_state();
    printf("firmware_core_test: ALL PASSED\n");
    return 0;
}
