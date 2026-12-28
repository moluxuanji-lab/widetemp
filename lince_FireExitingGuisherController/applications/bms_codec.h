// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef BMS_CODEC_H
#define BMS_CODEC_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t detector_id;
    uint8_t is_init;
    uint8_t any_flt_smoke;
    uint8_t any_flt_co;
    uint8_t any_flt_temp;
    uint8_t is_dv_on;
    uint8_t ext_leak;
    uint8_t is_valve_on;
    uint8_t any_det_offline;
    uint8_t fire_level;
    uint32_t sw_baseline_ver;
    uint8_t heartbeat;
    uint8_t bms_offline;
    uint8_t temp_val;
    uint8_t co_val;
    uint8_t flt_smoke;
    uint8_t flt_co;
    uint8_t flt_temp;
    uint8_t det_offline;
    uint8_t det_fire;
    uint8_t det_no_sample;
} BmsUploadInput;

uint8_t bms_codec_checksum(const uint8_t *data, uint8_t len);
bool bms_codec_verify_frame(const uint8_t data[8]);
uint8_t bms_codec_encode_sw_ver(uint32_t sw_baseline_ver);
void bms_codec_pack_upload(const BmsUploadInput *in, uint8_t out[8]);

#ifdef __cplusplus
}
#endif

#endif /* BMS_CODEC_H */
