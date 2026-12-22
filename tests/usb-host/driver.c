#include <assert.h>
#include <stdint.h>
#include <stddef.h>

typedef uint32_t rt_tick_t;
typedef uint8_t rt_uint8_t;
typedef int rt_err_t, HCD_URBStateTypeDef;
typedef void *uhcd_t;
enum { RT_WAITING_FOREVER = -1, RT_FALSE, RT_TRUE, RT_EOK = 0 };
enum { EP_TYPE_CTRL, EP_TYPE_BULK, USB_EP_ATTR_INT };
enum { HC_IDLE, HC_NAK, HC_STALL, HC_XACTERR, HC_DATATGLERR };
enum { URB_IDLE, URB_NOTREADY, URB_DONE, URB_ERROR };
enum { UPIPE_STATUS_OK, UPIPE_STATUS_ERROR, UPIPE_STATUS_STALL };
typedef struct {
    uint32_t Instance;
    void *pData;
    struct { int state, ep_type, ep_is_in, xfer_len; void *xfer_buff; } hc[1];
} HCD_HandleTypeDef;
typedef struct pipe_stub {
    int status, pipe_index;
    struct { int bEndpointAddress, bmAttributes, bInterval; } ep;
    void (*callback)(struct pipe_stub *);
} *upipe_t;

static HCD_HandleTypeDef stm32_hhcd_fs;
static struct { int HCCHAR, HCINTMSK; } channel = {0, 1};
static int first_reset, connect_status, resets, notified, irq = 1, halts, inits;
static int submits, waits[10], naks, urb, stuck, timeout;
static rt_tick_t now;
#define RT_NULL NULL
#define LOG_D(...) ((void)0)
#define rt_usbh_root_hub_connect_handler(h, ...) ((void)(h))
#define rt_usbh_root_hub_disconnect_handler(h, ...) ((void)(h))
#define HAL_HCD_ResetPort(h) (++resets)
#define rt_completion_done(c) (++notified)
#define rt_completion_init(c) ((void)0)
#define rt_thread_delay(t) (now += (t))
#define rt_tick_from_millisecond(t) (t)
#define rt_tick_get() (irq ? now : now++)
#define NVIC_GetEnableIRQ(n) irq
#define NVIC_EnableIRQ(n) (irq = 1)
#define NVIC_DisableIRQ(n) (irq = 0)
#define USB_OTG_HCCHAR_CHENA 1
#define USBx_HC(ch) ((void)USBx_BASE, &channel)
#define HAL_HCD_HC_GetState(h, ch) ((h)->hc[ch].state)
#define HAL_HCD_HC_GetURBState(h, ch) urb
#define HAL_HCD_HC_GetXferCount(h, ch) 3
#define HAL_HCD_HC_SubmitRequest(h, ch, dir, type, token, buf, len, ping) do { \
    (h)->hc[ch].xfer_buff = (buf); (h)->hc[ch].xfer_len = (len); \
    channel.HCCHAR = 1; \
} while (0)
#define HAL_HCD_HC_Halt(h, ch) do { \
    assert(!irq && !(h)->hc[ch].xfer_buff && !(h)->hc[ch].xfer_len); \
    ++halts; channel.HCCHAR = stuck; \
} while (0)
#define HAL_HCD_HC_Init(...) do { assert(!irq && !channel.HCCHAR); ++inits; } while (0)

static int wait_for_completion(int budget)
{
    assert(submits < 10 && budget > 0);
    waits[submits++] = budget;
    if (timeout) return -1;
    channel.HCCHAR = 0;
    if (submits <= naks) {
        urb = stm32_hhcd_fs.hc[0].ep_type == USB_EP_ATTR_INT ? URB_IDLE : URB_NOTREADY;
        stm32_hhcd_fs.hc[0].state = urb == URB_IDLE ? HC_IDLE : HC_NAK;
    } else {
        urb = URB_DONE;
        stm32_hhcd_fs.hc[0].state = HC_IDLE;
    }
    return RT_EOK;
}
#define rt_completion_wait(c, t) wait_for_completion(t)
#include "driver.inc"

int main(void)
{
    struct pipe_stub pipe = {0};
    char buffer[8];
    HCD_HandleTypeDef *h = &stm32_hhcd_fs;
    assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 4) == -1);
    assert(pipe.status == UPIPE_STATUS_ERROR && !submits);
    HAL_HCD_Connect_Callback(h);
    drv_reset_port(1);
    assert(resets == 2);
    drv_reset_port(1);
    assert(resets == 3);
    HAL_HCD_Disconnect_Callback(h);
    HAL_HCD_Connect_Callback(h);
    drv_reset_port(1);
    assert(resets == 5);

    for (int type = EP_TYPE_CTRL; type <= EP_TYPE_BULK; ++type) {
        h->hc[0].ep_type = pipe.ep.bmAttributes = type;
        h->hc[0].state = HC_NAK;
        h->hc[0].ep_is_in = 1;
        notified = 0;
        HAL_HCD_HC_NotifyURBChange_Callback(h, 0, URB_NOTREADY);
        assert(!notified);
        h->hc[0].ep_is_in = 0;
        HAL_HCD_HC_NotifyURBChange_Callback(h, 0, URB_NOTREADY);
        assert(notified == 1);
        h->hc[0].state = HC_XACTERR;
        HAL_HCD_HC_NotifyURBChange_Callback(h, 0, URB_NOTREADY);
        assert(notified == 1);

        now = UINT32_MAX - 1;
        submits = 0;
        naks = 10;
        assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 4) == -1);
        assert(pipe.status == UPIPE_STATUS_ERROR && submits == 4 && !halts);
        for (int i = 0; i < submits; ++i) assert(waits[i] == 4 - i);
        submits = 0;
        naks = 1;
        assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 4) == 8);
        assert(submits == 2 && pipe.status == UPIPE_STATUS_OK);
    }

    submits = 0;
    h->hc[0].ep_type = pipe.ep.bmAttributes = USB_EP_ATTR_INT;
    pipe.ep.bEndpointAddress = 0x81;
    pipe.ep.bInterval = 7;
    assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 10) == 3);
    assert(submits == 2 && waits[1] == 3);
    timeout = 1;
    assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 10) == -1);
    assert(irq && halts == 1 && inits == 1 && pipe.status == UPIPE_STATUS_ERROR);
    stuck = 1;
    assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 10) == -1);
    assert(irq && halts == 2 && inits == 1 && !channel.HCINTMSK);
    assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 10) == -1 && submits == 4);
}
