// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_BOOTLOADER_BOOT_STATE_H
#define WIDETEMP_BOOTLOADER_BOOT_STATE_H

#include <stdbool.h>
#include "../../shared/boot_state.h"

/*
 * Prepare the boot state before QBoot releases download -> app.
 * Returns true when a factory image was copied to download and the caller
 * should skip USB scanning so the restore is not overwritten.
 */
bool boot_state_prepare_boot(void);

/* Inspect download after USB scanning (or a restore) and mark new images. */
void boot_state_note_download(void);

/* Lower-level helpers exposed for host tests. */
bool boot_state_load(BootState *out);
bool boot_state_store(BootState *state);
bool boot_state_restore_factory(void);

#endif /* WIDETEMP_BOOTLOADER_BOOT_STATE_H */
