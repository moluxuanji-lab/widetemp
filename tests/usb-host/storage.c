#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef int rt_err_t, ml_bool;
typedef void *rt_device_t;
enum { RT_FALSE, RT_ERROR, RT_EOK = 0, FILE_BUFF_SIZE = 4096 };
#define RT_NULL NULL
#define LOG_E(...) ((void)0)
#define LOG_I(...) ((void)0)
#define rt_kprintf(...) ((void)printf(__VA_ARGS__))

static struct dfs_filesystem { rt_device_t dev_id; } mount, *lookup;
static rt_device_t usb_device;
#define rt_device_find(name) usb_device
#define dfs_filesystem_lookup(path) lookup

static struct fal_partition { size_t len; } part = { 8192 };
static char file_buf[FILE_BUFF_SIZE];
static long length;
static int reads, erases, writes, led, closed;
static size_t written;
static enum { OK, SHORT_FIRST, SHORT_SECOND, ERASE_ERROR, WRITE_ERROR } fault;
#define dev_led_open(id) (++led)
#define dev_led_close(id) (--led)
#define fopen(path, mode) stdin
#define fclose(stream) (++closed)
#define fseek(stream, offset, origin) ((void)(stream), 0)
#define ftell(stream) length
#define fal_partition_find(name) (&part)

static size_t read_block(void *buf, size_t unit, size_t count, FILE *stream)
{
    assert(unit == 1 && count <= FILE_BUFF_SIZE && led == 1);
    ++reads;
    if ((fault == SHORT_FIRST && reads == 1) || (fault == SHORT_SECOND && reads == 2))
        --count;
    memset(buf, reads, count);
    return count;
}
#define fread read_block

static int fal_partition_erase(const struct fal_partition *p, size_t offset, size_t size)
{
    assert(p == &part && offset == 0 && size == (size_t)length && reads == 1);
    ++erases;
    return fault == ERASE_ERROR ? -1 : (int)size;
}

static int fal_partition_write(const struct fal_partition *p, size_t offset, uint8_t *data, size_t n)
{
    assert(p == &part && erases == 1 && offset == written && n && n <= FILE_BUFF_SIZE);
    assert(offset + n <= (size_t)length && data[0] == reads && data[n - 1] == reads);
    ++writes;
    if (fault == WRITE_ERROR) return (int)n - 1;
    written += n;
    return (int)n;
}

#include "storage.inc"

static void check(long size, int failure, int expected_reads, int expected_erases, int expected_writes)
{
    length = size;
    fault = failure;
    reads = erases = writes = closed = 0;
    written = 0;
    int valid = !failure && size > 0 && size <= (long)part.len;
    assert(fw_load("image.rbl") == (valid ? RT_EOK : RT_ERROR));
    assert(led == 0 && closed == 1 && reads == expected_reads);
    assert(erases == expected_erases && writes == expected_writes);
    if (valid) assert(written == (size_t)size);
}

int main(void)
{
    assert(!check_is_mounted("/usb"));
    usb_device = &part;
    assert(!check_is_mounted("/usb"));
    lookup = &mount;
    mount.dev_id = &mount;
    assert(!check_is_mounted("/usb"));
    mount.dev_id = usb_device;
    assert(check_is_mounted("/usb"));

    check(0, OK, 0, 0, 0);
    check(8193, OK, 0, 0, 0);
    check(4097, SHORT_FIRST, 1, 0, 0);
    check(4097, SHORT_SECOND, 2, 1, 1);
    check(4097, ERASE_ERROR, 1, 1, 0);
    check(4097, WRITE_ERROR, 1, 1, 1);
    check(1, OK, 1, 1, 1);
    check(4096, OK, 1, 1, 1);
    check(4097, OK, 2, 1, 2);
    check(8192, OK, 2, 1, 2);
}
