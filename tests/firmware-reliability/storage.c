// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdint.h>
#include <assert.h>
#include <stddef.h>
#include <stdbool.h>
#define RT_USING_MEMHEAP_AS_HEAP
#define RT_USING_MEMHEAP_AUTO_BINDING
#define BSP_SRAM_HEAP_RESERVE 8192
#define RT_ALIGN_SIZE 4
#define RT_ALIGN(n,a) (((n)+(a)-1)&~((a)-1))
typedef size_t rt_size_t;
typedef bool rt_bool_t;
struct rt_memheap { size_t available_size; };
struct rt_memheap_item { uint32_t words[6]; };
static bool full;
static int attempts;
static void *rt_memheap_alloc(struct rt_memheap *heap, size_t size)
{
    attempts++;
    return full ? NULL : heap;
}
void *__real__memheap_alloc(struct rt_memheap *heap, size_t size) { return heap; }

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
int main(void)
{
    struct rt_memheap internal = {8192};
    assert(__wrap__memheap_alloc(&internal, 256) == &internal && !attempts);
    sram_ready = true;
    assert(__wrap__memheap_alloc(&internal, 256) == &system_heap);
    full = true;
    assert(__wrap__memheap_alloc(&internal, 256) == &internal && attempts == 2);
    internal.available_size = 16384;
    assert(__wrap__memheap_alloc(&internal, 256) == &internal && attempts == 2);
    full = false;
    assert(__wrap__memheap_alloc(&internal, 8192) == &system_heap);
    bus_wr = transfer;
    check(255, 0, SFUD_ERR_TIMEOUT, 3);
    check(-1, 0, SFUD_ERR_TIMEOUT, 3);
    check(255, 3, SFUD_SUCCESS, 3);
    check(1, 0, SFUD_ERR_TIMEOUT, 9903);
    check(1, 4000, SFUD_SUCCESS, 4000);
    check(0, 0, SFUD_SUCCESS, 1);
    uint8_t erase = SFUD_CMD_ERASE_CHIP;
    assert(!bounded_wr(NULL, &erase, 1, NULL, 0));
    check(1, 12000, SFUD_SUCCESS, 12000);
}
