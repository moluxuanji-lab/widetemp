/*
 * Copyright (c) 2006-2018, RT-Thread Development Team
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Change Logs:
 * Date           Author       Notes
 * 2018-05-17     armink       the first version
 */

#ifndef _FAL_CFG_H_
#define _FAL_CFG_H_

#include <rtconfig.h>
#include <board.h>

#ifndef FAL_USING_NOR_FLASH_DEV_NAME
#define FAL_USING_NOR_FLASH_DEV_NAME    "W25Q01"
#endif

#ifndef FILE_PART_NAME
#define FILE_PART_NAME          "filesystem"
#endif

#ifndef PARAS_PART_NAME
#define PARAS_PART_NAME         "paras"
#endif

#ifndef UPGRADE_PART_NAME
#define UPGRADE_PART_NAME       "download"
#endif

#ifndef FACTORY_PART_NAME
#define FACTORY_PART_NAME       "factory"
#endif

#define RT_APP_PART_ADDR        0x08020000

#if 1
#define FLASH_SIZE_GRANULARITY_16K   (4 * 16 * 1024)
#define FLASH_SIZE_GRANULARITY_64K   (1 * 64 * 1024)
#define FLASH_SIZE_GRANULARITY_128K  (4 * 128 * 1024)

#define STM32_FLASH_START_ADRESS_16K  STM32_FLASH_START_ADRESS
#define STM32_FLASH_START_ADRESS_64K  STM32_FLASH_START_ADRESS
#define STM32_FLASH_START_ADRESS_128K STM32_FLASH_START_ADRESS
#else
#define FLASH_SIZE_GRANULARITY_16K   (4 * 16 * 1024)
#define FLASH_SIZE_GRANULARITY_64K   (1 * 64 * 1024)
#define FLASH_SIZE_GRANULARITY_128K  (7 * 128 * 1024)

#define STM32_FLASH_START_ADRESS_16K  STM32_FLASH_START_ADRESS
#define STM32_FLASH_START_ADRESS_64K  (STM32_FLASH_START_ADRESS_16K + FLASH_SIZE_GRANULARITY_16K)
#define STM32_FLASH_START_ADRESS_128K (STM32_FLASH_START_ADRESS_64K + FLASH_SIZE_GRANULARITY_64K)
#endif

/* ===================== Flash device Configuration ========================= */
extern const struct fal_flash_dev stm32_onchip_flash_16k;
extern const struct fal_flash_dev stm32_onchip_flash_64k;
extern const struct fal_flash_dev stm32_onchip_flash_128k;
extern struct fal_flash_dev nor_flash0;

/* flash device table */
#if 1
#define FAL_FLASH_DEV_TABLE                                          \
{                                                                    \
    &stm32_onchip_flash_128k,                                        \
    &nor_flash0,                                                     \
}
#else
#define FAL_FLASH_DEV_TABLE                                          \
{                                                                    \
    &stm32_onchip_flash_16k,                                         \
    &stm32_onchip_flash_64k,                                         \
    &stm32_onchip_flash_128k,                                        \
    &nor_flash0,                                                     \
}
#endif
/* ====================== Partition Configuration ========================== */
#ifdef FAL_PART_HAS_TABLE_CFG
/* partition table */
#define FAL_PART_TABLE                                                                                      \
{                                                                                                           \
    {FAL_PART_MAGIC_WORD,             "bl",           "onchip_flash_128k",            0,     128*1024,  0}, \
    {FAL_PART_MAGIC_WORD,            "app",           "onchip_flash_128k",     128*1024,     384*1024,  0}, \
    {FAL_PART_MAGIC_WROD,  PARAS_PART_NAME,  FAL_USING_NOR_FLASH_DEV_NAME,            0,  1*1024*1024,  0}, \
    {FAL_PART_MAGIC_WROD,UPGRADE_PART_NAME,  FAL_USING_NOR_FLASH_DEV_NAME,  1*1024*1024,  1*1024*1024,  0}, \
    {FAL_PART_MAGIC_WROD,FACTORY_PART_NAME,  FAL_USING_NOR_FLASH_DEV_NAME,  2*1024*1024,  1*1024*1024,  0}, \
    {FAL_PART_MAGIC_WROD,         "system",  FAL_USING_NOR_FLASH_DEV_NAME,  3*1024*1024,  1*1024*1024,  0}, \
    {FAL_PART_MAGIC_WROD,   FILE_PART_NAME,  FAL_USING_NOR_FLASH_DEV_NAME,  4*1024*1024,124*1024*1024,  0}, \
}

#endif /* FAL_PART_HAS_TABLE_CFG */

#endif /* _FAL_CFG_H_ */
