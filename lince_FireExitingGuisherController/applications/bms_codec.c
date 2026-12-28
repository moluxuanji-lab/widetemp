// SPDX-License-Identifier: GPL-3.0-or-later
#include "bms_codec.h"
#include <string.h>

uint8_t bms_codec_checksum(const uint8_t *data, uint8_t len)
{
    uint8_t sum = 0U;
    if (data == NULL) {
        return 0U;
    }
    while (len-- > 0U) {
        sum = (uint8_t)(sum + *data++);
    }
    return sum;
}

bool bms_codec_verify_frame(const uint8_t data[8])
{
    if (data == NULL) {
        return false;
    }
    return data[7] == bms_codec_checksum(data, 7U);
}

uint8_t bms_codec_encode_sw_ver(uint32_t sw_baseline_ver)
{
    if (sw_baseline_ver > 255U) {
        return 255U;
    }
    return (uint8_t)sw_baseline_ver;
}

void bms_codec_pack_upload(const BmsUploadInput *in, uint8_t out[8])
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, 8U);
    if (in == NULL) {
        return;
    }

    const uint8_t init = in->is_init ? 1U : 0U;
    const uint8_t any_flt_smoke   = (in->any_flt_smoke && init) ? 1U : 0U;
    const uint8_t any_flt_co      = (in->any_flt_co && init) ? 1U : 0U;
    const uint8_t any_flt_temp    = (in->any_flt_temp && init) ? 1U : 0U;
    const uint8_t is_dv_on        = in->is_dv_on ? 1U : 0U;
    const uint8_t ext_leak        = (in->ext_leak && init) ? 1U : 0U;
    /* Clamp fire_level to protocol range [0..2] before deriving the alarm flag. */
    const uint8_t fire_level      = (in->fire_level <= 2U) ? in->fire_level : 2U;
    const uint8_t fire            = (fire_level != 0U) ? 1U : 0U;

    const uint8_t is_valve_on     = in->is_valve_on ? 1U : 0U;
    const uint8_t any_det_offline = (in->any_det_offline && init) ? 1U : 0U;

    const uint8_t bms_offline     = in->bms_offline ? 1U : 0U;
    const uint8_t flt_smoke       = (in->flt_smoke && init) ? 1U : 0U;
    const uint8_t flt_co          = (in->flt_co && init) ? 1U : 0U;
    const uint8_t flt_temp        = (in->flt_temp && init) ? 1U : 0U;
    const uint8_t det_offline     = (in->det_offline && init) ? 1U : 0U;
    const uint8_t det_fire        = in->det_fire ? 1U : 0U;
    const uint8_t det_no_sample   = in->det_no_sample ? 1U : 0U;

    /* BMS CAN upload frame layout (8 bytes, 0x18FF301D):
     *   byte 0: detector_id
     *   byte 1: bit1=anyFltSmoke, bit2=anyFltCo, bit3=anyFltTemp,
     *           bit4=isDvOn, bit5=extLeak, bit6=fire (0=normal, 1=alarm)
     *   byte 2: bit2=isValveOn, bit5=anyDetOffline, bits6..7=fireLevel (0/1/2)
     *   byte 3: tempVal (0..255, actual = val - 40 C)
     *   byte 4: coVal   (0..255, actual = val * 10 ppm)
     *   byte 5: swVer   (0..255, actual = val * 0.1)
     *   byte 6: heartbeat (0..255, rolling counter)
     *   byte 7: bit0=bmsOffline, bit1=fltSmoke, bit2=fltCo,
     *           bit3=fltTemp, bit4=detOffline, bit5=detFire,
     *           bit6=detNoSample (masked slot; bytes 3/4 are placeholders) */
    out[0] = in->detector_id;
    out[1] = (uint8_t)((any_flt_smoke << 1) |
                       (any_flt_co << 2) |
                       (any_flt_temp << 3) |
                       (is_dv_on << 4) |
                       (ext_leak << 5) |
                       (fire << 6));
    out[2] = (uint8_t)((is_valve_on << 2) |
                       (any_det_offline << 5) |
                       (fire_level << 6));
    out[3] = in->temp_val;
    out[4] = in->co_val;
    out[5] = bms_codec_encode_sw_ver(in->sw_baseline_ver);
    out[6] = in->heartbeat;
    out[7] = (uint8_t)((bms_offline << 0) |
                       (flt_smoke << 1) |
                       (flt_co << 2) |
                       (flt_temp << 3) |
                       (det_offline << 4) |
                       (det_fire << 5) |
                       (det_no_sample << 6));
}
