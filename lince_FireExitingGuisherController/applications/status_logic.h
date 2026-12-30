// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef STATUS_LOGIC_H
#define STATUS_LOGIC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STATUS_MODBUS_VALID_BIT   0x8000U
#define STATUS_LOGIC_FIRE_CH_MAX  2U

typedef struct {
    uint32_t detector_fault;
    uint32_t detector_masked_bits;
    uint32_t detector_bus_open_bits;
    uint8_t fire_fault[STATUS_LOGIC_FIRE_CH_MAX];
    uint8_t fire_ch_count;
    uint8_t bms_offline;
    uint8_t bms_checksum_err;
    uint8_t bms_masked;
    uint8_t alarm_l1;
    uint8_t alarm_l2;
    uint8_t valve_on_bits;
} StatusEvalInput;

uint8_t status_logic_detector_is_fault(uint8_t masked,
                                       uint8_t online,
                                       uint8_t bus_broken,
                                       uint8_t sensor_fault);

/* port_ok_mask: bit0=Port1 有效, bit1=Port2 有效。双路冗余恰好一路存活才算
 * 总线开路；两路都在（3）或都没有数据（0）都不算。调用方每次发布都应重新
 * 求值并直接覆盖存储值，避免未安装/被屏蔽槽位残留旧的开路标志。 */
uint8_t status_logic_bus_broken(uint8_t port_ok_mask);

uint8_t status_logic_bms_effective_fault(uint8_t bms_offline,
                                         uint8_t bms_checksum_err,
                                         uint8_t bms_masked);

uint8_t status_logic_has_fire_fault(const uint8_t *fire_fault, uint8_t ch_count);

uint8_t status_logic_eval_sys_fault(const StatusEvalInput *in);

/* High 16 bits = Modbus 0x0040 status; low 16 bits = Modbus 0x0041 faults. */
uint32_t status_logic_pack_modbus_diag(const StatusEvalInput *in);

#ifdef __cplusplus
}
#endif

#endif /* STATUS_LOGIC_H */
