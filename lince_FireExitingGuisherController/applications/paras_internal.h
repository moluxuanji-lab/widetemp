// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_PARAS_INTERNAL_H
#define WIDETEMP_PARAS_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>
#include "config_store.h"

typedef struct {
    char name[16];
    char local[16];
    uint64_t run_time;
    uint64_t fault_time;
    uint32_t reboot_times;
    bool running_ready;
    uint8_t node;
    uint8_t cabinet_id;
    uint8_t bright;
    uint16_t smokepre;
    uint8_t tempWarn;
    uint8_t tempAlarm;
    uint32_t detector_mask;
    uint8_t bms_mask;
} ParasStatusSnapshot;

typedef bool (*ParasConfigEditFn)(ConfigStore *cfg, const char *key, const char *text);

bool paras_reboot_pending(void);
bool paras_reserve_reboot(void);
void paras_cancel_reboot(void);
void paras_start_reserved_reboot(uint32_t delay_ms);
void paras_request_reboot(uint32_t delay_ms);
bool paras_get_status_snapshot(ParasStatusSnapshot *out);
ConfigStoreResult paras_shell_commit(bool reset, ParasConfigEditFn edit,
                                     const char *key, const char *text);

#endif
