// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdint.h>
#include <assert.h>
#include <stddef.h>
#include <stdbool.h>
#define RT_USING_MEMHEAP_AS_HEAP
#define RT_USING_MEMHEAP_AUTO_BINDING
#ifndef BSP_SRAM_HEAP_RESERVE
#define BSP_SRAM_HEAP_RESERVE 8192
#endif
#ifndef RT_ALIGN_SIZE
#define RT_ALIGN_SIZE 8
#endif
#define RT_ALIGN(n,a) (((n)+(a)-1)&~((a)-1))
typedef size_t rt_size_t;
typedef bool rt_bool_t;
#define RT_FALSE false
struct rt_memheap { size_t available_size; };
struct rt_memheap_item { uint32_t words[6]; };
static int attempts;
static int real_calls;
static int lock_depth;
#if BSP_SRAM_HEAP_RESERVE > 0
static bool full;
static int free_calls;
static void *rt_memheap_alloc(struct rt_memheap *heap, size_t size)
{
    assert(lock_depth == 1); /* Must not drop/re-acquire allocator lock recursively. */
    attempts++;
    return full ? NULL : heap;
}
static void test_free(void *ptr)
{
    (void)ptr;
    free_calls++;
}
#endif
void *__real__memheap_alloc(struct rt_memheap *heap, size_t size)
{
    assert(lock_depth == 1);
    real_calls++;
    return heap;
}

#define SFUD_ASSERT assert
#define SFUD_INFO(...)
#define SFUD_STATUS_REGISTER_BUSY 1
#define SFUD_CMD_ERASE_CHIP 0xc7
#define SFUD_CMD_READ_STATUS_REGISTER 5
typedef enum { SFUD_SUCCESS, SFUD_ERR_TIMEOUT=4 } sfud_err;
typedef struct { int unused; } sfud_spi;
typedef struct { struct { void (*delay)(void); size_t times; } retry; } sfud_flash;
typedef uint32_t rt_tick_t;
static rt_tick_t now;
static rt_tick_t rt_tick_get(void) { return now; }
static rt_tick_t rt_tick_from_millisecond(int ms) { return ms; }
static void rt_thread_delay(int ticks) { now += ticks; }
static void tick(void) { rt_thread_delay(1); }
static sfud_err sfud_read_status(const sfud_flash *, uint8_t *);
#include "storage.inc"

static int calls, ready, status;
static sfud_err transfer(const sfud_spi *spi, const uint8_t *tx, size_t n, uint8_t *rx, size_t m)
{
    if (m)
        *rx = ++calls == ready ? 0 : status;
    return status < 0 ? SFUD_ERR_TIMEOUT : SFUD_SUCCESS;
}
static sfud_err sfud_read_status(const sfud_flash *flash, uint8_t *rx)
{
    uint8_t cmd = 5;
    return bounded_wr(NULL, &cmd, 1, rx, 1);
}
static void check(int value, int at, sfud_err expected, int polls)
{
    sfud_flash f = {{tick, 2}};
    status = value;
    ready = at;
    calls = 0;
    now = UINT32_MAX - 10;
    assert(wait_busy(&f) == expected && calls == polls);
}
static void *alloc_locked(struct rt_memheap *heap, size_t size)
{
    lock_depth++;
#if BSP_SRAM_HEAP_RESERVE > 0
    void *ptr = __wrap__memheap_alloc(heap, size);
#else
    void *ptr = __real__memheap_alloc(heap, size);
#endif
    lock_depth--;
    return ptr;
}

int main(void)
{
    struct rt_memheap internal = {8192};
#if BSP_SRAM_HEAP_RESERVE > 0
    const rt_size_t margin = BSP_SRAM_HEAP_RESERVE + RT_ALIGN(sizeof(struct rt_memheap_item), RT_ALIGN_SIZE)
                           + 2 * RT_ALIGN(12, RT_ALIGN_SIZE) + RT_ALIGN_SIZE;
    /* Before SRAM is ready, stay on internal heap. */
    assert(alloc_locked(&internal, 256) == &internal && !attempts && real_calls == 1);
    /* SRAM ready, internal free below margin -> prefer external system_heap. */
    sram_ready = true;
    assert(alloc_locked(&internal, 256) == &system_heap && attempts == 1 && real_calls == 1);
    test_free(&system_heap);
    /* External full -> auto-binding fallback to internal heap. */
    full = true;
    assert(alloc_locked(&internal, 256) == &internal && attempts == 2 && real_calls == 2);
    /* Internal free comfortably above margin -> stay on internal. */
    internal.available_size = margin + 4096;
    assert(alloc_locked(&internal, 256) == &internal && attempts == 2 && real_calls == 3);
    /* Large request that would drop below margin -> prefer external. */
    full = false;
    assert(alloc_locked(&internal, 8192) == &system_heap && attempts == 3 && real_calls == 3);
    test_free(&system_heap);
    /* Gap #23: direct call targeting system_heap below margin must not recurse. */
    system_heap.available_size = margin;
    const int attempts_before = attempts;
    const int real_before = real_calls;
    assert(alloc_locked(&system_heap, 128) == &system_heap);
    assert(attempts == attempts_before && real_calls == real_before + 1);
    /* Gap #2: sram_ready dropping false mid-run falls back to internal. */
    sram_ready = false;
    internal.available_size = 8192;
    assert(alloc_locked(&internal, 256) == &internal && attempts == attempts_before);
    assert(free_calls == 2);
#else
    (void)system_heap; /* Suppress unused warning without editing drv_sram.c. */
    /* Reserve == 0: wrapper disabled; original internal-first behavior. */
    assert(alloc_locked(&internal, 256) == &internal && !attempts && real_calls == 1);
#endif
    bus_wr = transfer;
    check(255, 0, SFUD_ERR_TIMEOUT, 3);
    check(-1, 0, SFUD_ERR_TIMEOUT, 3);
    check(255, 3, SFUD_SUCCESS, 3);
    check(1, 0, SFUD_ERR_TIMEOUT, 9903);
    check(1, 4000, SFUD_SUCCESS, 4000);
    check(0, 0, SFUD_SUCCESS, 1);
    /* Gap #5: chip_erase allows long wait, then resets on completion. */
    uint8_t erase = SFUD_CMD_ERASE_CHIP;
    assert(!bounded_wr(NULL, &erase, 1, NULL, 0));
    check(1, 12000, SFUD_SUCCESS, 12000);
    /* After completion, budget must be back to 3.3 s (9903 polls max). */
    check(1, 0, SFUD_ERR_TIMEOUT, 9903);
    /* Gap #5: non-status command after chip_erase also resets budget immediately. */
    assert(!bounded_wr(NULL, &erase, 1, NULL, 0));
    uint8_t read_cmd = 0x03;
    assert(!bounded_wr(NULL, &read_cmd, 1, NULL, 0));
    check(1, 0, SFUD_ERR_TIMEOUT, 9903);
    /* B1: bus error and 0xff early returns must also clear chip_erase. */
    assert(!bounded_wr(NULL, &erase, 1, NULL, 0));
    check(-1, 0, SFUD_ERR_TIMEOUT, 3);
    check(1, 0, SFUD_ERR_TIMEOUT, 9903);
    assert(!bounded_wr(NULL, &erase, 1, NULL, 0));
    check(255, 0, SFUD_ERR_TIMEOUT, 3);
    check(1, 0, SFUD_ERR_TIMEOUT, 9903);
}
