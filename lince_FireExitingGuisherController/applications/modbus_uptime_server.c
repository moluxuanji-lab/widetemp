// SPDX-License-Identifier: GPL-3.0-or-later
#include <rtthread.h>

#ifdef WIDETEMP_MODBUS_BENCH

#include <sys/time.h>
#include <lwip/sockets.h>
#include <lwip/inet.h>
#include "modbus_uptime_protocol.h"

/* Defined by the existing CCU observer. */
extern uint32_t ccu_modbus_diagnostic_state(void);

#include "config.h"

#if SOFT_VERSION > UINT16_MAX
#error "SOFT_VERSION exceeds Modbus version register width"
#endif

#ifdef WIDETEMP_MODBUS_RESTART_BENCH
#include <finsh.h>
#include <rthw.h>
#include "modbus_restart_bench.h"

#ifndef RT_USING_FINSH
#error "Restart bench requires the local UART console"
#endif
#if defined(PKG_NETUTILS_TELNET) || defined(PKG_USING_TELNET)
#error "Restart bench requires no network console"
#endif

static int restart_client_open;
static int restart_grant;
static rt_tick_t restart_armed_at;

static int wd_restart_arm(void)
{
    rt_base_t level = rt_hw_interrupt_disable();
    int ready = restart_client_open;
    if (ready) {
        restart_armed_at = rt_tick_get();
        restart_grant = 1;
    }
    rt_hw_interrupt_enable(level);
    rt_kprintf(ready ? "Restart armed for current bench connection for 20s\n"
                     : "Connect the isolated bench first\n");
    return ready ? 0 : -RT_ERROR;
}
MSH_CMD_EXPORT(wd_restart_arm, Arm one restart on an isolated bench over local UART);

static void restart_attach(int open)
{
    rt_base_t level = rt_hw_interrupt_disable();
    restart_grant = 0;
    restart_client_open = open;
    rt_hw_interrupt_enable(level);
}

static size_t restart_reply(const uint8_t *request, size_t len, uint8_t *response, int *restart)
{
    size_t reply;
    rt_base_t level = rt_hw_interrupt_disable();
    if (restart_grant && (rt_tick_t)(rt_tick_get() - restart_armed_at) >= 20 * RT_TICK_PER_SECOND)
        restart_grant = 0;
    reply = wd_restart_reply(request, len, restart_grant, response, restart);
    if (*restart)
        restart_grant = 0;
    rt_hw_interrupt_enable(level);
    return reply;
}

#endif

#define MODBUS_PORT 502
#define MODBUS_IO_TIMEOUT_SECONDS 3

static struct rt_timer uptime_timer;
static rt_tick_t last_tick;
static uint64_t elapsed_ticks;
static struct modbus_boot_version boot_version;
static int boot_version_valid;

/* Sample periodically even when nobody is connected, so RT-Thread tick wraps
 * do not reset the uptime. Reads and updates are atomic on this F407 BSP. */
static void uptime_sample(void *parameter)
{
    rt_base_t level;
    rt_tick_t now;
    (void)parameter;

    level = rt_hw_interrupt_disable();
    now = rt_tick_get();
    elapsed_ticks += (rt_tick_t)(now - last_tick);
    last_tick = now;
    rt_hw_interrupt_enable(level);
}

static uint32_t uptime_seconds(void)
{
    uint64_t snapshot;
    rt_base_t level = rt_hw_interrupt_disable();
    snapshot = elapsed_ticks + (rt_tick_t)(rt_tick_get() - last_tick);
    rt_hw_interrupt_enable(level);
    return (uint32_t)(snapshot / RT_TICK_PER_SECOND);
}

static int read_exact(int fd, uint8_t *buffer, size_t length)
{
    while (length > 0) {
        ssize_t count = lwip_recv(fd, buffer, length, 0);
        if (count <= 0)
            return 0;
        buffer += count;
        length -= (size_t)count;
    }
    return 1;
}

static int send_exact(int fd, const uint8_t *buffer, size_t length)
{
    while (length > 0) {
        ssize_t count = lwip_send(fd, buffer, length, 0);
        if (count <= 0)
            return 0;
        buffer += count;
        length -= (size_t)count;
    }
    return 1;
}

static void serve_client(int fd, struct modbus_uptime_counters *counters)
{
    const struct timeval timeout = { MODBUS_IO_TIMEOUT_SECONDS, 0 };
    uint8_t request[MODBUS_TCP_MAX_ADU_SIZE];
    uint8_t response[MODBUS_DETECTOR_REPLY_CAPACITY];
    ModbusDetectorSnapshot detector_snapshot;

    if (lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0 ||
        lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) != 0)
        return;

    while (read_exact(fd, request, MODBUS_TCP_HEADER_SIZE)) {
        size_t length = modbus_uptime_request_size(request);
        size_t reply_length;
        if (length == 0 ||
            !read_exact(fd, request + MODBUS_TCP_HEADER_SIZE, length - MODBUS_TCP_HEADER_SIZE))
            return;
#ifdef WIDETEMP_MODBUS_RESTART_BENCH
        {
            int restart;
            reply_length = restart_reply(request, length, response, &restart);
            if (reply_length != 0) {
                if (!send_exact(fd, response, reply_length))
                    return;
                if (restart) {
                    rt_kprintf("System reset by Modbus bench request\n");
                    rt_thread_mdelay(100);
                    rt_hw_cpu_reset();
                    return;
                }
                continue;
            }
        }
#endif
        if (modbus_detector_request(request, length)) {
            Detector_getModbusSnapshot(&detector_snapshot);
            reply_length = modbus_readonly_reply(request, length, 0, &detector_snapshot, response, sizeof(response));
            if (reply_length != 0)
                ++counters->accepted_requests;
        } else {
            const uint32_t ccu = ccu_modbus_diagnostic_state();
            const modbus_diagnostic_snapshot snapshot = {
                .status = (uint16_t)(ccu >> 16),
                .faults = (uint16_t)ccu,
                .uptime = uptime_seconds()
            };
            reply_length = modbus_status_versioned_reply(request, length, &snapshot, SOFT_VERSION,
                                boot_version_valid ? &boot_version : RT_NULL, counters, response);
        }
        if (reply_length == 0 || !send_exact(fd, response, reply_length))
            return;
        modbus_uptime_response_sent(counters, response, reply_length);
    }
}

static void modbus_run(void *parameter)
{
    struct sockaddr_in address = {0};
    /* One worker serializes requests and their responses, even across reconnects. */
    struct modbus_uptime_counters counters = {0};
    (void)parameter;
    address.sin_family = AF_INET;
    address.sin_port = htons(MODBUS_PORT);
    address.sin_addr.s_addr = inet_addr(RT_LWIP_IPADDR);

    for (;;) {
        int listener = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener >= 0) {
            if (lwip_bind(listener, (struct sockaddr *)&address, sizeof(address)) == 0 &&
                lwip_listen(listener, 1) == 0) {
                int client;
                while ((client = lwip_accept(listener, RT_NULL, RT_NULL)) >= 0) {
                    /* One bounded diagnostic socket; existing service sockets are untouched. */
#ifdef WIDETEMP_MODBUS_RESTART_BENCH
                    restart_attach(1);
#endif
                    serve_client(client, &counters);
#ifdef WIDETEMP_MODBUS_RESTART_BENCH
                    restart_attach(0);
#endif
                    lwip_close(client);
                }
            }
            lwip_close(listener);
        }
        rt_thread_mdelay(1000);
    }
}

static int modbus_uptime_start(void)
{
    rt_thread_t worker;
    boot_version_valid = modbus_read_boot_version(
        (const uint8_t *)(uintptr_t)0x08000000u, 0x00020000u, &boot_version);
    last_tick = rt_tick_get();
    elapsed_ticks = last_tick;
    rt_timer_init(&uptime_timer, "mbtime", uptime_sample, RT_NULL, RT_TICK_PER_SECOND,
                  RT_TIMER_FLAG_PERIODIC | RT_TIMER_FLAG_SOFT_TIMER);
    rt_timer_start(&uptime_timer);
    worker = rt_thread_create("mbuptime", modbus_run, RT_NULL, 2048,
                              RT_THREAD_PRIORITY_MAX - 4, 10);
    if (worker == RT_NULL) {
        rt_timer_detach(&uptime_timer);
        return -RT_ENOMEM;
    }
    return rt_thread_startup(worker);
}
INIT_APP_EXPORT(modbus_uptime_start);

#endif /* WIDETEMP_MODBUS_BENCH */
