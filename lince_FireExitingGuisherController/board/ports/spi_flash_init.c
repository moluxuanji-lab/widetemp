/*
 * Copyright (c) 2006-2021, RT-Thread Development Team
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Change Logs:
 * Date           Author       Notes
 * 2018-11-27     SummerGift   add spi flash port file
 */

#include <rtthread.h>
#include "spi_flash.h"
#include "spi_flash_sfud.h"
#include <drv_spi.h>
#include <drv_gpio.h>

#if defined(BSP_USING_SPI_FLASH)

#ifndef FAL_USING_NOR_FLASH_DEV_NAME
    #define FAL_USING_NOR_FLASH_DEV_NAME "W25Q01"
#endif
/* One W25Q, serialized by SFUD. Keep long waits for chip erase only.
 * SFUD retries twice after each failed status transfer. Poll legitimate
 * BUSY locally so an open bus costs only three transfers in total. */
static sfud_err (*bus_wr)(const sfud_spi *, const uint8_t *, size_t, uint8_t *, size_t);
static rt_bool_t chip_erase;

static sfud_err bounded_wr(const sfud_spi *spi, const uint8_t *tx, size_t nt,
                           uint8_t *rx, size_t nr)
{
    if (nt != 1 || nr != 1 || tx[0] != SFUD_CMD_READ_STATUS_REGISTER)
    {
        chip_erase = nt == 1 && tx[0] == SFUD_CMD_ERASE_CHIP;
        return bus_wr(spi, tx, nt, rx, nr);
    }
    const rt_tick_t start = rt_tick_get();
    const rt_tick_t budget = rt_tick_from_millisecond(chip_erase ? 200000 : 3300);
    for (;;)
    {
        sfud_err err = bus_wr(spi, tx, nt, rx, nr);
        if (err != SFUD_SUCCESS)
        {
            chip_erase = RT_FALSE;
            return err;
        }
        if (*rx == 0xff)
        {
            chip_erase = RT_FALSE;
            return SFUD_ERR_TIMEOUT;
        }
        if (!(*rx & SFUD_STATUS_REGISTER_BUSY))
        {
            chip_erase = RT_FALSE;
            return SFUD_SUCCESS;
        }
        if (rt_tick_get() - start >= budget)
        {
            chip_erase = RT_FALSE;
            return SFUD_ERR_TIMEOUT;
        }
        rt_thread_delay(1);
    }
}

static int rt_hw_spi_flash_init(void)
{
    __HAL_RCC_GPIOC_CLK_ENABLE();
    
    struct rt_spi_device *spi_device = RT_NULL;

    spi_device = (struct rt_spi_device *)rt_malloc(sizeof(struct rt_spi_device));
    if(RT_NULL == spi_device)
    {
        LOG_E("Failed to malloc the spi device.");
        return -RT_ENOMEM;
    }
    if (RT_EOK != rt_spi_bus_attach_device_cspin(spi_device, "spi30", "spi3",GET_PIN(A, 15), RT_NULL))
    {
        LOG_E("Failed to attach the spi device.");
        return -RT_ERROR;
    }
    if (RT_NULL == rt_sfud_flash_probe(FAL_USING_NOR_FLASH_DEV_NAME, "spi30"))
    {
        LOG_E("Failed to probe the W25Q01.");
        return -RT_ERROR;
    };

    sfud_flash_t flash = rt_sfud_flash_find_by_dev_name(FAL_USING_NOR_FLASH_DEV_NAME);
    if (!flash)
        return -RT_ERROR;
    bus_wr = flash->spi.wr;
    flash->spi.wr = bounded_wr;
    flash->retry.times = 2;
    return RT_EOK;
}
INIT_COMPONENT_EXPORT(rt_hw_spi_flash_init);
#endif

