/*
 * Copyright (c) 2006-2021, RT-Thread Development Team
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Change Logs:
 * Date           Author       Notes
 * 2020-02-23     Malongwei    first version
 */

#include <rtthread.h>
#include <rtdevice.h>
#include <board.h>

#ifdef BSP_USING_SRAM
#include "drv_sram.h"

#ifdef BSP_SRAM_PVD_RESET
#include <rthw.h>

/* Once VDD has crossed the threshold, even a recovered supply cannot
 * guarantee that the scheduler's external SRAM state is still valid. */
void PVD_IRQHandler(void)
{
    /* Do not acknowledge and return, log, or enter the RTOS here. */
    __disable_irq();
    NVIC_SystemReset();
}

static void sram_arm_voltage_reset(void)
{
    PWR_PVDTypeDef pvd = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    HAL_NVIC_DisableIRQ(PVD_IRQn);
    pvd.PVDLevel = PWR_PVDLEVEL_6;
    /* PVDO rises when VDD falls. Own EXTI16 before registering the heap. */
    pvd.Mode = PWR_PVD_MODE_IT_RISING;
    HAL_PWR_ConfigPVD(&pvd);
    __HAL_PWR_PVD_EXTI_CLEAR_FLAG();
    HAL_NVIC_ClearPendingIRQ(PVD_IRQn);
    HAL_NVIC_SetPriority(PVD_IRQn, 0, 0);
    HAL_PWR_EnablePVD();
    rt_hw_us_delay(100);
    HAL_NVIC_EnableIRQ(PVD_IRQn);

    /* A low level at startup may not produce a new edge. */
    if (PWR->CSR & PWR_CSR_PVDO)
        NVIC_SystemReset();
}
#endif

//#define DRV_DEBUG

#ifdef RT_USING_MEMHEAP_AS_HEAP
static struct rt_memheap system_heap;
#if defined(RT_USING_MEMHEAP_AUTO_BINDING) && BSP_SRAM_HEAP_RESERVE > 0
static rt_bool_t sram_ready;
#ifdef __ARMCC_VERSION
#define __real__memheap_alloc $Super$$_memheap_alloc
#define __wrap__memheap_alloc $Sub$$_memheap_alloc
#endif
void *__real__memheap_alloc(struct rt_memheap *heap, rt_size_t size);

/* Called under the system allocator lock. Leave split/alignment slack.
 * The original allocator retains fallback and in-place realloc semantics. */
void *__wrap__memheap_alloc(struct rt_memheap *heap, rt_size_t size)
{
    const rt_size_t margin = BSP_SRAM_HEAP_RESERVE + RT_ALIGN(sizeof(struct rt_memheap_item), RT_ALIGN_SIZE)
                           + 2 * RT_ALIGN(12, RT_ALIGN_SIZE) + RT_ALIGN_SIZE;
    if (sram_ready && heap != &system_heap &&
        (heap->available_size <= margin || size > heap->available_size - margin))
    {
        void *ptr = rt_memheap_alloc(&system_heap, size);
        if (ptr)
            return ptr;
    }
    return __real__memheap_alloc(heap, size);
}
#endif
#endif

static SRAM_HandleTypeDef hsram;

static int rt_hw_sram_init(void) {
    int result = RT_EOK;

    FSMC_NORSRAM_TimingTypeDef Timing = {0};

#ifdef BSP_SRAM_PVD_RESET
    sram_arm_voltage_reset();
#endif

    /** Perform the SRAM2 memory initialization sequence
    */
    hsram.Instance = FSMC_NORSRAM_DEVICE;
    hsram.Extended = FSMC_NORSRAM_EXTENDED_DEVICE;
    /* hsram.Init */
    hsram.Init.NSBank = FSMC_NORSRAM_BANK3;
    hsram.Init.DataAddressMux = FSMC_DATA_ADDRESS_MUX_DISABLE;
    hsram.Init.MemoryType = FSMC_MEMORY_TYPE_SRAM;
#if SRAM_DATA_WIDTH == 8
    hsram.Init.MemoryDataWidth = FSMC_NORSRAM_MEM_BUS_WIDTH_8;
#elif SRAM_DATA_WIDTH == 16
    hsram.Init.MemoryDataWidth = FSMC_NORSRAM_MEM_BUS_WIDTH_16;
#else
    hsram.Init.MemoryDataWidth = FSMC_NORSRAM_MEM_BUS_WIDTH_32;
#endif
    hsram.Init.BurstAccessMode = FSMC_BURST_ACCESS_MODE_DISABLE;
    hsram.Init.WaitSignalPolarity = FSMC_WAIT_SIGNAL_POLARITY_LOW;
    hsram.Init.WrapMode = FSMC_WRAP_MODE_DISABLE;
    hsram.Init.WaitSignalActive = FSMC_WAIT_TIMING_BEFORE_WS;
    hsram.Init.WriteOperation = FSMC_WRITE_OPERATION_ENABLE;
    hsram.Init.WaitSignal = FSMC_WAIT_SIGNAL_DISABLE;
    hsram.Init.ExtendedMode = FSMC_EXTENDED_MODE_DISABLE;
    hsram.Init.AsynchronousWait = FSMC_ASYNCHRONOUS_WAIT_DISABLE;
    hsram.Init.WriteBurst = FSMC_WRITE_BURST_DISABLE;
    hsram.Init.PageSize = FSMC_PAGE_SIZE_NONE;


    /* Timing */
    Timing.AddressSetupTime = 0;
    Timing.AddressHoldTime = 0;
    Timing.DataSetupTime = 8;
    Timing.BusTurnAroundDuration = 0;
    Timing.CLKDivision = 0;
    Timing.DataLatency = 0;
    Timing.AccessMode = FSMC_ACCESS_MODE_A;
    /* ExtTiming */

    if (HAL_SRAM_Init(&hsram, &Timing, &Timing) != HAL_OK)
    {
        rt_kprintf("SRAM init failed!");
        result = -RT_ERROR;
    }
    else
    {
        rt_kprintf("sram init success, mapped at 0x%X, size is %d bytes, data width is %d.\n", SRAM_BANK_ADDR, SRAM_SIZE, SRAM_DATA_WIDTH);
#ifdef RT_USING_MEMHEAP_AS_HEAP
        /* If RT_USING_MEMHEAP_AS_HEAP is enabled, SRAM is initialized to the heap */
        result = rt_memheap_init(&system_heap, "sram", (void *)SRAM_BANK_ADDR, SRAM_SIZE);
#if defined(RT_USING_MEMHEAP_AUTO_BINDING) && BSP_SRAM_HEAP_RESERVE > 0
        sram_ready = result == RT_EOK;
#endif
#endif
    }

    return result;
}
INIT_PREV_EXPORT(rt_hw_sram_init);

#ifdef DRV_DEBUG
#ifdef FINSH_USING_MSH
static int sram_test(void)
{
    int i = 0;
    char *ptr_t;
    for(i=0; i<5; i++)
    {
        ptr_t = rt_malloc(1024);
        if(ptr_t != RT_NULL)
            rt_kprintf("ptr_t: %p", ptr_t);
    }
    return RT_EOK;  
}
MSH_CMD_EXPORT(sram_test, sram test);
#endif /* FINSH_USING_MSH */
#endif /* DRV_DEBUG */
#endif /* BSP_USING_SRAM */
