#include <assert.h>
#include <stdint.h>
#include <stddef.h>

typedef uint32_t rt_tick_t;
typedef uint8_t rt_uint8_t;
typedef int rt_bool_t, rt_err_t, HCD_URBStateTypeDef;
typedef void *uhcd_t;
enum { RT_WAITING_FOREVER = -1, RT_FALSE, RT_TRUE, RT_EOK = 0 };
enum { EP_TYPE_CTRL, EP_TYPE_BULK, USB_EP_ATTR_INT };
enum { HC_IDLE, HC_XFRC, HC_HALTED, HC_NAK, HC_STALL, HC_XACTERR, HC_DATATGLERR };
enum { URB_IDLE, URB_NOTREADY, URB_DONE, URB_ERROR };
enum { UPIPE_STATUS_OK, UPIPE_STATUS_ERROR, UPIPE_STATUS_STALL };
typedef struct { uint32_t GINTSTS, GINTMSK; } USB_OTG_GlobalTypeDef;
typedef struct {
    USB_OTG_GlobalTypeDef *Instance;
    void *pData;
    struct { uint32_t Host_channels; } Init;
    struct {
        int state, urb_state, ep_type, ep_is_in, xfer_len;
        uint8_t dev_addr, data_pid;
        uint32_t ErrCnt;
        void *xfer_buff;
    } hc[1];
} HCD_HandleTypeDef;
typedef struct pipe_stub {
    int status, pipe_index;
    struct { int bEndpointAddress, bmAttributes, bInterval; } ep;
    void (*callback)(struct pipe_stub *);
} *upipe_t;

static USB_OTG_GlobalTypeDef usb_global;
static HCD_HandleTypeDef stm32_hhcd_fs = { .Instance = &usb_global, .Init = { 1 } };
static struct { uint32_t HCCHAR, HCINTMSK, HCINT; } channel = {0, 1, 0};
static int first_reset, connect_status, resets, notified, irq = 1, halts, inits;
static int skip_initial_bot_reset, skip_bot_reset_status;
static uint32_t last_submit_hcint;
static int hal_irq_calls, hal_irq_mode;
static int submits, waits[10], naks, urb, stuck, timeout, retry_live;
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
#define rt_interrupt_enter() ((void)0)
#define rt_interrupt_leave() ((void)0)
#define NVIC_GetEnableIRQ(n) irq
#define NVIC_EnableIRQ(n) (irq = 1)
#define NVIC_DisableIRQ(n) (irq = 0)
#define USB_OTG_HCCHAR_EPDIR (1U << 15)
#define USB_OTG_HCCHAR_CHENA (1U << 31)
#define USBH_PID_SETUP 0U
#define USBH_PID_DATA  1U
#define USB_OTG_HCINT_CHH (1U << 1)
#define USB_OTG_HCINTMSK_CHHM (1U << 1)
#define USB_OTG_HCINT_NAK (1U << 4)
#define HC_PID_DATA0 0U
#define HC_PID_SETUP 3U
#define USBx_HC(ch) ((void)USBx_BASE, &channel)
enum { HAL_IRQ_NONE = 0, HAL_IRQ_IN_NAK, HAL_IRQ_OUT_XACTERR, HAL_IRQ_CHH, HAL_IRQ_XFRC_CHH };
void HAL_HCD_HC_NotifyURBChange_Callback(HCD_HandleTypeDef *hhcd, uint8_t chnum, HCD_URBStateTypeDef urb_state);
static void mock_hal_irq_handler(HCD_HandleTypeDef *hhcd)
{
    ++hal_irq_calls;
    if (hal_irq_mode == HAL_IRQ_IN_NAK) {
        hhcd->hc[0].state = HC_NAK;
        channel.HCCHAR &= ~USB_OTG_HCCHAR_CHENA;
    } else if (hal_irq_mode == HAL_IRQ_OUT_XACTERR) {
        hhcd->hc[0].state = HC_XACTERR;
        channel.HCCHAR &= ~USB_OTG_HCCHAR_CHENA;
    } else if (hal_irq_mode == HAL_IRQ_CHH) {
        /* Simulate unmodified STM32F4 HAL v1.7.13 else if (CHH) branch. */
        if (hhcd->hc[0].state == HC_NAK ||
            hhcd->hc[0].state == HC_XACTERR ||
            hhcd->hc[0].state == HC_DATATGLERR) {
            hhcd->hc[0].urb_state = URB_NOTREADY;
            channel.HCCHAR |= USB_OTG_HCCHAR_CHENA;
        }
        HAL_HCD_HC_NotifyURBChange_Callback(hhcd, 0, hhcd->hc[0].urb_state);
    } else if (hal_irq_mode == HAL_IRQ_XFRC_CHH) {
        hhcd->hc[0].state = HC_XFRC;
        hhcd->hc[0].urb_state = URB_DONE;
        HAL_HCD_HC_NotifyURBChange_Callback(hhcd, 0, hhcd->hc[0].urb_state);
    }
}
#define HAL_HCD_IRQHandler(h) mock_hal_irq_handler(h)
#define HAL_HCD_HC_GetState(h, ch) ((h)->hc[ch].state)
#define HAL_HCD_HC_GetURBState(h, ch) urb
#define HAL_HCD_HC_GetXferCount(h, ch) 3
#define HAL_HCD_HC_SubmitRequest(h, ch, dir, type, token, buf, len, ping) do { \
    last_submit_hcint = channel.HCINT; \
    (h)->hc[ch].xfer_buff = (buf); (h)->hc[ch].xfer_len = (len); \
    channel.HCCHAR = USB_OTG_HCCHAR_CHENA | ((dir) ? USB_OTG_HCCHAR_EPDIR : 0U); \
} while (0)
#define HAL_HCD_HC_Halt(h, ch) do { \
    assert(!irq && !(h)->hc[ch].xfer_buff && !(h)->hc[ch].xfer_len); \
    ++halts; channel.HCCHAR = stuck ? USB_OTG_HCCHAR_CHENA : 0U; \
} while (0)
#define HAL_HCD_HC_Init(...) do { assert(!irq && !channel.HCCHAR); ++inits; } while (0)

static int wait_for_completion(int budget)
{
    assert(submits < 10 && budget > 0);
    waits[submits++] = budget;
    if (timeout) return -1;
    channel.HCCHAR = retry_live ? USB_OTG_HCCHAR_CHENA : 0U;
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

static void reset_irq_state(int type, int state, int ep_is_in)
{
    stm32_hhcd_fs.hc[0].ep_type = type;
    stm32_hhcd_fs.hc[0].state = state;
    stm32_hhcd_fs.hc[0].urb_state = URB_IDLE;
    stm32_hhcd_fs.hc[0].ep_is_in = ep_is_in;
    stm32_hhcd_fs.hc[0].dev_addr = 1U;
    stm32_hhcd_fs.hc[0].data_pid = HC_PID_DATA0;
    stm32_hhcd_fs.hc[0].ErrCnt = 0U;
    channel.HCCHAR = ep_is_in ? USB_OTG_HCCHAR_EPDIR : 0U;
    channel.HCINTMSK = 1U;
    channel.HCINT = 0U;
    hal_irq_calls = 0;
    hal_irq_mode = HAL_IRQ_NONE;
}

int main(void)
{
    struct pipe_stub pipe = {0};
    char buffer[8] = {0};
    HCD_HandleTypeDef *h = &stm32_hhcd_fs;
    assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 4) == -1);
    assert(pipe.status == UPIPE_STATUS_ERROR && !submits);
    HAL_HCD_Connect_Callback(h);
    drv_reset_port(1);
    assert(resets == 2);
    drv_reset_port(1);
    assert(resets == 3);
    notified = 0;
    HAL_HCD_Disconnect_Callback(h);
    assert(notified == 1);
    HAL_HCD_Connect_Callback(h);
    drv_reset_port(1);
    assert(resets == 5);

    for (int type = EP_TYPE_CTRL; type <= EP_TYPE_BULK; ++type) {
        h->hc[0].ep_type = pipe.ep.bmAttributes = type;
        h->hc[0].state = HC_NAK;
        h->hc[0].ep_is_in = 1;
        notified = 0;
        HAL_HCD_HC_NotifyURBChange_Callback(h, 0, URB_NOTREADY);
        assert(notified == 1);
        h->hc[0].ep_is_in = 0;
        HAL_HCD_HC_NotifyURBChange_Callback(h, 0, URB_NOTREADY);
        assert(notified == 2);
        h->hc[0].state = HC_XACTERR;
        HAL_HCD_HC_NotifyURBChange_Callback(h, 0, URB_NOTREADY);
        assert(notified == 2);
        h->hc[0].ep_is_in = 1;
        h->hc[0].state = HC_DATATGLERR;
        HAL_HCD_HC_NotifyURBChange_Callback(h, 0, URB_NOTREADY);
        assert(notified == 2);

        /* IRQ 1: stock HAL handles NAK -> sets HC_NAK & halts channel.
         * OTG_FS_IRQHandler converts CTRL/BULK IN to HC_HALTED/URB_NOTREADY. */
        reset_irq_state(type, HC_IDLE, 1);
        hal_irq_mode = HAL_IRQ_IN_NAK;
        channel.HCCHAR |= USB_OTG_HCCHAR_CHENA;
        OTG_FS_IRQHandler();
        assert(hal_irq_calls == 1 && notified == 2);
        assert(h->hc[0].state == HC_HALTED && h->hc[0].urb_state == URB_NOTREADY);
        assert(!(channel.HCCHAR & USB_OTG_HCCHAR_CHENA));

        /* IRQ 2: RXFLVL pops CH_HALTED -> CHH runs inside stock HAL.
         * Because state is HC_HALTED (not HC_NAK), CHENA is NOT reactivated,
         * stale HCINT.NAK is cleared (w1c), and urb_completion is signaled once. */
        channel.HCINT = USB_OTG_HCINT_NAK;
        hal_irq_mode = HAL_IRQ_CHH;
        OTG_FS_IRQHandler();
        assert(hal_irq_calls == 2 && notified == 3);
        assert(!(channel.HCCHAR & USB_OTG_HCCHAR_CHENA));
        assert(channel.HCINT == USB_OTG_HCINT_NAK);
        assert(h->hc[0].state == HC_HALTED && h->hc[0].urb_state == URB_NOTREADY);

        /* In-flight XFRC overrides HC_HALTED/URB_NOTREADY cleanly. */
        reset_irq_state(type, HC_IDLE, 1);
        hal_irq_mode = HAL_IRQ_IN_NAK;
        OTG_FS_IRQHandler();
        assert(h->hc[0].state == HC_HALTED && h->hc[0].urb_state == URB_NOTREADY);
        hal_irq_mode = HAL_IRQ_XFRC_CHH;
        OTG_FS_IRQHandler();
        assert(h->hc[0].state == HC_XFRC && h->hc[0].urb_state == URB_DONE);
        assert(notified == 4);

        /* OUT HC_NAK is left untouched. */
        reset_irq_state(type, HC_IDLE, 0);
        hal_irq_mode = HAL_IRQ_IN_NAK;
        OTG_FS_IRQHandler();
        assert(h->hc[0].state == HC_NAK && h->hc[0].urb_state == URB_IDLE);
        assert(notified == 4);

        /* A halted IN NAK consumes one tick before the driver resubmits. */
        channel.HCCHAR = 0;
        channel.HCINTMSK = 1;
        pipe.ep.bEndpointAddress = 0x81;
        submits = 0;
        naks = 1;
        assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 4) == 3);
        assert(submits == 2 && waits[0] == 4 && waits[1] == 3);
        assert(pipe.status == UPIPE_STATUS_OK && !halts);
        pipe.ep.bEndpointAddress = 0;
        h->hc[0].ep_is_in = 0;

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

    /* OUT HC_XACTERR on non-zero address: cap at 3 errors, never reactivate CHENA. */
    reset_irq_state(EP_TYPE_BULK, HC_IDLE, 0);
    notified = 0;
    for (int i = 1; i <= 3; ++i) {
        hal_irq_mode = HAL_IRQ_OUT_XACTERR;
        channel.HCCHAR = USB_OTG_HCCHAR_CHENA;
        OTG_FS_IRQHandler();
        assert(h->hc[0].state == HC_HALTED);
        if (i < 3) {
            assert(h->hc[0].ErrCnt == (uint32_t)i && h->hc[0].urb_state == URB_NOTREADY);
        } else {
            assert(h->hc[0].ErrCnt == 0U && h->hc[0].urb_state == URB_ERROR);
        }
        hal_irq_mode = HAL_IRQ_CHH;
        OTG_FS_IRQHandler();
        assert(!(channel.HCCHAR & USB_OTG_HCCHAR_CHENA));
        assert(notified == i);
    }

    /* OUT HC_XACTERR on initial address-0 SETUP: keep retrying cleanly within timeout. */
    reset_irq_state(EP_TYPE_CTRL, HC_IDLE, 0);
    h->hc[0].dev_addr = 0U;
    h->hc[0].data_pid = HC_PID_SETUP;
    notified = 0;
    for (int i = 1; i <= 4; ++i) {
        hal_irq_mode = HAL_IRQ_OUT_XACTERR;
        channel.HCCHAR = USB_OTG_HCCHAR_CHENA;
        OTG_FS_IRQHandler();
        assert(h->hc[0].state == HC_HALTED && h->hc[0].urb_state == URB_NOTREADY);
        assert(h->hc[0].ErrCnt == 0U);
        hal_irq_mode = HAL_IRQ_CHH;
        OTG_FS_IRQHandler();
        assert(!(channel.HCCHAR & USB_OTG_HCCHAR_CHENA));
        assert(notified == i);
    }

    /* drv_pipe_xfer clears stale ErrCnt on entry. */
    h->hc[0].ErrCnt = 2U;
    submits = 0;
    naks = 0;
    channel.HCCHAR = 0;
    channel.HCINTMSK = 1;
    h->hc[0].ep_type = pipe.ep.bmAttributes = EP_TYPE_CTRL;
    pipe.ep.bEndpointAddress = 0;
    assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 4) == 8);
    assert(h->hc[0].ErrCnt == 0U);
    naks = 1;

    reset_irq_state(USB_EP_ATTR_INT, HC_IDLE, 1);
    notified = 0;
    hal_irq_mode = HAL_IRQ_IN_NAK;
    OTG_FS_IRQHandler();
    assert(notified == 0 && h->hc[0].state == HC_NAK);

    submits = 0;
    channel.HCCHAR = 0;
    channel.HCINTMSK = 1;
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

    /* If CHENA is still live on retry, abort_channel halts and re-inits before resubmit. */
    channel.HCINTMSK = 1;
    stuck = 0;
    timeout = 0;
    retry_live = 1;
    submits = 0;
    naks = 1;
    halts = 0;
    inits = 0;
    h->hc[0].ep_type = pipe.ep.bmAttributes = EP_TYPE_BULK;
    pipe.ep.bEndpointAddress = 0x81;
    assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 10) == 3);
    assert(halts == 1 && inits == 1 && submits == 2 && pipe.status == UPIPE_STATUS_OK);

    /* If CHENA refuses to stop during retry, quarantine and fail immediately. */
    stuck = 1;
    submits = 0;
    naks = 1;
    halts = 0;
    inits = 0;
    assert(drv_pipe_xfer(&pipe, 0, buffer, 8, 10) == -1);
    assert(halts == 1 && inits == 0 && submits == 1 && !channel.HCINTMSK);
    assert(pipe.status == UPIPE_STATUS_ERROR);

    /* 1. OTG_FS_IRQHandler clears masked stale HCINT.CHH, preserves unmasked CHH. */
    reset_irq_state(EP_TYPE_BULK, HC_IDLE, 1);
    channel.HCINTMSK = 1U; /* CHHM masked */
    channel.HCINT = USB_OTG_HCINT_CHH | USB_OTG_HCINT_NAK;
    OTG_FS_IRQHandler();
    assert(channel.HCINT == USB_OTG_HCINT_CHH); /* w1c write of CHH performed */

    reset_irq_state(EP_TYPE_BULK, HC_IDLE, 1);
    channel.HCINTMSK = USB_OTG_HCINTMSK_CHHM; /* CHHM unmasked */
    channel.HCINT = USB_OTG_HCINT_CHH | USB_OTG_HCINT_NAK;
    OTG_FS_IRQHandler();
    assert(channel.HCINT == (USB_OTG_HCINT_CHH | USB_OTG_HCINT_NAK));

    /* 2. drv_pipe_xfer clears HCINT (0xFFFFFFFFU) before SubmitRequest. */
    stuck = 0;
    timeout = 0;
    retry_live = 0;
    naks = 0;
    submits = 0;
    last_submit_hcint = 0U;
    channel.HCINTMSK = 1U;
    channel.HCINT = USB_OTG_HCINT_CHH;
    h->hc[0].ep_type = pipe.ep.bmAttributes = EP_TYPE_CTRL;
    pipe.ep.bEndpointAddress = 0x00;
    assert(drv_pipe_xfer(&pipe, USBH_PID_DATA, buffer, 8, 10) == 8);
    assert(last_submit_hcint == 0xFFFFFFFFU);

    /* 3. Successful SET_CONFIGURATION(1) arms skip_initial_bot_reset; immediate
     * attach-time 0x21 0xFF SETUP + EP0-IN ZLP are suppressed; next 0x21 0xFF passes. */
    uint8_t set_cfg[8] = { 0x00, 0x09, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 };
    uint8_t bot_rst[8] = { 0x21, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    submits = 0;
    naks = 0;
    timeout = 0;
    pipe.ep.bEndpointAddress = 0x00;
    pipe.ep.bmAttributes = EP_TYPE_CTRL;
    assert(drv_pipe_xfer(&pipe, USBH_PID_SETUP, set_cfg, 8, 10) == 8);
    assert(submits == 1 && skip_initial_bot_reset && !skip_bot_reset_status);
    assert(drv_pipe_xfer(&pipe, USBH_PID_SETUP, bot_rst, 8, 10) == 8);
    assert(submits == 1 && !skip_initial_bot_reset && skip_bot_reset_status);
    assert(pipe.status == UPIPE_STATUS_OK);
    pipe.ep.bEndpointAddress = 0x80;
    assert(drv_pipe_xfer(&pipe, USBH_PID_DATA, RT_NULL, 0, 10) == 0);
    assert(submits == 1 && !skip_bot_reset_status && pipe.status == UPIPE_STATUS_OK);
    /* Subsequent recovery 0x21 0xFF passes through to hardware. */
    pipe.ep.bEndpointAddress = 0x00;
    assert(drv_pipe_xfer(&pipe, USBH_PID_SETUP, bot_rst, 8, 10) == 8);
    assert(submits == 2);

    /* 4. Non-EP0 bulk transfer disarms skip_initial_bot_reset. */
    submits = 0;
    assert(drv_pipe_xfer(&pipe, USBH_PID_SETUP, set_cfg, 8, 10) == 8);
    assert(submits == 1 && skip_initial_bot_reset);
    pipe.ep.bEndpointAddress = 0x81;
    pipe.ep.bmAttributes = EP_TYPE_BULK;
    assert(drv_pipe_xfer(&pipe, USBH_PID_DATA, buffer, 8, 10) == 3);
    assert(submits == 2 && !skip_initial_bot_reset);
    pipe.ep.bEndpointAddress = 0x00;
    pipe.ep.bmAttributes = EP_TYPE_CTRL;
    assert(drv_pipe_xfer(&pipe, USBH_PID_SETUP, bot_rst, 8, 10) == 8);
    assert(submits == 3);

    /* 5. Failed SET_CONFIGURATION(1) (timeout) does NOT arm skip_initial_bot_reset. */
    submits = 0;
    timeout = 1;
    skip_initial_bot_reset = 0;
    skip_bot_reset_status = 0;
    halts = 0;
    inits = 0;
    assert(drv_pipe_xfer(&pipe, USBH_PID_SETUP, set_cfg, 8, 10) == -1);
    assert(!skip_initial_bot_reset && !skip_bot_reset_status);
    timeout = 0;

    /* 6. Disconnect and drv_reset_port clear both flags; 0x21 0xFF while disconnected fails. */
    skip_initial_bot_reset = 1;
    skip_bot_reset_status = 1;
    drv_reset_port(1);
    assert(!skip_initial_bot_reset && !skip_bot_reset_status);
    skip_initial_bot_reset = 1;
    skip_bot_reset_status = 1;
    HAL_HCD_Disconnect_Callback(h);
    assert(!skip_initial_bot_reset && !skip_bot_reset_status);
    assert(drv_pipe_xfer(&pipe, USBH_PID_SETUP, bot_rst, 8, 10) == -1);
    assert(pipe.status == UPIPE_STATUS_ERROR);
    HAL_HCD_Connect_Callback(h);

    /* 7. Unexpected SETUP while skip_bot_reset_status is set clears it and submits normally. */
    uint8_t get_desc[8] = { 0x80, 0x06, 0x00, 0x01, 0x00, 0x00, 0x12, 0x00 };
    skip_initial_bot_reset = 0;
    skip_bot_reset_status = 1;
    submits = 0;
    naks = 0;
    channel.HCINTMSK = 1U;
    pipe.ep.bEndpointAddress = 0x00;
    pipe.ep.bmAttributes = EP_TYPE_CTRL;
    assert(drv_pipe_xfer(&pipe, USBH_PID_SETUP, get_desc, 8, 10) == 8);
    assert(submits == 1 && !skip_bot_reset_status);
}
