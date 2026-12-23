// SPDX-License-Identifier: GPL-3.0-or-later
#include <rtthread.h>
#include <fal.h>
#include <string.h>
#include "config.h"
#include "boot_state.h"
#include "modbus_uptime_protocol.h"

#define DBG_TAG "bootstate"
#define DBG_LVL DBG_INFO
#include <rtdbg.h>

#define BOOT_STATE_WRITE_ATTEMPTS 2U
#ifdef BOOT_STATE_HOST_TEST
extern const uint8_t *boot_state_host_flash;
#define BOOT_STATE_FLASH_BASE boot_state_host_flash
#else
#define BOOT_STATE_FLASH_BASE ((const uint8_t *)(uintptr_t)0x08000000u)
#endif
#define BOOT_STATE_FLASH_SIZE 0x00020000u

static struct rt_mutex boot_state_lock;
static bool boot_state_lock_ready;

/* Keep the confirmation marker in the raw image for the bootloader. */
const char boot_state_confirm_marker[] = BOOT_STATE_CONFIRM_MARKER;
static const char *volatile boot_state_marker_keep;

static bool boot_state_partition(const struct fal_partition **out)
{
    const struct fal_partition *part = fal_partition_find(BOOT_STATE_PART_NAME);
    if (part == RT_NULL ||
        part->len < (size_t)BOOT_STATE_SLOT_SIZE * BOOT_STATE_SLOT_COUNT) {
        LOG_W("boot state partition '%s' unavailable", BOOT_STATE_PART_NAME);
        return false;
    }
    *out = part;
    return true;
}

static bool read_slot(const struct fal_partition *part, unsigned slot, BootState *state)
{
    uint8_t record[BOOT_STATE_RECORD_SIZE];
    const size_t offset = (size_t)slot * BOOT_STATE_SLOT_SIZE;
    if (fal_partition_read(part, offset, record, sizeof(record)) != (int)sizeof(record))
        return false;
    return boot_state_decode(record, sizeof(record), state);
}

/* Select the newest valid slot (or report no record). */
static bool load_state(const struct fal_partition *part, BootState *state, int *slot)
{
    BootState first, second;
    const bool ok_first = read_slot(part, 0U, &first);
    const bool ok_second = read_slot(part, 1U, &second);
    return boot_state_select_slot(&first, ok_first, &second, ok_second, state, slot);
}

static bool write_slot(const struct fal_partition *part, unsigned slot,
                       const uint8_t record[BOOT_STATE_RECORD_SIZE])
{
    const size_t offset = (size_t)slot * BOOT_STATE_SLOT_SIZE;
    uint8_t check[BOOT_STATE_RECORD_SIZE];
    if (fal_partition_erase(part, offset, BOOT_STATE_SLOT_SIZE) < 0 ||
        fal_partition_write(part, offset, record, BOOT_STATE_RECORD_SIZE) !=
            (int)BOOT_STATE_RECORD_SIZE ||
        fal_partition_read(part, offset, check, sizeof(check)) != (int)sizeof(check) ||
        memcmp(record, check, BOOT_STATE_RECORD_SIZE) != 0) {
        LOG_E("boot state slot %u write failed", slot);
        return false;
    }
    return true;
}

static bool store_state(const struct fal_partition *part, BootState *state)
{
    int latest_slot = -1;
    BootState current;
    const bool has_current = load_state(part, &current, &latest_slot);
    const unsigned primary_slot = has_current ? (unsigned)(1 - latest_slot) : 0U;
    const unsigned fallback_slot = has_current ? (unsigned)latest_slot : 1U;
    uint8_t record[BOOT_STATE_RECORD_SIZE];
    unsigned attempt;

    state->generation = boot_state_next_generation(has_current, current.generation);
    boot_state_encode(record, state);
    for (attempt = 0U; attempt < BOOT_STATE_WRITE_ATTEMPTS; ++attempt) {
        if (write_slot(part, primary_slot, record))
            return true;
    }
    LOG_W("boot state primary slot %u failed; falling back to slot %u",
          primary_slot, fallback_slot);
    for (attempt = 0U; attempt < BOOT_STATE_WRITE_ATTEMPTS; ++attempt) {
        if (write_slot(part, fallback_slot, record))
            return true;
    }
    LOG_E("boot state write failed on both slots");
    return false;
}

static bool lock_state(void)
{
    if (!boot_state_lock_ready) {
        if (rt_mutex_init(&boot_state_lock, "bst", RT_IPC_FLAG_PRIO) != RT_EOK)
            return false;
        boot_state_lock_ready = true;
    }
    return rt_mutex_take(&boot_state_lock, RT_WAITING_FOREVER) == RT_EOK;
}

static void unlock_state(void)
{
    rt_mutex_release(&boot_state_lock);
}

static bool bootloader_supports_boot_state(void)
{
    struct modbus_boot_version version;
    if (!modbus_read_boot_version(BOOT_STATE_FLASH_BASE, BOOT_STATE_FLASH_SIZE, &version))
        return false;
    return modbus_boot_version_at_least(&version,
        BOOT_STATE_MIN_BOOTLOADER_MAJOR, BOOT_STATE_MIN_BOOTLOADER_MINOR,
        BOOT_STATE_MIN_BOOTLOADER_PATCH) != 0;
}

bool boot_state_confirm(void)
{
    BootState state;
    bool result = false;
    if (!lock_state())
        return false;
    const struct fal_partition *part;
    if (!boot_state_partition(&part)) {
        unlock_state();
        return false;
    }
    const bool has_state = load_state(part, &state, NULL);
    if (has_state && state.mode == BOOT_STATE_FACTORY_RESTORE) {
        if (bootloader_supports_boot_state()) {
            /* A bootloader that supports boot_state may have retained this
             * request after a transient I/O failure; leave it for retry. */
            LOG_W("factory restore pending; skipping application confirmation");
            unlock_state();
            return true;
        }
        /* A bootloader without boot_state support ignores this record; clear
         * it so a later bootloader upgrade cannot unexpectedly restore factory. */
        LOG_W("stale factory restore request from unsupported bootloader; clearing");
        boot_state_mark_confirmed(&state);
        result = store_state(part, &state);
        if (result)
            LOG_I("application confirmed (generation %u)", (unsigned)state.generation);
        else
            LOG_E("application confirmation write failed");
    } else if (has_state && state.mode == BOOT_STATE_CONFIRMED) {
        result = true;
    } else {
        boot_state_mark_confirmed(&state);
        result = store_state(part, &state);
        if (result)
            LOG_I("application confirmed (generation %u)", (unsigned)state.generation);
        else
            LOG_E("application confirmation write failed");
    }
    unlock_state();
    return result;
}

bool boot_state_request_factory_restore(void)
{
    BootState state;
    if (!lock_state())
        return false;
    const struct fal_partition *part;
    bool result = false;
    if (boot_state_partition(&part)) {
        load_state(part, &state, NULL);
        boot_state_mark_restore(&state);
        result = store_state(part, &state);
        if (result)
            LOG_W("factory firmware restore requested (generation %u)",
                  (unsigned)state.generation);
        else
            LOG_E("factory firmware restore request write failed");
    }
    unlock_state();
    return result;
}

static void boot_confirm_thread_entry(void *parameter)
{
    RT_UNUSED(parameter);
    rt_thread_mdelay(OTA_CONFIRM_DELAY_MS);
    for (unsigned attempt = 1U; attempt <= OTA_CONFIRM_RETRY_ATTEMPTS; ++attempt) {
        if (boot_state_confirm())
            return;
        LOG_W("application confirmation attempt %u/%u failed",
              attempt, OTA_CONFIRM_RETRY_ATTEMPTS);
        if (attempt < OTA_CONFIRM_RETRY_ATTEMPTS)
            rt_thread_mdelay(OTA_CONFIRM_RETRY_DELAY_MS);
    }
    LOG_E("application was not confirmed after %u attempts", OTA_CONFIRM_RETRY_ATTEMPTS);
}

static int boot_state_init(void)
{
    boot_state_marker_keep = boot_state_confirm_marker;
    if (boot_state_marker_keep[0] == '\0')
        return -RT_ERROR;
    if (!boot_state_lock_ready) {
        if (rt_mutex_init(&boot_state_lock, "bst", RT_IPC_FLAG_PRIO) != RT_EOK) {
            LOG_E("boot state mutex initialization failed");
            return -RT_ERROR;
        }
        boot_state_lock_ready = true;
    }
    return RT_EOK;
}
INIT_ENV_EXPORT(boot_state_init);

static int boot_state_confirm_start(void)
{
    rt_thread_t thread = rt_thread_create("bootcfm",
                                          boot_confirm_thread_entry,
                                          RT_NULL,
                                          OTA_CONFIRM_THREAD_STACK_SIZE,
                                          OTA_CONFIRM_THREAD_PRIORITY,
                                          OTA_CONFIRM_THREAD_TICK);
    if (thread == RT_NULL) {
        LOG_E("cannot create boot confirmation thread");
        return -RT_ENOMEM;
    }
    return rt_thread_startup(thread);
}
INIT_APP_EXPORT(boot_state_confirm_start);
