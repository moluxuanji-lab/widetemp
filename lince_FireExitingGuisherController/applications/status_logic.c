// SPDX-License-Identifier: GPL-3.0-or-later
#include "status_logic.h"
#include "fire_logic.h"
#include <stddef.h>

uint8_t status_logic_detector_is_fault(uint8_t masked,
                                       uint8_t online,
                                       uint8_t bus_broken,
                                       uint8_t sensor_fault)
{
    if (masked) {
        return 0U;
    }
    if (!online || bus_broken || sensor_fault != 0U) {
        return 1U;
    }
    return 0U;
}

uint8_t status_logic_bus_broken(uint8_t port_ok_mask)
{
    return (port_ok_mask == 1U || port_ok_mask == 2U) ? 1U : 0U;
}

uint8_t status_logic_bms_effective_fault(uint8_t bms_offline,
                                         uint8_t bms_checksum_err,
                                         uint8_t bms_masked)
{
    if (bms_masked) {
        return 0U;
    }
    return (bms_offline || bms_checksum_err) ? 1U : 0U;
}

uint8_t status_logic_has_fire_fault(const uint8_t *fire_fault, uint8_t ch_count)
{
    if (fire_fault == NULL) {
        return 0U;
    }
    uint8_t count = (ch_count > STATUS_LOGIC_FIRE_CH_MAX) ? STATUS_LOGIC_FIRE_CH_MAX : ch_count;
    for (uint8_t ch = 0U; ch < count; ch++) {
        if (fire_fault[ch] != 0U) {
            return 1U;
        }
    }
    return 0U;
}

uint8_t status_logic_eval_sys_fault(const StatusEvalInput *in)
{
    if (in == NULL) {
        return 0U;
    }
    uint32_t det_eff  = in->detector_fault & ~in->detector_masked_bits;
    uint8_t  bms_eff  = status_logic_bms_effective_fault(in->bms_offline,
                                                         in->bms_checksum_err,
                                                         in->bms_masked);
    uint8_t  fire_eff = status_logic_has_fire_fault(in->fire_fault, in->fire_ch_count);
    return (det_eff || fire_eff || bms_eff) ? 1U : 0U;
}

uint32_t status_logic_pack_modbus_diag(const StatusEvalInput *in)
{
    if (in == NULL) {
        return 0U;
    }

    uint8_t all_fire_fault = 0U;
    uint8_t count = (in->fire_ch_count > STATUS_LOGIC_FIRE_CH_MAX)
                  ? STATUS_LOGIC_FIRE_CH_MAX
                  : in->fire_ch_count;
    for (uint8_t ch = 0U; ch < count; ch++) {
        all_fire_fault |= in->fire_fault[ch];
    }

    const uint16_t valve_on = (in->valve_on_bits != 0U) ? 1U : 0U;
    const uint16_t bus_open = (in->detector_bus_open_bits != 0U) ? 1U : 0U;
    const uint16_t bms_fault = status_logic_bms_effective_fault(in->bms_offline,
                                                                in->bms_checksum_err,
                                                                in->bms_masked);
    const uint16_t fault_pressure =
        (all_fire_fault & (FIRE_FAULT_UNCMD_PRS_FB | FIRE_FAULT_PRS_SENSOR)) ? 1U : 0U;
    const uint16_t act_err =
        (all_fire_fault & (FIRE_FAULT_CMD_NO_ACT | FIRE_FAULT_ACT_SENSOR | FIRE_FAULT_PRS_SENSOR)) ? 1U : 0U;
    const uint16_t fault_fb =
        (all_fire_fault & (FIRE_FAULT_UNCMD_ACT_FB | FIRE_FAULT_ACT_SENSOR)) ? 1U : 0U;

    /* 0x0040 status bitmap:
     *   bit 0:  alarm_l1
     *   bit 1:  alarm_l2
     *   bit 2:  valve_on
     *   bit 15: valid (STATUS_MODBUS_VALID_BIT) */
    const uint16_t status = (uint16_t)(STATUS_MODBUS_VALID_BIT |
                                       (((uint16_t)(in->alarm_l1 ? 1U : 0U)) << 0) |
                                       (((uint16_t)(in->alarm_l2 ? 1U : 0U)) << 1) |
                                       (valve_on << 2));
    /* 0x0041 faults bitmap:
     *   bit 0:    bus_open (raw detector bus-open status, not suppressed by mask)
     *   bit 1:    bms_fault (offline or checksum error, suppressed when masked)
     *   bit 2:    fault_pressure (uncmd pressure or pressure sensor fault)
     *   bit 3:    act_err (commanded no-act, act sensor, or pressure sensor fault)
     *   bit 4:    fault_fb (uncmd action feedback or act sensor fault)
     *   bits 5..8: retired (former 6A/CCU bits), always 0
     *   bit 15:   valid (STATUS_MODBUS_VALID_BIT) */
    const uint16_t faults = (uint16_t)(STATUS_MODBUS_VALID_BIT |
                                       (bus_open << 0) |
                                       (bms_fault << 1) |
                                       (fault_pressure << 2) |
                                       (act_err << 3) |
                                       (fault_fb << 4));

    return ((uint32_t)status << 16) | faults;
}
