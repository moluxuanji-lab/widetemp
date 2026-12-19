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

void OTG_FS_IRQHandler(void)
{
    rt_interrupt_enter();
    HAL_HCD_IRQHandler(&stm32_hhcd_fs);
    rt_interrupt_leave();
}

void HAL_HCD_Connect_Callback(HCD_HandleTypeDef *hhcd)
{
    uhcd_t hcd = (uhcd_t)hhcd->pData;
    if (!connect_status)
    {
        first_reset = RT_TRUE;
        connect_status = RT_TRUE;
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
        LOG_D("usb disconnnect");
        rt_usbh_root_hub_disconnect_handler(hcd, OTG_FS_PORT);
    }
}

void HAL_HCD_HC_NotifyURBChange_Callback(HCD_HandleTypeDef *hhcd, uint8_t chnum, HCD_URBStateTypeDef urb_state)
{
    /* HAL reactivates these requests itself. Do not resubmit a live channel. */
    if (urb_state == URB_NOTREADY)
    {
        if (hhcd->hc[chnum].state == HC_XACTERR || hhcd->hc[chnum].state == HC_DATATGLERR)
            return;
        if (hhcd->hc[chnum].ep_is_in &&
            (hhcd->hc[chnum].ep_type == EP_TYPE_CTRL || hhcd->hc[chnum].ep_type == EP_TYPE_BULK))
            return;
    }

    rt_completion_done(&urb_completion);
}

static rt_err_t drv_reset_port(rt_uint8_t port)
{
    LOG_D("reset port");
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
    uint32_t USBx_BASE = (uint32_t)stm32_hhcd_fs.Instance;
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
    rt_tick_t start = rt_tick_get();
    uint32_t USBx_BASE = (uint32_t)stm32_hhcd_fs.Instance;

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

        /* OUT NAK arrives after halt. Interrupt IN NAK can report URB_IDLE.
         * Retry both within the same budget, including the polling interval. */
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
