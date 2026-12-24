// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIDETEMP_APP_BOOT_STATE_H
#define WIDETEMP_APP_BOOT_STATE_H

#include <stdbool.h>
#include "../../shared/boot_state.h"

/* Persist "this firmware booted successfully" after the confirmation delay. */
bool boot_state_confirm(void);

/* Persist a pending factory-firmware restore request for the bootloader. */
bool boot_state_request_factory_restore(void);

/* Read the shared record; invalid/erased storage reports confirmed defaults. */
bool boot_state_read(BootState *out);

#endif /* WIDETEMP_APP_BOOT_STATE_H */
