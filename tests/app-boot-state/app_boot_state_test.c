#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "boot_state.h"
#include "fal.h"
#include "rtthread.h"
#include "config.h"

#define SYSTEM_SIZE (1024U * 1024U)

static uint8_t system_mem[SYSTEM_SIZE];
static const struct fal_partition system_part = { "system", SYSTEM_SIZE };

static uint8_t download_mem[108];
static const struct fal_partition download_part = { "download", sizeof(download_mem) };
static int fault_op = -1;
static int fault_slot = -1;
static int fault_remaining;

static int mutex_fail;
static int mutex_takes;
static int mutex_init_fail;
static int erase_calls;
static int write_calls;
static int delay_calls;
static uint32_t delay_values[8];
static void (*delay_hook)(uint32_t ms);

static struct rt_thread thread_obj;

rt_err_t rt_mutex_init(struct rt_mutex *mutex, const char *name, rt_uint8_t flag)
{
    (void)name;
    (void)flag;
    if (mutex_init_fail)
        return -RT_ERROR;
    mutex->initialized = 1;
    mutex->locked = 0;
    return RT_EOK;
}

rt_err_t rt_mutex_take(struct rt_mutex *mutex, int32_t timeout)
{
    (void)timeout;
    ++mutex_takes;
    if (mutex_fail || !mutex->initialized)
        return -RT_ERROR;
    assert(!mutex->locked);
    mutex->locked = 1;
    return RT_EOK;
}

rt_err_t rt_mutex_release(struct rt_mutex *mutex)
{
    assert(mutex->locked);
    mutex->locked = 0;
    return RT_EOK;
}

rt_thread_t rt_thread_create(const char *name, void (*entry)(void *), void *parameter,
                             uint32_t stack_size, rt_uint8_t priority, uint32_t tick)
{
    (void)name;
    (void)stack_size;
    (void)priority;
    (void)tick;
    thread_obj.entry = (void *)entry;
    thread_obj.parameter = parameter;
    return &thread_obj;
}

rt_err_t rt_thread_startup(rt_thread_t thread)
{
    return thread == &thread_obj ? RT_EOK : -RT_ERROR;
}

void rt_thread_mdelay(uint32_t ms)
{
    if (delay_calls < (int)(sizeof(delay_values) / sizeof(delay_values[0])))
        delay_values[delay_calls] = ms;
    ++delay_calls;
    if (delay_hook != NULL)
        delay_hook(ms);
}

static void reset_env(void)
{
    memset(system_mem, 0xFF, sizeof(system_mem));
    memset(download_mem, 0xFF, sizeof(download_mem));
    fault_op = -1;
    fault_slot = -1;
    fault_remaining = 0;
    mutex_fail = 0;
    mutex_init_fail = 0;
    erase_calls = 0;
    write_calls = 0;
    delay_calls = 0;
    memset(delay_values, 0, sizeof(delay_values));
    delay_hook = NULL;
}

static bool fault_hit(int op, uint32_t addr)
{
    if (fault_remaining == 0)
        return false;
    if (fault_op != -1 && fault_op != op)
        return false;
    if (fault_slot >= 0 && (int)(addr / BOOT_STATE_SLOT_SIZE) != fault_slot)
        return false;
    if (fault_remaining > 0)
        --fault_remaining;
    return true;
}

const struct fal_partition *fal_partition_find(const char *name)
{
    if (!strcmp(name, "download")) return &download_part;
    return strcmp(name, "system") == 0 ? &system_part : NULL;
}

int fal_partition_read(const struct fal_partition *part, uint32_t addr,
                       uint8_t *buf, size_t size)
{
    if (part == &download_part) {
        assert(addr + size <= sizeof(download_mem));
        memcpy(buf, download_mem + addr, size);
        return (int)size;
    }
    assert(part == &system_part && addr <= SYSTEM_SIZE && size <= SYSTEM_SIZE - addr);
    if (!fault_hit(3, addr))
        memcpy(buf, system_mem + addr, size);
    return (int)size;
}

int fal_partition_write(const struct fal_partition *part, uint32_t addr,
                        const uint8_t *buf, size_t size)
{
    assert(part == &system_part && addr <= SYSTEM_SIZE && size <= SYSTEM_SIZE - addr);
    if (fault_hit(1, addr))
        return -1;
    ++write_calls;
    memcpy(system_mem + addr, buf, size);
    return (int)size;
}

int fal_partition_erase(const struct fal_partition *part, uint32_t addr, size_t size)
{
    assert(part == &system_part && addr <= SYSTEM_SIZE && size <= SYSTEM_SIZE - addr);
    ++erase_calls;
    if (fault_hit(2, addr))
        return -1;
    memset(system_mem + addr, 0xFF, size);
    return (int)size;
}

static bool read_current_state(BootState *out)
{
    BootState first, second;
    const bool ok_first = boot_state_decode(system_mem, BOOT_STATE_RECORD_SIZE, &first);
    const bool ok_second = boot_state_decode(system_mem + BOOT_STATE_SLOT_SIZE,
                                             BOOT_STATE_RECORD_SIZE, &second);
    if (ok_first && ok_second) {
        *out = boot_state_generation_newer(second.generation, first.generation) ? second : first;
        return true;
    }
    if (ok_first) {
        *out = first;
        return true;
    }
    if (ok_second) {
        *out = second;
        return true;
    }
    boot_state_default(out);
    return false;
}

static void seed_slot(unsigned slot, const BootState *state)
{
    uint8_t record[BOOT_STATE_RECORD_SIZE];
    boot_state_encode(record, state);
    memcpy(download_mem, "RBL", 4);
    boot_state_put32(download_mem + 8, state->image_timestamp);
    boot_state_put32(download_mem + 76, state->image_crc);
    boot_state_put32(download_mem + 88, 8U);
    boot_state_put32(download_mem + 92, boot_state_crc32(download_mem, 92));
    boot_state_put32(download_mem + 104, 0x5555AAAAU);
    memset(system_mem + slot * BOOT_STATE_SLOT_SIZE, 0xFF, BOOT_STATE_SLOT_SIZE);
    memcpy(system_mem + slot * BOOT_STATE_SLOT_SIZE, record, sizeof(record));
}

extern int (*boot_state_init_env_export_ref)(void);
extern int (*boot_state_confirm_start_app_export_ref)(void);

static void test_confirm_flow(void)
{
    BootState state;

    reset_env();
    assert(boot_state_init_env_export_ref() == RT_EOK);
    assert(boot_state_confirm());
    assert(read_current_state(&state));
    assert(state.mode == BOOT_STATE_CONFIRMED && state.trial_count == 0U &&
           state.generation == 1U);
    {
        int writes = write_calls;
        assert(boot_state_confirm());
        assert(write_calls == writes);
        assert(read_current_state(&state) && state.generation == 1U);
    }

    assert(boot_state_request_factory_restore());
    assert(read_current_state(&state));
    assert(state.mode == BOOT_STATE_FACTORY_RESTORE && state.trial_count == 0U);
    uint32_t restore_gen = state.generation;

    /* Pending factory restore is left for the bootloader; the app skips confirm. */
    {
        int writes = write_calls;
        assert(!boot_state_confirm());
        assert(write_calls == writes);
        assert(read_current_state(&state));
        assert(state.mode == BOOT_STATE_FACTORY_RESTORE &&
               state.generation == restore_gen);
    }

    /* Trial state is confirmed by the application. */
    reset_env();
    boot_state_default(&state);
    boot_state_mark_trial(&state, 0x12345678U, 77U, 2U);
    state.generation = 9U;
    seed_slot(0U, &state);
    memset(system_mem, 0xFF, sizeof(system_mem));
    assert(!boot_state_confirm());
    seed_slot(0U, &state);
    download_mem[104] ^= 1U;
    assert(!boot_state_confirm());
    assert(!boot_state_request_factory_restore());
    download_mem[104] ^= 1U;
    assert(boot_state_confirm());
    assert(read_current_state(&state));
    assert(state.mode == BOOT_STATE_CONFIRMED && state.trial_count == 0U &&
           state.image_timestamp == 77U && state.image_crc == 0x12345678U &&
           state.generation == 10U);
}

static void test_confirm_retry_fallback_and_errors(void)
{
    BootState state;

    /* Transient erase failure is retried once in the same slot. */
    reset_env();
    fault_op = 2;
    fault_slot = 0;
    fault_remaining = 1;
    assert(boot_state_confirm());
    assert(read_current_state(&state) && state.generation == 1U);
    assert(erase_calls == 2);


    reset_env();
    assert(boot_state_confirm());
    assert(read_current_state(&state) && state.generation == 1U);
    fault_op = 2;
    fault_slot = 1;
    fault_remaining = -1;
    assert(!boot_state_request_factory_restore());
    assert(read_current_state(&state));
    assert(state.mode == BOOT_STATE_CONFIRMED && state.generation == 1U);
    fault_op = 3;
    assert(!boot_state_confirm() && !boot_state_request_factory_restore());

    /* Both slots failing leaves state untouched and reports failure. */
    reset_env();
    boot_state_default(&state);
    boot_state_mark_trial(&state, 0x1234U, 55U, 1U);
    state.generation = 4U;
    seed_slot(0U, &state);
    fault_op = 2;
    fault_slot = -1;
    fault_remaining = -1;
    assert(!boot_state_confirm());
    assert(read_current_state(&state));
    assert(state.mode == BOOT_STATE_TRIAL && state.generation == 4U);
    fault_remaining = 0;

    /* Lock failure fails closed without touching storage. */
    reset_env();
    mutex_fail = 1;
    int writes = write_calls;
    assert(!boot_state_confirm());
    assert(!boot_state_request_factory_restore());
    assert(write_calls == writes);
    mutex_fail = 0;
    assert(boot_state_confirm());

    for (int operation = 1; operation <= 2; ++operation) {
        reset_env();
        fault_op = operation;
        fault_remaining = -1;
        assert(!boot_state_request_factory_restore());
        assert(erase_calls == 4 && write_calls == 0);
        assert(!read_current_state(&state));
        fault_remaining = 0;
        assert(boot_state_request_factory_restore());
        assert(read_current_state(&state) && state.mode == BOOT_STATE_FACTORY_RESTORE);
    }
}

static void test_init_failure(void)
{
    reset_env();
    mutex_init_fail = 1;
    assert(boot_state_init_env_export_ref() != RT_EOK);
    assert(!boot_state_try_lock_for_reset());
    mutex_init_fail = 0;
    assert(boot_state_init_env_export_ref() == RT_EOK);
    mutex_fail = 1;
    assert(!boot_state_try_lock_for_reset());
    mutex_fail = 0;
    assert(boot_state_try_lock_for_reset());
    boot_state_unlock_after_reset();
    assert(boot_state_confirm());
}

static void clear_faults_on_retry_delay(uint32_t ms)
{
    if (ms == 5000U)
        fault_remaining = 0;
}

static void test_thread_retry_loop(void)
{
    BootState state;

    reset_env();
    fault_op = 2;
    fault_slot = -1;
    fault_remaining = -1;
    delay_hook = clear_faults_on_retry_delay;
    assert(boot_state_confirm_start_app_export_ref() == RT_EOK);
    assert(thread_obj.entry != NULL);
    ((void (*)(void *))thread_obj.entry)(thread_obj.parameter);
    assert(read_current_state(&state));
    assert(state.mode == BOOT_STATE_CONFIRMED);
    assert(delay_calls == 2);
    assert(delay_values[0] == OTA_CONFIRM_DELAY_MS);
    assert(delay_values[1] == OTA_CONFIRM_RETRY_DELAY_MS);
    reset_env();
    boot_state_mark_trial(&state, 17U, 18U, 3U);
    seed_slot(0, &state);
    fault_op = 1;
    fault_remaining = -1;
    ((void (*)(void *))thread_obj.entry)(thread_obj.parameter);
    assert(delay_calls == OTA_CONFIRM_RETRY_ATTEMPTS);
    assert(read_current_state(&state) && state.mode == BOOT_STATE_TRIAL && state.trial_count == 3U);
}

static void test_corrupt_trial_cannot_confirm_old_image(void)
{
    BootState state, older;

    reset_env();
    boot_state_default(&older);
    boot_state_mark_confirmed(&older);
    older.image_crc = 1U;
    older.image_timestamp = 1U;
    older.generation = 3U;
    seed_slot(0U, &older);
    boot_state_default(&state);
    boot_state_mark_trial(&state, 2U, 2U, 1U);
    state.generation = 4U;
    seed_slot(1U, &state);
    system_mem[BOOT_STATE_SLOT_SIZE + 20U] ^= 0xFFU;
    int writes = write_calls;
    assert(!boot_state_confirm());
    assert(!boot_state_request_factory_restore());
    assert(write_calls == writes);
    assert(read_current_state(&state) && state.generation == 3U &&
           state.mode == BOOT_STATE_CONFIRMED);
    seed_slot(0U, &older);
    assert(boot_state_confirm());
    system_mem[20] ^= 1U;
    memset(download_mem, 0xff, sizeof(download_mem));
    assert(!boot_state_confirm() && !boot_state_request_factory_restore());
    assert(write_calls == writes);
}

static void test_generation_wrap(void)
{
    BootState state;

    reset_env();
    boot_state_default(&state);
    boot_state_mark_trial(&state, 0x55AAU, 66U, 2U);
    state.generation = UINT32_MAX;
    seed_slot(0U, &state);
    assert(boot_state_confirm());
    assert(read_current_state(&state) && state.generation == 1U &&
           state.mode == BOOT_STATE_CONFIRMED);
}

int main(void)
{
    test_init_failure();
    test_confirm_flow();
    test_confirm_retry_fallback_and_errors();
    test_thread_retry_loop();
    test_corrupt_trial_cannot_confirm_old_image();
    test_generation_wrap();
    puts("app boot_state passed");
    return 0;
}
