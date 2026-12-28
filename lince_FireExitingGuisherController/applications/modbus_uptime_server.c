// SPDX-License-Identifier: GPL-3.0-or-later
#include <rtthread.h>
#include <rthw.h>
#include <sys/time.h>
#include <lwip/sockets.h>
#include <lwip/inet.h>
#include "modbus_uptime_protocol.h"
#include "modbus_restart.h"
#include "modbus_factory_restore.h"
#include "boot_state.h"

/* Defined by the Status active object. */
extern uint32_t status_modbus_diagnostic_state(void);

#include "config.h"

#if SW_REVISION > UINT16_MAX
#error "SW_REVISION exceeds Modbus version register width"
#endif

#include <lwip/netif.h>
#include <lwip/tcpip.h>
#include "app.h"
#include "config_store.h"
#include "paras_internal.h"

#define DBG_TAG     "modbus"
#define DBG_LVL     DBG_INFO
#include <rtdbg.h>

typedef char modbus_reply_cap_guard[
    (MODBUS_DETECTOR_REPLY_CAPACITY >= CONFIG_STORE_REPLY_CAPACITY) ? 1 : -1];
extern ConfigStoreResult paras_production_config_read(ConfigStore *);
extern ConfigStoreResult paras_production_config_write(const ConfigStore *);
#if IP_FORWARD || LWIP_NETIF_LOOPBACK || LWIP_HAVE_LOOPIF || !LWIP_TCPIP_CORE_LOCKING
#error "Production configuration requires an isolated native maintenance stack"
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

static char s_peer_ip[16] = "unknown";

static void format_peer_ip(char buf[16], const struct sockaddr_in *peer)
{
    const uint8_t *b = (const uint8_t *)&peer->sin_addr.s_addr;
    rt_snprintf(buf, 16, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

#ifdef RT_USING_ULOG
static void modbus_log_cfg_denied(const char *peer_ip)
{
    static rt_tick_t last_deny_log_tick = 0U;
    static uint8_t deny_logged_once = 0U;
    const rt_tick_t cooldown = rt_tick_from_millisecond(30000U);
    rt_tick_t now = rt_tick_get();
    if (!deny_logged_once || (now - last_deny_log_tick) >= cooldown) {
        deny_logged_once = 1U;
        last_deny_log_tick = now;
        LOG_W("cfg access denied: non-isolated socket (%s)", peer_ip);
    }
}

static void modbus_log_exc(const char *peer_ip, uint8_t fc, uint8_t code)
{
    static rt_tick_t last_exc_log_tick = 0U;
    static uint8_t exc_logged_once = 0U;
    const rt_tick_t cooldown = rt_tick_from_millisecond(30000U);
    rt_tick_t now = rt_tick_get();
    if (!exc_logged_once || (now - last_exc_log_tick) >= cooldown) {
        exc_logged_once = 1U;
        last_exc_log_tick = now;
        LOG_W("exc %s fc=0x%02X code=0x%02X", peer_ip, (unsigned)fc, (unsigned)code);
    }
}
#endif

static void serve_client(int fd, struct modbus_uptime_counters *counters)
{
    const struct timeval timeout = { MODBUS_IO_TIMEOUT_SECONDS, 0 };
    uint8_t request[MODBUS_TCP_MAX_ADU_SIZE];
    uint8_t response[MODBUS_DETECTOR_REPLY_CAPACITY];
    ModbusDetectorSnapshot detector_snapshot;
    const bool maintenance = is_maintenance_socket(fd);

    if (lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0 ||
        lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) != 0)
        return;

    while (read_exact(fd, request, MODBUS_TCP_HEADER_SIZE)) {
        size_t length = modbus_uptime_request_size(request);
        size_t reply_length;
        if (length == 0 ||
            !read_exact(fd, request + MODBUS_TCP_HEADER_SIZE, length - MODBUS_TCP_HEADER_SIZE))
            return;
        if (maintenance) {
            int restart;
            reply_length = wd_restart_reply(request, length, response, &restart);
            if (reply_length != 0) {
                ++counters->accepted_requests;
                if (restart && !paras_reserve_reboot()) {
                    response[5] = 3;
                    response[7] |= 0x80;
                    response[8] = 6;
                    reply_length = 9;
                    restart = 0;
                }
                if (!send_exact(fd, response, reply_length)) {
                    if (restart)
                        paras_cancel_reboot();
                    return;
                }
                modbus_uptime_response_sent(counters, response, reply_length);
                if (restart) {
#ifdef RT_USING_ULOG
                    LOG_W("System reset by Modbus (%s)", s_peer_ip);
                    App_setRebootReason(APP_REBOOT_MODBUS);
#else
                    rt_kprintf("System reset by Modbus request\n");
#endif
                    paras_start_reserved_reboot(100);
                    return;
                }
                continue;
            }
            int factory_restore;
            const bool factory_write = length == 12 && request[7] == 6 &&
                request[8] == (WD_FACTORY_RESTORE_REG >> 8) &&
                request[9] == (WD_FACTORY_RESTORE_REG & 0xff);
            const bool reserved = factory_write && paras_reserve_reboot();
            reply_length = wd_factory_restore_reply(request, length, response,
                reserved ? boot_state_request_factory_restore : NULL, &factory_restore);
            if (reserved && !factory_restore)
                paras_cancel_reboot();
            if (factory_write && !reserved && reply_length == 9 && response[8] == 4)
                response[8] = 6;
            if (reply_length != 0) {
                bool sent;
                ++counters->accepted_requests;
                sent = send_exact(fd, response, reply_length) != 0;
                if (sent)
                    modbus_uptime_response_sent(counters, response, reply_length);
                if (factory_restore) {
                    /* The request is already persisted; reset even if the
                     * response could not be delivered, never leave a stale flag. */
#ifdef RT_USING_ULOG
                    LOG_W("Factory restore by Modbus (%s)", s_peer_ip);
                    App_setRebootReason(APP_REBOOT_FACTORY);
#else
                    rt_kprintf("Factory firmware restore requested by Modbus\n");
#endif
                    paras_start_reserved_reboot(100);
                    return;
                }
                if (!sent)
                    return;
                continue;
            }
        }
        if (modbus_detector_request(request, length)) {
            Detector_getModbusSnapshot(&detector_snapshot);
            reply_length = modbus_readonly_reply(request, length, 0, &detector_snapshot, response, sizeof(response));
            if (reply_length != 0)
                ++counters->accepted_requests;
        } else {
            const uint32_t diag = status_modbus_diagnostic_state();
            const modbus_diagnostic_snapshot snapshot = {
                .status = (uint16_t)(diag >> 16),
                .faults = (uint16_t)diag,
                .uptime = uptime_seconds()
            };
#ifdef RT_USING_ULOG
            if (!maintenance && length >= 10 &&
                (request[7] == 3 || request[7] == 16) &&
                (((uint16_t)request[8] << 8) | request[9]) == CONFIG_STORE_FC16_FIRST) {
                modbus_log_cfg_denied(s_peer_ip);
            }
#endif
            reply_length = maintenance ? config_store_reply(request, length,
                paras_production_config_read, paras_production_config_write, response) : 0;
            if (reply_length != 0)
                ++counters->accepted_requests;
            else
                reply_length = modbus_status_versioned_reply(request, length, &snapshot, SW_REVISION,
                                    boot_version_valid ? &boot_version : RT_NULL, counters, response);
        }
        if (reply_length == 0 || !send_exact(fd, response, reply_length))
            return;
        modbus_uptime_response_sent(counters, response, reply_length);
#ifdef RT_USING_ULOG
        if (reply_length == 9 && (response[7] & 0x80U) != 0U) {
            modbus_log_exc(s_peer_ip, (uint8_t)(response[7] & 0x7FU), response[8]);
        }
#endif
    }
}

static void modbus_run(void *parameter)
{
    struct sockaddr_in address = {0};
    /* One worker serializes requests and their responses, even across reconnects. */
    struct modbus_uptime_counters counters = {0};
    rt_bool_t listen_ok = RT_FALSE;
    rt_bool_t fail_logged = RT_FALSE;
    char last_peer_ip[16];
    rt_tick_t last_sess_log_tick = 0U;
    uint8_t sess_logged_once = 0U;
    const rt_tick_t cooldown = rt_tick_from_millisecond(30000U);
    (void)parameter;
    last_peer_ip[0] = '\0';
    address.sin_family = AF_INET;
    address.sin_port = htons(MODBUS_PORT);
    address.sin_addr.s_addr = inet_addr(RT_LWIP_IPADDR);
    for (int wait_i = 0; wait_i < 250 && !App_isLogReady(); ++wait_i) {
        rt_thread_mdelay(20);
    }
    LOG_I("Modbus server start %s:%d (boot_ver=%s)",
          RT_LWIP_IPADDR, MODBUS_PORT, boot_version_valid ? "ok" : "none");

    for (;;) {
        int listener = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener >= 0) {
            if (lwip_bind(listener, (struct sockaddr *)&address, sizeof(address)) == 0 &&
                lwip_listen(listener, 1) == 0) {
                if (!listen_ok) {
                    listen_ok = RT_TRUE;
                    fail_logged = RT_FALSE;
                    LOG_I("listen %s:%d ready", RT_LWIP_IPADDR, MODBUS_PORT);
                }
                struct sockaddr_in peer;
                socklen_t peer_len;
                int client;
                for (;;) {
                    rt_memset(&peer, 0, sizeof(peer));
                    peer_len = sizeof(peer);
                    client = lwip_accept(listener, (struct sockaddr *)&peer, &peer_len);
                    if (client < 0)
                        break;
                    format_peer_ip(s_peer_ip, &peer);
                    rt_tick_t start_tick = rt_tick_get();
                    uint32_t req_before = counters.accepted_requests;
                    uint32_t exc_before = counters.exception_responses;
                    rt_bool_t log_session = RT_FALSE;
                    if (!sess_logged_once ||
                        rt_strcmp(last_peer_ip, s_peer_ip) != 0 ||
                        (start_tick - last_sess_log_tick) >= cooldown) {
                        log_session = RT_TRUE;
                        sess_logged_once = 1U;
                        last_sess_log_tick = start_tick;
                        rt_strncpy(last_peer_ip, s_peer_ip, sizeof(last_peer_ip) - 1U);
                        last_peer_ip[sizeof(last_peer_ip) - 1U] = '\0';
                        LOG_I("client %s connected", s_peer_ip);
                    }
                    /* One bounded diagnostic socket; existing service sockets are untouched. */
                    serve_client(client, &counters);
                    lwip_close(client);
                    {
                        uint32_t sess_req = counters.accepted_requests - req_before;
                        uint32_t sess_exc = counters.exception_responses - exc_before;
                        if (log_session || sess_exc > 0U) {
                            LOG_I("client %s closed (req=%lu exc=%lu)",
                                  s_peer_ip, (unsigned long)sess_req, (unsigned long)sess_exc);
                        }
                    }
                }
                listen_ok = RT_FALSE;
            }
            lwip_close(listener);
        }
        if (!fail_logged) {
            fail_logged = RT_TRUE;
            listen_ok = RT_FALSE;
            LOG_E("listen %s:%d failed", RT_LWIP_IPADDR, MODBUS_PORT);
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
    worker = rt_thread_create("mbuptime", modbus_run, RT_NULL, 3072,
                              FLASH_MODBUS_THREAD_PRIORITY, 10);
    if (worker == RT_NULL) {
        LOG_E("create mbuptime thread failed");
        rt_timer_detach(&uptime_timer);
        return -RT_ENOMEM;
    }
    return rt_thread_startup(worker);
}
INIT_APP_EXPORT(modbus_uptime_start);
