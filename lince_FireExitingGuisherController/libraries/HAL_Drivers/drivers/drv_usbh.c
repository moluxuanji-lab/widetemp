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
#include <drv_log.h>

static HCD_HandleTypeDef stm32_hhcd_fs;
static struct rt_completion urb_completion;
static volatile rt_bool_t connect_status = RT_FALSE;
static volatile rt_bool_t enumeration_retried = RT_FALSE;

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
        enumeration_retried = RT_FALSE;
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
    rt_completion_done(&urb_completion);
}

static rt_err_t drv_reset_port(rt_uint8_t port)
{
    LOG_D("reset port");
    HAL_HCD_ResetPort(&stm32_hhcd_fs);
    return RT_EOK;
}

/* Stop the HAL from reactivating a timed-out control IN on every NAK. */
static void abort_control_pipe(upipe_t pipe)
{
    uint8_t channel = pipe->pipe_index;
    rt_base_t level = rt_hw_interrupt_disable();
    HAL_HCD_HC_Halt(&stm32_hhcd_fs, channel);
    HAL_HCD_HC_Init(&stm32_hhcd_fs, channel, pipe->ep.bEndpointAddress,
                    pipe->inst->address, USB_OTG_SPEED_FULL, EP_TYPE_CTRL,
                    pipe->ep.wMaxPacketSize);
    /* Queue one fresh enumeration per connection, only before SET_ADDRESS.
     * The hub thread owns teardown and port reset. Never replay storage I/O. */
    if (connect_status && !enumeration_retried && pipe->inst->address == 0 &&
        pipe->ep.bEndpointAddress == USB_DIR_IN)
    {
        enumeration_retried = RT_TRUE;
        rt_usbh_root_hub_connect_handler(pipe->inst->hcd, OTG_FS_PORT, RT_FALSE);
    }
    rt_hw_interrupt_enable(level);
}

static int drv_pipe_xfer(upipe_t pipe, rt_uint8_t token, void *buffer, int nbytes, int timeouts)
{
	int timeout = timeouts;
    const rt_tick_t started = rt_tick_get();
    const rt_bool_t control = pipe->ep.bmAttributes == EP_TYPE_CTRL;
    HCD_URBStateTypeDef urbstate;  
    int status = 0;
	int count = 0;    
	uint8_t direction = (pipe->ep.bEndpointAddress & 0x80) >> 7;
  
	while (1)
    {
        if (!connect_status)
		{
			pipe->status = UPIPE_STATUS_ERROR;
			return -1;
		}
        /* Completion also signals NAK. Do not restart the deadline on each wakeup. */
        if (control && timeouts > 0)
        {
            rt_tick_t elapsed = rt_tick_get() - started;
            if (elapsed >= (rt_tick_t)timeouts)
            {
                abort_control_pipe(pipe);
                pipe->status = UPIPE_STATUS_ERROR;
                return -1;
            }
            timeout = timeouts - (int)elapsed;
        }
        switch(status)
		{
		case 0:
            rt_completion_init(&urb_completion);
            HAL_HCD_HC_SubmitRequest(&stm32_hhcd_fs,
                                     pipe->pipe_index,
                                     (pipe->ep.bEndpointAddress & 0x80) >> 7,
                                     pipe->ep.bmAttributes,
                                     token,
                                     buffer,
                                     nbytes,
                                     0);
			status = 1;
		case 1:
			if(rt_completion_wait(&urb_completion, timeout) != RT_EOK)
			{
                if (control) abort_control_pipe(pipe);
                LOG_D("timeout!");
				pipe->status = UPIPE_STATUS_ERROR;
				return -1;
			}
			status = 2;
		case 2:
            rt_thread_mdelay(1);
			urbstate = HAL_HCD_HC_GetURBState(&stm32_hhcd_fs, pipe->pipe_index);    
			if(URB_DONE == urbstate)//DONE
			{
				pipe->status = UPIPE_STATUS_OK;
				if (pipe->callback != RT_NULL)//中断传输中会用到
				{
					pipe->callback(pipe);
				}                                        
				if (direction)//IN
				{
					return HAL_HCD_HC_GetXferCount(&stm32_hhcd_fs, pipe->pipe_index);
				}
				return nbytes;//OUT
			}                                    
			else if(URB_IDLE == urbstate)//IDLE
			{                                            
				if (pipe->ep.bmAttributes == USB_EP_ATTR_INT)//中断传输中返回的NAK响应在服务程序中不更新URB_STATA，才会返回IDLE
				{
					rt_thread_delay((pipe->ep.bInterval * RT_TICK_PER_SECOND / 1000) > 0 ? (pipe->ep.bInterval * RT_TICK_PER_SECOND / 1000) : 1);
					status = 0;
					continue;    
				}
				status = 1;
				continue;
			}
			else if(URB_NOTREADY == urbstate)//设备返回了NAK
			{    
				if (direction == 0) //out
				{                                        
					if ( ++count>50000 ) 
					{                                                        
						LOG_D("NAK");
						pipe->status = UPIPE_STATUS_ERROR;
						return -1;
					}         
					status = 0;//重发
				}
				else//in
				{                                                                                          
					status = 1;//继续等待
				}                                                                                     
				continue;                                            
			}
			else if(URB_NYET == urbstate)//高速设备上用
			{
				LOG_D("NYET");
				pipe->status = UPIPE_STATUS_ERROR;
				return -1;
			}
			else if(URB_ERROR == urbstate)//发送了out令牌及数据后，在规定规定时间设备没有回应，达到3次，多半是电气故障，如频率不对，线路干扰
			{                          //发送了IN令牌后，但是设备没有任何回应，则会超时。
				LOG_D("ERROR");                                         
				pipe->status = UPIPE_STATUS_ERROR;
				if (pipe->callback != RT_NULL)
				{
					pipe->callback(pipe);
				}
				return -1;
			}
			else if(URB_STALL == urbstate)//通道关闭，调试过程中很少遇到所以没有完善处理程序
			{  
				LOG_D("STALL");
				pipe->status = UPIPE_STATUS_STALL;
				if (pipe->callback != RT_NULL)
				{
					pipe->callback(pipe);
				}
				return -1;
			}
			else
			{
				LOG_D("ERR state");
				return -1;                                     
			}                            
		}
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
/* Mount the root filesystem and create /usb before enumerating a pre-inserted disk. */
INIT_APP_EXPORT(stm_usbh_register);
