// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_BOOTLOADER_BOOT_STATE_H
#define WIDETEMP_BOOTLOADER_BOOT_STATE_H

#include <stdbool.h>
#include "../../shared/boot_state.h"

typedef enum {
    BOOT_PREPARE_NORMAL = 0,
    BOOT_PREPARE_RESTORE_QUEUED = 1,
    BOOT_PREPARE_FAIL_CLOSED = 2
} boot_prepare_result_t;

/*
 * Prepare the boot state before QBoot releases download -> app.
 * RESTORE_QUEUED means a factory image was copied to download and the caller
 * must skip USB scanning so the restore is not overwritten. FAIL_CLOSED means
 * state persistence or a required restore I/O failed and the caller must not
 * let QBoot release download.
 */
boot_prepare_result_t boot_state_prepare_boot(void);

/*
 * Inspect download after USB scanning (or a restore) and mark new images.
 * Returns false on a state persistence or flash I/O failure that must block
 * QBoot from releasing download.
 */
bool boot_state_note_download(void);
bool boot_state_blocks_app(void);

/* Lower-level helpers exposed for host tests. */
bool boot_state_load(BootState *out);
bool boot_state_store(BootState *state);
bool boot_state_restore_factory(void);

#endif /* WIDETEMP_BOOTLOADER_BOOT_STATE_H */
