#ifndef WIDETEMP_BOOT_STATE_HOST_H
#define WIDETEMP_BOOT_STATE_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct fal_partition {
    const char *name;
    size_t len;
};

const struct fal_partition *fal_partition_find(const char *name);
int fal_partition_read(const struct fal_partition *part, uint32_t addr,
                       uint8_t *buf, size_t size);
int fal_partition_write(const struct fal_partition *part, uint32_t addr,
                        const uint8_t *buf, size_t size);
int fal_partition_erase(const struct fal_partition *part, uint32_t addr, size_t size);

#define LOG_E(...) ((void)0)
#define LOG_I(...) ((void)0)
#define LOG_W(...) ((void)0)

#endif
