// SPDX-License-Identifier: GPL-3.0-or-later
#include <rtthread.h>
#include <fal.h>
#include <string.h>
#include "config.h"
#include "tftp_policy.h"
#include "boot_state.h"
#ifdef RT_USING_ULOG
#include "app.h"
#endif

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

typedef enum { SLOT_IO = -2, SLOT_DAMAGED = -1, SLOT_EMPTY, SLOT_VALID, SLOT_FALLBACK } slot_result_t;

static bool checked_read(const struct fal_partition *part, uint32_t offset,
                         uint8_t *data, size_t size)
{
    uint8_t second[TFTP_RBL_HEADER_SIZE];
    if (size > sizeof(second))
        return false;
    memset(data, 0x55, size);
    memset(second, 0xAA, size);
    return fal_partition_read(part, offset, data, size) == (int)size &&
           fal_partition_read(part, offset, second, size) == (int)size &&
           memcmp(data, second, size) == 0;
}

static slot_result_t read_slot(const struct fal_partition *part, unsigned slot, BootState *state)
{
    uint8_t record[BOOT_STATE_RECORD_SIZE];
    const size_t offset = (size_t)slot * BOOT_STATE_SLOT_SIZE;
    if (!checked_read(part, offset, record, sizeof(record)))
        return SLOT_IO;
    if (boot_state_decode(record, sizeof(record), state))
        return SLOT_VALID;
    for (size_t index = 0; index < sizeof(record); ++index)
        if (record[index] != 0xFF)
            return SLOT_DAMAGED;
    return SLOT_EMPTY;
}

/* Select the newest valid slot (or report no record). */
static slot_result_t load_state(const struct fal_partition *part, BootState *state, int *slot)
{
    BootState first, second;
    const slot_result_t ok_first = read_slot(part, 0U, &first);
    const slot_result_t ok_second = read_slot(part, 1U, &second);
    if (ok_first == SLOT_IO || ok_second == SLOT_IO) {
        LOG_E("boot state read failed");
        return SLOT_IO;
    }
    if (ok_first == SLOT_VALID && ok_second == SLOT_VALID) {
        if (boot_state_generation_newer(second.generation, first.generation)) {
            *state = second;
            if (slot) *slot = 1;
        } else {
            *state = first;
            if (slot) *slot = 0;
        }
        return SLOT_VALID;
    }
    if (ok_first == SLOT_VALID) {
        *state = first;
        if (slot) *slot = 0;
        return ok_second == SLOT_DAMAGED ? SLOT_FALLBACK : SLOT_VALID;
    }
    if (ok_second == SLOT_VALID) {
        *state = second;
        if (slot) *slot = 1;
        return ok_first == SLOT_DAMAGED ? SLOT_FALLBACK : SLOT_VALID;
    }
    boot_state_default(state);
    if (slot) *slot = -1;
    return ok_first == SLOT_EMPTY && ok_second == SLOT_EMPTY ? SLOT_EMPTY : SLOT_DAMAGED;
}

static bool write_slot(const struct fal_partition *part, unsigned slot,
                       const uint8_t record[BOOT_STATE_RECORD_SIZE])
{
    const size_t offset = (size_t)slot * BOOT_STATE_SLOT_SIZE;
    uint8_t check[BOOT_STATE_RECORD_SIZE];
    if (fal_partition_erase(part, offset, BOOT_STATE_SLOT_SIZE) < 0 ||
        fal_partition_write(part, offset, record, BOOT_STATE_RECORD_SIZE) !=
            (int)BOOT_STATE_RECORD_SIZE ||
        !checked_read(part, offset, check, sizeof(check)) ||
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
    const slot_result_t loaded = load_state(part, &current, &latest_slot);
    if (loaded < SLOT_EMPTY)
        return false;
    const bool has_current = loaded >= SLOT_VALID;
    const unsigned primary_slot = has_current ? (unsigned)(1 - latest_slot) : 0U;
    const unsigned fallback_slot = 1U;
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
    if (has_current)
        return false;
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
    const bool result = boot_state_partition(&part) && load_state(part, out, NULL) >= SLOT_VALID;
    if (!result)
        boot_state_default(out);
    unlock_state();
    return result;
}

static bool installation_matches(const BootState *state)
{
    const struct fal_partition *download = fal_partition_find("download");
    uint8_t header[TFTP_RBL_HEADER_SIZE], sign[TFTP_RBL_RELEASE_SIGN_SIZE];
    if (!download || download->len < sizeof(header) + sizeof(sign) ||
        !checked_read(download, 0, header, sizeof(header)))
        return false;
    if (!state)
        return boot_state_get32(header) == UINT32_MAX;
    if (memcmp(header, "RBL", 4) != 0 ||
        boot_state_crc32(header, TFTP_RBL_OFF_HDR_CRC) != boot_state_get32(header + TFTP_RBL_OFF_HDR_CRC) ||
        !boot_state_same_image(state, boot_state_get32(header + TFTP_RBL_OFF_PKG_CRC),
                               boot_state_get32(header + TFTP_RBL_OFF_TIME_STAMP)))
        return false;
    const uint32_t size = boot_state_get32(header + TFTP_RBL_OFF_PKG_SIZE);
    if (!size || size > download->len - sizeof(header) - sizeof(sign))
        return false;
    const uint32_t offset = (sizeof(header) + size + TFTP_RBL_RELEASE_SIGN_ALIGN - 1U) &
                            ~(TFTP_RBL_RELEASE_SIGN_ALIGN - 1U);
    return offset <= download->len - sizeof(sign) &&
           checked_read(download, offset, sign, sizeof(sign)) &&
           boot_state_get32(sign) == 0x5555AAAAU;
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
    const slot_result_t loaded = load_state(part, &state, NULL);
    const bool has_state = loaded >= SLOT_VALID;
    if (loaded < SLOT_EMPTY || (!has_state && !installation_matches(NULL)) ||
        (has_state && state.mode != BOOT_STATE_FACTORY_RESTORE &&
         !installation_matches(state.mode == BOOT_STATE_CONFIRMED && !state.image_crc &&
                               !state.image_timestamp ? NULL : &state))) {
        unlock_state();
        return false;
    }
    if (has_state && state.mode == BOOT_STATE_FACTORY_RESTORE) {
        LOG_W("boot confirmation skipped: factory restore pending");
    } else if (has_state && state.mode == BOOT_STATE_CONFIRMED) {
        result = true;
    } else {
        boot_state_mark_confirmed(&state);
        result = store_state(part, &state);
        if (result) {
            LOG_I("application confirmed (generation %u)", (unsigned)state.generation);
#ifdef RT_USING_ULOG
            App_ulogFlush(1000);
#endif
        } else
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
    const slot_result_t loaded = boot_state_partition(&part) ? load_state(part, &state, NULL) : SLOT_IO;
    if (loaded >= SLOT_EMPTY && state.mode != BOOT_STATE_TRIAL &&
        (loaded != SLOT_FALLBACK || installation_matches(&state))) {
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
