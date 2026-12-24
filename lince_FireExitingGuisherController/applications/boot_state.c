// SPDX-License-Identifier: GPL-3.0-or-later
#include <rtthread.h>
#include <fal.h>
#include <string.h>
#include "config.h"
#include "boot_state.h"

#define DBG_TAG "bootstate"
#define DBG_LVL DBG_INFO
#include <rtdbg.h>

#define BOOT_STATE_WRITE_ATTEMPTS 2U

static struct rt_mutex boot_state_lock;
static bool boot_state_lock_ready;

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
    if (ok_first && ok_second) {
        if (boot_state_generation_newer(second.generation, first.generation)) {
            *state = second;
            if (slot) *slot = 1;
        } else {
            *state = first;
            if (slot) *slot = 0;
        }
        return true;
    }
    if (ok_first) {
        *state = first;
        if (slot) *slot = 0;
        return true;
    }
    if (ok_second) {
        *state = second;
        if (slot) *slot = 1;
        return true;
    }
    boot_state_default(state);
    if (slot) *slot = -1;
    return false;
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

    const uint32_t next_generation =
        has_current ? (current.generation == UINT32_MAX ? 1U : current.generation + 1U) : 1U;
    state->generation = next_generation;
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

bool boot_state_try_lock_for_reset(void)
{
    return boot_state_lock_ready && rt_mutex_take(&boot_state_lock, 0) == RT_EOK;
}

void boot_state_unlock_after_reset(void)
{
    unlock_state();
}

bool boot_state_read(BootState *out)
{
    const struct fal_partition *part;
    if (out == RT_NULL || !lock_state())
        return false;
    const bool result = boot_state_partition(&part) && load_state(part, out, NULL);
    if (!result)
        boot_state_default(out);
    unlock_state();
    return result;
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
        LOG_W("boot confirmation skipped: factory restore pending");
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
