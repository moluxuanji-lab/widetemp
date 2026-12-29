/*
 * Copyright (c) 2006-2023, RT-Thread Development Team
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Change Logs:
 * Date           Author            Notes
 * 2017-10-30     ZYH            the first version
 * 2019-12-19     tyustli           port to stm32 series
 */

#include "drv_usbh.h"
#include "board.h"

#define LOG_TAG       "drv.usb.host"
#define DBG_LVL       DBG_INFO
#include <drv_log.h>

static HCD_HandleTypeDef stm32_hhcd_fs;
static struct rt_completion urb_completion;
static volatile rt_bool_t first_reset;
static volatile rt_bool_t connect_status = RT_FALSE;
static volatile rt_bool_t skip_initial_bot_reset = RT_FALSE;
static volatile rt_bool_t skip_bot_reset_status = RT_FALSE;

void HAL_HCD_Connect_Callback(HCD_HandleTypeDef *hhcd)
{
    uhcd_t hcd = (uhcd_t)hhcd->pData;
    if (!connect_status)
    {
        first_reset = RT_TRUE;
        connect_status = RT_TRUE;
        skip_initial_bot_reset = RT_FALSE;
        skip_bot_reset_status = RT_FALSE;
        LOG_D("usb connected");
        rt_usbh_root_hub_connect_handler(hcd, OTG_FS_PORT, RT_FALSE);
    }
}

void HAL_HCD_Disconnect_Callback(HCD_HandleTypeDef *hhcd)
{
    uhcd_t hcd = (uhcd_t)hhcd->pData;
    if (connect_status)
    {
        connect_status = RT_FALSE;
        skip_initial_bot_reset = RT_FALSE;
        skip_bot_reset_status = RT_FALSE;
        rt_completion_done(&urb_completion);
        LOG_D("usb disconnnect");
        rt_usbh_root_hub_disconnect_handler(hcd, OTG_FS_PORT);
    }
}

void HAL_HCD_HC_NotifyURBChange_Callback(HCD_HandleTypeDef *hhcd, uint8_t chnum, HCD_URBStateTypeDef urb_state)
{
    /* HAL reactivates transaction and toggle errors itself. Do not resubmit a live channel. */
    if (urb_state == URB_NOTREADY)
    {
        if (hhcd->hc[chnum].state == HC_XACTERR || hhcd->hc[chnum].state == HC_DATATGLERR)
            return;
        /* Clear any stale NAK latched while the IN channel was halting. */
        if (hhcd->hc[chnum].ep_is_in && hhcd->hc[chnum].state == HC_HALTED)
        {
            uintptr_t USBx_BASE = (uintptr_t)hhcd->Instance;
            USBx_HC(chnum)->HCINT = USB_OTG_HCINT_NAK;
        }
    }

    rt_completion_done(&urb_completion);
}

void OTG_FS_IRQHandler(void)
{
    rt_interrupt_enter();
    HAL_HCD_IRQHandler(&stm32_hhcd_fs);
    /* Stock STM32F4 HAL v1.7.13 in slave mode (dma_enable == 0) writes raw
     * HCCHAR |= CHENA on CHH in two broken cases:
     * 1) CTRL/BULK IN HC_NAK: causes a priority-0 NAK interrupt storm.
     * 2) OUT/SETUP HC_XACTERR/HC_DATATGLERR: re-enables CHENA with a drained
     *    Tx FIFO, deadlocking the channel until transfer timeout.
     * Convert both to HC_HALTED right after the triggering IRQ so HAL finishes
     * CHH without CHENA reactivation and drv_pipe_xfer() resubmits cleanly
     * (refilling HCTSIZ and the Tx FIFO). */
    uintptr_t USBx_BASE = (uintptr_t)stm32_hhcd_fs.Instance;
    for (uint32_t ch = 0U; ch < stm32_hhcd_fs.Init.Host_channels; ch++)
    {
        if (stm32_hhcd_fs.hc[ch].ep_is_in)
        {
            if (stm32_hhcd_fs.hc[ch].state == HC_NAK &&
                (stm32_hhcd_fs.hc[ch].ep_type == EP_TYPE_CTRL ||
                 stm32_hhcd_fs.hc[ch].ep_type == EP_TYPE_BULK))
            {
                stm32_hhcd_fs.hc[ch].state = HC_HALTED;
                stm32_hhcd_fs.hc[ch].urb_state = URB_NOTREADY;
            }
        }
        else if (stm32_hhcd_fs.hc[ch].state == HC_XACTERR ||
                 stm32_hhcd_fs.hc[ch].state == HC_DATATGLERR)
        {
            stm32_hhcd_fs.hc[ch].state = HC_HALTED;
            /* Allow slow-booting hot-plugged devices to wake up within the
             * initial address-0 SETUP timeout; cap all other OUT errors at 3. */
            if (stm32_hhcd_fs.hc[ch].dev_addr == 0U &&
                stm32_hhcd_fs.hc[ch].ep_type == EP_TYPE_CTRL &&
                stm32_hhcd_fs.hc[ch].data_pid == HC_PID_SETUP)
            {
                stm32_hhcd_fs.hc[ch].urb_state = URB_NOTREADY;
            }
            else
            {
                stm32_hhcd_fs.hc[ch].ErrCnt++;
                if (stm32_hhcd_fs.hc[ch].ErrCnt > 2U)
                {
                    stm32_hhcd_fs.hc[ch].ErrCnt = 0U;
                    stm32_hhcd_fs.hc[ch].urb_state = URB_ERROR;
                }
                else
                {
                    stm32_hhcd_fs.hc[ch].urb_state = URB_NOTREADY;
                }
            }
        }
        /* DWC2 can re-latch HCINT.CHH after CHHM is masked; stock HAL checks
         * HCINT.CHH without checking HCINTMSK.CHHM and before NAK, causing a
         * spurious URB_IDLE callback on the next IN NAK retry. */
        if (!(USBx_HC(ch)->HCINTMSK & USB_OTG_HCINTMSK_CHHM) &&
            (USBx_HC(ch)->HCINT & USB_OTG_HCINT_CHH))
        {
            USBx_HC(ch)->HCINT = USB_OTG_HCINT_CHH;
        }
    }
    rt_interrupt_leave();
}

static rt_err_t drv_reset_port(rt_uint8_t port)
{
    LOG_D("reset port");
    skip_initial_bot_reset = RT_FALSE;
    skip_bot_reset_status = RT_FALSE;
    /* Some disks keep NAKing the first descriptor after a single reset.
     * Prime the port only on attachment, before the first SETUP. */
    if (first_reset)
    {
        first_reset = RT_FALSE;
        HAL_HCD_ResetPort(&stm32_hhcd_fs);
    }
    HAL_HCD_ResetPort(&stm32_hhcd_fs);
    return RT_EOK;
}

/* A timed out IN may still be reactivated by the HAL CHH handler.
 * Keep SysTick and all non-USB interrupts running while waiting for halt. */
static void abort_channel(upipe_t pipe)
{
    uintptr_t USBx_BASE = (uintptr_t)stm32_hhcd_fs.Instance;
    rt_uint8_t ch = pipe->pipe_index;
    uint32_t enabled = NVIC_GetEnableIRQ(OTG_FS_IRQn);
    NVIC_DisableIRQ(OTG_FS_IRQn);
    stm32_hhcd_fs.hc[ch].xfer_buff = RT_NULL;
    stm32_hhcd_fs.hc[ch].xfer_len = 0;
    stm32_hhcd_fs.hc[ch].state = HC_IDLE;
    if (USBx_HC(ch)->HCCHAR & USB_OTG_HCCHAR_CHENA)
    {
        rt_tick_t start = rt_tick_get();
        HAL_HCD_HC_Halt(&stm32_hhcd_fs, ch);
        while ((USBx_HC(ch)->HCCHAR & USB_OTG_HCCHAR_CHENA) &&
               rt_tick_get() - start < 2U)
        {
            /* HAL_HCD_HC_Halt can return before the hardware stops. */
        }
    }
    if (USBx_HC(ch)->HCCHAR & USB_OTG_HCCHAR_CHENA)
    {
        /* Quarantine a stuck channel until the pipe is reopened. */
        USBx_HC(ch)->HCINTMSK = 0;
    }
    else
    {
        /* Init clears pending channel interrupts before reuse. */
        HAL_HCD_HC_Init(&stm32_hhcd_fs, ch, pipe->ep.bEndpointAddress,
                        pipe->inst->address, USB_OTG_SPEED_FULL,
                        pipe->ep.bmAttributes, pipe->ep.wMaxPacketSize);
    }
    if (enabled) NVIC_EnableIRQ(OTG_FS_IRQn);
}

static int drv_pipe_xfer(upipe_t pipe, rt_uint8_t token, void *buffer, int nbytes, int timeouts)
{
    if (!connect_status)
    {
        pipe->status = UPIPE_STATUS_ERROR;
        return -1;
    }

    /* RT-Thread udisk.c sends an unsolicited BULK_ONLY_MASS_STORAGE_RESET
     * (0xFF) right after SET_CONFIGURATION on normal attach (without paired
     * CLEAR_FEATURE(HALT)), unlike Linux/Windows/Zephyr/CherryUSB which
     * reserve 0xFF for BOT error recovery. Drives such as SanDisk 0781:5567
     * wedge their write path (STALLing WRITE_10 CSW) after an attach-time
     * 0xFF. Suppress only the single attach-time 0xFF between a successful
     * SET_CONFIGURATION(non-zero) and the first non-EP0 transfer. */
    rt_uint8_t ep_num = (rt_uint8_t)(pipe->ep.bEndpointAddress & 0x7FU);
    rt_uint8_t ep_in = (rt_uint8_t)((pipe->ep.bEndpointAddress & 0x80U) != 0U);
    rt_bool_t is_set_config = RT_FALSE;

    if (ep_num != 0U)
    {
        skip_initial_bot_reset = RT_FALSE;
        skip_bot_reset_status = RT_FALSE;
    }
    else if (pipe->ep.bmAttributes == EP_TYPE_CTRL)
    {
        if (!ep_in && token == USBH_PID_SETUP && nbytes == 8 && buffer != RT_NULL)
        {
            const rt_uint8_t *req = (const rt_uint8_t *)buffer;
            skip_bot_reset_status = RT_FALSE;
            if (skip_initial_bot_reset &&
                req[0] == 0x21U && req[1] == 0xFFU &&
                req[2] == 0x00U && req[3] == 0x00U &&
                req[6] == 0x00U && req[7] == 0x00U)
            {
                skip_initial_bot_reset = RT_FALSE;
                skip_bot_reset_status = RT_TRUE;
                pipe->status = UPIPE_STATUS_OK;
                if (pipe->callback != RT_NULL)
                {
                    pipe->callback(pipe);
                }
                return 8;
            }
            if (req[0] == 0x00U && req[1] == 0x09U &&
                (req[2] != 0x00U || req[3] != 0x00U) &&
                req[4] == 0x00U && req[5] == 0x00U &&
                req[6] == 0x00U && req[7] == 0x00U)
            {
                is_set_config = RT_TRUE;
            }
        }
        else if (ep_in && token != USBH_PID_SETUP && nbytes == 0 && skip_bot_reset_status)
        {
            skip_bot_reset_status = RT_FALSE;
            pipe->status = UPIPE_STATUS_OK;
            if (pipe->callback != RT_NULL)
            {
                pipe->callback(pipe);
            }
            return 0;
        }
        else
        {
            skip_bot_reset_status = RT_FALSE;
        }
    }

    rt_tick_t start = rt_tick_get();
    uintptr_t USBx_BASE = (uintptr_t)stm32_hhcd_fs.Instance;
    stm32_hhcd_fs.hc[pipe->pipe_index].ErrCnt = 0U;

    while (1)
    {
        rt_tick_t elapsed = rt_tick_get() - start;
        if (!connect_status || !USBx_HC(pipe->pipe_index)->HCINTMSK ||
            (timeouts >= 0 && elapsed >= (rt_tick_t)timeouts))
        {
            pipe->status = UPIPE_STATUS_ERROR;
            return -1;
        }
        int timeout = timeouts < 0 ? RT_WAITING_FOREVER : timeouts - (int)elapsed;
        USBx_HC(pipe->pipe_index)->HCINT = 0xFFFFFFFFU;
        rt_completion_init(&urb_completion);
        HAL_HCD_HC_SubmitRequest(&stm32_hhcd_fs,
                                 pipe->pipe_index,
                                 (pipe->ep.bEndpointAddress & 0x80) >> 7,
                                 pipe->ep.bmAttributes,
                                 token,
                                 buffer,
                                 nbytes,
                                 0);
        rt_err_t result = rt_completion_wait(&urb_completion, timeout);
        if (result != RT_EOK || !connect_status)
        {
            abort_channel(pipe);
            pipe->status = UPIPE_STATUS_ERROR;
            return -1;
        }
        if (HAL_HCD_HC_GetState(&stm32_hhcd_fs, pipe->pipe_index) == HC_STALL)
        {
            LOG_D("stall");
            pipe->status = UPIPE_STATUS_STALL;
            if (pipe->callback != RT_NULL)
            {
                pipe->callback(pipe);
            }
            return -1;
        }
        else if (HAL_HCD_HC_GetURBState(&stm32_hhcd_fs, pipe->pipe_index) == URB_ERROR)
        {
            LOG_D("error");
            pipe->status = UPIPE_STATUS_ERROR;
            if (pipe->callback != RT_NULL)
            {
                pipe->callback(pipe);
            }
            return -1;
        }
        else if (URB_DONE == HAL_HCD_HC_GetURBState(&stm32_hhcd_fs, pipe->pipe_index))
        {
            if (is_set_config)
            {
                skip_initial_bot_reset = RT_TRUE;
            }
            LOG_D("ok");
            pipe->status = UPIPE_STATUS_OK;
            if (pipe->callback != RT_NULL)
            {
                pipe->callback(pipe);
            }
            size_t size = HAL_HCD_HC_GetXferCount(&stm32_hhcd_fs, pipe->pipe_index);
            if (pipe->ep.bEndpointAddress & 0x80)
            {
                return size;
            }
            return nbytes;
        }

        /* IN/OUT NAK arrives after halt. Interrupt IN NAK can report URB_IDLE.
         * Retry both within the same budget, including the polling interval. */
        if (USBx_HC(pipe->pipe_index)->HCCHAR & USB_OTG_HCCHAR_CHENA)
        {
            abort_channel(pipe);
            if (!USBx_HC(pipe->pipe_index)->HCINTMSK)
            {
                pipe->status = UPIPE_STATUS_ERROR;
                return -1;
            }
        }
        rt_tick_t delay = pipe->ep.bmAttributes == USB_EP_ATTR_INT ?
            rt_tick_from_millisecond(pipe->ep.bInterval) : 1;
        if (!delay) delay = 1;
        elapsed = rt_tick_get() - start;
        if (timeouts >= 0 && (elapsed >= (rt_tick_t)timeouts ||
                              delay >= (rt_tick_t)timeouts - elapsed))
        {
            pipe->status = UPIPE_STATUS_ERROR;
            return -1;
        }
        rt_thread_delay(delay);
    }
}

static rt_uint16_t pipe_index = 0;
static rt_uint8_t  drv_get_free_pipe_index(void)
{
    rt_uint8_t idx;
    for (idx = 1; idx < 16; idx++)
    {
        if (!(pipe_index & (0x01 << idx)))
        {
            pipe_index |= (0x01 << idx);
            return idx;
        }
    }
    return 0xff;
}

static void drv_free_pipe_index(rt_uint8_t index)
{
    pipe_index &= ~(0x01 << index);
}

static rt_err_t drv_open_pipe(upipe_t pipe)
{
    pipe->pipe_index = drv_get_free_pipe_index();
    HAL_HCD_HC_Init(&stm32_hhcd_fs,
                    pipe->pipe_index,
                    pipe->ep.bEndpointAddress,
                    pipe->inst->address,
                    USB_OTG_SPEED_FULL,
                    pipe->ep.bmAttributes,
                    pipe->ep.wMaxPacketSize);
    /* Set DATA0 PID token*/
    if (stm32_hhcd_fs.hc[pipe->pipe_index].ep_is_in)
    {
        stm32_hhcd_fs.hc[pipe->pipe_index].toggle_in = 0;
    }
    else
    {
        stm32_hhcd_fs.hc[pipe->pipe_index].toggle_out = 0;
    }
    return RT_EOK;
}

static rt_err_t drv_close_pipe(upipe_t pipe)
{
    HAL_HCD_HC_Halt(&stm32_hhcd_fs, pipe->pipe_index);
    drv_free_pipe_index(pipe->pipe_index);
    return RT_EOK;
}

static struct uhcd_ops _uhcd_ops =
{
    drv_reset_port,
    drv_pipe_xfer,
    drv_open_pipe,
    drv_close_pipe,
};

static rt_err_t stm32_hcd_init(rt_device_t device)
{
    HAL_StatusTypeDef state;

    HCD_HandleTypeDef *hhcd = (HCD_HandleTypeDef *)device->user_data;
    hhcd->Instance = USB_OTG_FS;
    hhcd->Init.Host_channels = 8;
    hhcd->Init.speed = HCD_SPEED_FULL;
    hhcd->Init.dma_enable = DISABLE;
    hhcd->Init.phy_itface = HCD_PHY_EMBEDDED;
    hhcd->Init.Sof_enable = DISABLE;
    state = HAL_HCD_Init(hhcd);
    if (state != HAL_OK)
    {
        return -RT_ERROR;
    }
    HAL_HCD_Start(hhcd);
#ifdef USBH_USING_CONTROLLABLE_POWER
    rt_pin_mode(USBH_POWER_PIN, PIN_MODE_OUTPUT);
    rt_pin_write(USBH_POWER_PIN, PIN_LOW);
#endif
    return RT_EOK;
}

int stm_usbh_register(void)
{
    rt_err_t res = -RT_ERROR;

    uhcd_t uhcd = (uhcd_t)rt_malloc(sizeof(struct uhcd));
    if (uhcd == RT_NULL)
    {
        rt_kprintf("uhcd malloc failed\r\n");
        return -RT_ERROR;
    }

    rt_memset((void *)uhcd, 0, sizeof(struct uhcd));

    uhcd->parent.type = RT_Device_Class_USBHost;
    uhcd->parent.init = stm32_hcd_init;
    uhcd->parent.user_data = &stm32_hhcd_fs;

    uhcd->ops = &_uhcd_ops;
    uhcd->num_ports = OTG_FS_PORT;
    stm32_hhcd_fs.pData = uhcd;

    res = rt_device_register(&uhcd->parent, "usbh", RT_DEVICE_FLAG_DEACTIVATE);
    if (res != RT_EOK)
    {
        rt_kprintf("register usb host failed res = %d\r\n", res);
        return -RT_ERROR;
    }

    rt_usb_host_init("usbh");

    return RT_EOK;
}
/* Create /usb before enumerating a pre-inserted disk. */
INIT_APP_EXPORT(stm_usbh_register);
