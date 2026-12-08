// SPDX-License-Identifier: GPL-3.0-or-later
#include <rtthread.h>
#include <rthw.h>
#include <sys/time.h>
#include <lwip/sockets.h>
#include <lwip/inet.h>
#include "modbus_uptime_protocol.h"
#include "modbus_restart.h"

/* Defined by the existing CCU observer. */
extern uint32_t ccu_modbus_diagnostic_state(void);

#include "config.h"

#if SOFT_VERSION > UINT16_MAX
#error "SOFT_VERSION exceeds Modbus version register width"
#endif
#ifdef WIDETEMP_MODBUS_CONFIG_FULL_BENCH
#include "config_store.h"
extern ConfigStoreResult paras_config_store_load(ConfigStore *);
extern ConfigStoreResult paras_config_store_save(const ConfigStore *);
#endif

#ifdef WIDETEMP_CONFIG_PRODUCTION_CANDIDATE
#include <lwip/netif.h>
#include <lwip/tcpip.h>
#include "config_store.h"
extern ConfigStoreResult paras_production_config_read(ConfigStore *);
extern ConfigStoreResult paras_production_config_write(const ConfigStore *);
#if IP_FORWARD || LWIP_NETIF_LOOPBACK || LWIP_HAVE_LOOPIF || !LWIP_TCPIP_CORE_LOCKING
#error "Production configuration requires an isolated native maintenance stack"
#endif
#endif

#define MODBUS_PORT 502
#define MODBUS_IO_TIMEOUT_SECONDS 3

#ifdef WIDETEMP_MODBUS_BENCH
static volatile uint8_t configured_node;
static volatile uint8_t active_node;

void modbus_note_configured_node(uint8_t node)
{
    rt_base_t level = rt_hw_interrupt_disable();
    configured_node = node;
    rt_hw_interrupt_enable(level);
}

void modbus_note_active_node(uint8_t node)
{
    rt_base_t level = rt_hw_interrupt_disable();
    active_node = node;
    rt_hw_interrupt_enable(level);
}

#endif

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

#ifdef WIDETEMP_CONFIG_PRODUCTION_CANDIDATE
static bool is_maintenance_socket(int fd)
{
    /* e0 is the only driver registered in the native lwIP stack in this
     * BSP. W5500 e1 uses its own SAL socket family. Require the fixed
     * maintenance endpoint as well; never fall back to a wildcard. */
    struct sockaddr_in local = {0};
    socklen_t size = sizeof(local);
    if (lwip_getsockname(fd, (struct sockaddr *)&local, &size) != 0 ||
        size != sizeof(local) || local.sin_family != AF_INET ||
        local.sin_port != htons(MODBUS_PORT) ||
        local.sin_addr.s_addr != inet_addr(RT_LWIP_IPADDR))
        return false;

    struct netif *it;
    unsigned count = 0;
    LOCK_TCPIP_CORE();
    const struct netif *native = netif_find("e0");
    NETIF_FOREACH(it) { ++count; }
    const bool isolated = count == 1 && native && netif_is_up(native) &&
        netif_is_link_up(native) && ip4_addr_get_u32(netif_ip4_addr(native)) == local.sin_addr.s_addr;
    UNLOCK_TCPIP_CORE();
    return isolated;
}
#endif

static void serve_client(int fd, struct modbus_uptime_counters *counters)
{
    const struct timeval timeout = { MODBUS_IO_TIMEOUT_SECONDS, 0 };
    uint8_t request[MODBUS_TCP_MAX_ADU_SIZE];
    uint8_t response[MODBUS_DETECTOR_REPLY_CAPACITY];
    ModbusDetectorSnapshot detector_snapshot;
#ifdef WIDETEMP_CONFIG_PRODUCTION_CANDIDATE
    const bool maintenance = is_maintenance_socket(fd);
#endif

    if (lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0 ||
        lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) != 0)
        return;

    while (read_exact(fd, request, MODBUS_TCP_HEADER_SIZE)) {
        size_t length = modbus_uptime_request_size(request);
        size_t reply_length;
        if (length == 0 ||
            !read_exact(fd, request + MODBUS_TCP_HEADER_SIZE, length - MODBUS_TCP_HEADER_SIZE))
            return;
        {
            int restart;
            reply_length = wd_restart_reply(request, length, response, &restart);
            if (reply_length != 0) {
                if (!send_exact(fd, response, reply_length))
                    return;
                if (restart) {
                    rt_kprintf("System reset by Modbus request\n");
                    rt_thread_mdelay(100);
                    rt_hw_cpu_reset();
                    return;
                }
                continue;
            }
        }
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
#ifdef WIDETEMP_MODBUS_BENCH
            const rt_base_t level = rt_hw_interrupt_disable();
            const uint8_t configured = configured_node;
            const uint8_t active = active_node;
            rt_hw_interrupt_enable(level);
#ifdef WIDETEMP_MODBUS_CONFIG_FULL_BENCH
            reply_length = config_store_reply(request, length, paras_config_store_load, paras_config_store_save, response);
            if (reply_length != 0)
                ++counters->accepted_requests;
            else
                reply_length = modbus_config_versioned_reply(request, length, &snapshot, configured, active, NULL, SOFT_VERSION,
                    boot_version_valid ? &boot_version : RT_NULL, counters, response);
#elif defined(WIDETEMP_MODBUS_CONFIG_WRITE_BENCH)
            const uint8_t saved = paras_modbus_config_saved_node();
            reply_length = modbus_config_versioned_reply(request, length, &snapshot,
                            saved != 0 ? saved : configured, active, paras_modbus_config_store_node, SOFT_VERSION,
                            boot_version_valid ? &boot_version : RT_NULL, counters, response);
#else
            reply_length = modbus_config_versioned_reply(request, length, &snapshot, configured, active, NULL, SOFT_VERSION,
                    boot_version_valid ? &boot_version : RT_NULL, counters, response);
#endif
#else
#ifdef WIDETEMP_CONFIG_PRODUCTION_CANDIDATE
            reply_length = maintenance ? config_store_reply(request, length,
                paras_production_config_read, paras_production_config_write, response) : 0;
            if (reply_length != 0)
                ++counters->accepted_requests;
            else
#endif
                reply_length = modbus_status_versioned_reply(request, length, &snapshot, SOFT_VERSION,
                                    boot_version_valid ? &boot_version : RT_NULL, counters, response);
#endif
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
                    serve_client(client, &counters);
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
