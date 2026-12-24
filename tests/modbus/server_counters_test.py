#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the MCU's serve_client request loop against in-memory I/O. No board or socket."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

src = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]).resolve()
app = src / "lince_FireExitingGuisherController/applications"
config_h = (app / "config.h").read_text(encoding="utf-8")
m_rev = re.search(r"#define\s+SW_REVISION\s+(\d+U?)", config_h)
if not m_rev:
    raise ValueError("SW_REVISION macro not found in config.h")
sw_revision_macro = m_rev.group(1)
sw_revision_val = int(sw_revision_macro.rstrip("U"))
server = (app / "modbus_uptime_server.c").read_text(encoding="utf-8")
# Compile the MCU's own request loop against in-memory I/O. Do not copy
# this logic into a host-only server that could silently drift from firmware.
signature = "static void serve_client("
if server.count(signature) != 1:
    raise ValueError("serve_client signature changed; update the host fixture")
start = server.index(signature)
body = server[start:server.index("\n}\n", start) + 3]
if body.count("wd_restart_reply(") != 1 or body.count("wd_factory_restore_reply(") != 1:
    raise ValueError("expected restart and factory handlers in serve_client")

front = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "modbus_uptime_protocol.h"
#include "modbus_restart.h"
#include "modbus_factory_restore.h"
#include "config_store.h"
#include "boot_state.h"
struct timeval { long tv_sec; long tv_usec; };
#define MODBUS_IO_TIMEOUT_SECONDS 3
#define SOL_SOCKET 0
#define SO_RCVTIMEO 1
#define SO_SNDTIMEO 2
#define RT_NULL NULL
#define SW_REVISION """ + sw_revision_macro + r"""
static int maintenance_mode;
#define is_maintenance_socket(fd) ((void)(fd), maintenance_mode)
static int factory_calls;
static int factory_result;
static bool test_factory_restore(void) { ++factory_calls; return factory_result != 0; }
#define boot_state_request_factory_restore test_factory_restore
#define paras_production_config_read NULL
#define paras_production_config_write NULL
static int reset_calls;
static bool busy, reserved_reset;
static bool paras_reserve_reboot(void) {
    if (reserved_reset) return false;
    return reserved_reset = !busy;
}
static void paras_cancel_reboot(void) { assert(reserved_reset); reserved_reset = false; }
#define paras_start_reserved_reboot(delay) do { paras_cancel_reboot(); assert((delay) == 100); ++reset_calls; } while (0)
#define rt_kprintf(...) ((void)0)
#define rt_thread_mdelay(...) ((void)0)
static int lwip_setsockopt(int fd, int level, int option, const void *value, unsigned len)
{
    (void)fd; (void)level; (void)option; (void)value; (void)len;
    return 0;
}
static struct modbus_boot_version boot_version = {1, 1, 0};
static int boot_version_valid = 1;
void Detector_getModbusSnapshot(ModbusDetectorSnapshot *s) { (void)s; abort(); }
static uint32_t status_modbus_diagnostic_state(void) { return 0; }
static uint32_t uptime_seconds(void) { return 42; }
static const uint8_t *input;
static size_t remaining;
static int fail_send, sent;
static uint32_t visible;
static uint16_t ver_regs[6];
static int ver_regs_seen;
static int last_len;
static uint8_t last_func, last_exc;
static int last_exc_set;
static int read_exact(int fd, uint8_t *out, size_t n)
{
    assert(fd == -1);
    if (n > remaining) return 0;
    memcpy(out, input, n); input += n; remaining -= n; return 1;
}
static int send_exact(int fd, const uint8_t *out, size_t n)
{
    assert(fd == -1 && n >= 9);
    last_len = (int)n;
    last_func = out[7];
    last_exc_set = (n == 9 && (out[7] & 0x80) != 0);
    last_exc = out[8];
    if (fail_send) return 0;
    if (n == 17) {
        visible = ((uint32_t)out[9] << 24) | ((uint32_t)out[10] << 16) |
                  ((uint32_t)out[11] << 8) | out[12];
    }
    if (n == 21 && out[7] == 3 && out[8] == 12) {
        for (int i = 0; i < 6; ++i) {
            ver_regs[i] = (uint16_t)(((uint16_t)out[9 + i * 2] << 8) | out[10 + i * 2]);
        }
        ver_regs_seen = 1;
    }
    ++sent; return 1;
}
"""

tail = r"""
static int run_case(const char *name, const void *data, size_t n, int fail,
                    uint32_t initial, int maintenance,
                    struct modbus_boot_version bv, int bv_valid, int restore_result,
                    uint32_t expected, uint32_t errors, int expected_sent,
                    int expected_factory_calls, int expected_resets,
                    uint32_t reported, int expected_func, int expected_exc)
{
    struct modbus_uptime_counters c = { .accepted_requests = initial };
    input = data; remaining = n; fail_send = fail; sent = 0; visible = UINT32_MAX;
    maintenance_mode = maintenance;
    boot_version = bv; boot_version_valid = bv_valid;
    factory_calls = 0; factory_result = restore_result; reset_calls = 0;
    last_len = 0; last_func = 0; last_exc = 0; last_exc_set = 0;
    serve_client(-1, &c);
    bool pass = c.accepted_requests == expected && c.exception_responses == errors &&
                sent == expected_sent && visible == reported &&
                factory_calls == expected_factory_calls && reset_calls == expected_resets;
    if (expected_func >= 0)
        pass = pass && last_func == (uint8_t)expected_func;
    if (expected_exc >= 0)
        pass = pass && last_exc_set && last_exc == (uint8_t)expected_exc;
    printf("%s: %s accepted=%u exceptions=%u sent=%d factory=%d reset=%d last=0x%02X/exc=%d\n",
           name, pass ? "PASS" : "FAIL", (unsigned)c.accepted_requests,
           (unsigned)c.exception_responses, sent, factory_calls, reset_calls,
           (unsigned)last_func, last_exc_set ? (int)last_exc : -1);
    if (reported != UINT32_MAX)
        printf("  diagnostic=%u\n", (unsigned)visible);
    return pass ? 0 : 1;
}

int main(void)
{
    const struct modbus_boot_version modern = {1, 1, 0};
    const uint8_t good[3][12] = {
        {0,1,0,0,0,6,1,3,0,0x42,0,2},  /* uptime */
        {0,2,0,0,0,6,1,3,3,0x10,0,1},  /* restart/UART capability read */
        {0,3,0,0,0,6,1,3,3,0x00,0,4}   /* counters */
    };
    const uint8_t invalid_count[] = {0,4,0,0,0,6,1,3,3,0x10,0,2};
    const uint8_t factory_read[] = {0,5,0,0,0,6,1,3,3,0x11,0,1};
    const uint8_t factory_write[] = {0,6,0,0,0,6,1,6,3,0x11,0,1};
    const uint8_t factory_bad_value[] = {0,7,0,0,0,6,1,6,3,0x11,0,2};
    const uint8_t restart_write[] = {0,8,0,0,0,6,1,6,3,0x10,0,1};
    int failed = 0;

    failed += run_case("three reads", good, sizeof good, 0, 0, 1, modern, 1, 1,
                       3, 0, 3, 0, 0, 3, -1, -1);
    failed += run_case("read rejected", invalid_count, sizeof invalid_count, 0, 0, 1,
                       modern, 1, 1, 1, 1, 1, 0, 0, UINT32_MAX, 0x83, 3);
    failed += run_case("exception send fails", invalid_count, sizeof invalid_count, 1, 0, 1,
                       modern, 1, 1, 1, 0, 0, 0, 0, UINT32_MAX, 0x83, 3);
    failed += run_case("normal send fails", good[1], 12, 1, 0, 1, modern, 1, 1,
                       1, 0, 0, 0, 0, UINT32_MAX, 3, -1);
    failed += run_case("short read", good[1], 11, 0, 0, 1, modern, 1, 1,
                       0, 0, 0, 0, 0, UINT32_MAX, -1, -1);
    failed += run_case("counter wraps", good[1], 12, 0, UINT32_MAX, 1, modern, 1, 1,
                       0, 0, 1, 0, 0, UINT32_MAX, 3, -1);

    /* 0x0311 capability and write dispatch on the maintenance socket. */
    failed += run_case("factory capability", factory_read, 12, 0, 0, 1,
                       modern, 1, 1, 1, 0, 1, 0, 0, UINT32_MAX, 3, -1);
    failed += run_case("factory write", factory_write, 12, 0, 0, 1,
                       modern, 1, 1, 1, 0, 1, 1, 1, UINT32_MAX, 6, -1);
    failed += run_case("factory write bad value", factory_bad_value, 12, 0, 0, 1,
                       modern, 1, 1, 1, 1, 1, 0, 0, UINT32_MAX, 0x86, 3);
    failed += run_case("factory write persistence fail", factory_write, 12, 0, 0, 1,
                       modern, 1, 0, 1, 1, 1, 1, 0, UINT32_MAX, 0x86, 4);
    failed += run_case("factory write send fails still resets", factory_write, 12, 1, 0, 1,
                       modern, 1, 1, 1, 0, 0, 1, 1, UINT32_MAX, 6, -1);

    /* P3-2 destructive commands require the maintenance socket gate. */
    failed += run_case("factory read non-maintenance", factory_read, 12, 0, 0, 0,
                       modern, 1, 1, 1, 1, 1, 0, 0, UINT32_MAX, 0x83, 2);
    failed += run_case("factory write non-maintenance", factory_write, 12, 0, 0, 0,
                       modern, 1, 1, 1, 1, 1, 0, 0, UINT32_MAX, 0x86, 1);
    failed += run_case("restart write non-maintenance", restart_write, 12, 0, 0, 0,
                       modern, 1, 1, 1, 1, 1, 0, 0, UINT32_MAX, 0x86, 1);
    failed += run_case("restart write maintenance", restart_write, 12, 0, 0, 1,
                       modern, 1, 1, 1, 0, 1, 0, 1, UINT32_MAX, 6, -1);
    failed += run_case("restart send fails no reset", restart_write, 12, 1, 0, 1,
                       modern, 1, 1, 1, 0, 0, 0, 0, UINT32_MAX, 6, -1);

    busy = true;
    failed += run_case("restart busy", restart_write, 12, 0, 0, 1,
                       modern, 1, 1, 1, 1, 1, 0, 0, UINT32_MAX, 0x86, 6);
    failed += run_case("factory busy", factory_write, 12, 0, 0, 1,
                       modern, 1, 1, 1, 1, 1, 0, 0, UINT32_MAX, 0x86, 6);
    busy = false;
    reserved_reset = true;
    failed += run_case("OTA pending blocks restore", factory_write, 12, 0, 0, 1,
                       modern, 1, 1, 1, 1, 1, 0, 0, UINT32_MAX, 0x86, 6);
    assert(reserved_reset);
    paras_cancel_reboot();
    const uint8_t version_req[] = {0,5,0,0,0,6,1,3,0,0x04,0,6};
    ver_regs_seen = 0;
    memset(ver_regs, 0, sizeof ver_regs);
    const int ver_bad = run_case("version block", version_req, 12, 0, 0, 1,
                                 modern, 0, 1, 1, 0, 1, 0, 0, UINT32_MAX, 3, -1);
    const bool ver_ok = ver_bad == 0 && ver_regs_seen &&
                        ver_regs[0] == 1 && ver_regs[1] == (uint16_t)SW_REVISION &&
                        ver_regs[2] == 0 && ver_regs[3] == 0 &&
                        ver_regs[4] == 0 && ver_regs[5] == 0;
    printf("version regs: %s 0x0004..0x0009=[%u,%u,%u,%u,%u,%u]\n",
           ver_ok ? "PASS" : "FAIL",
           ver_regs[0], ver_regs[1], ver_regs[2], ver_regs[3], ver_regs[4], ver_regs[5]);
    failed += ver_ok ? 0 : 1;
    assert(SW_REVISION == """ + str(sw_revision_val) + r"""U);
    return failed;
}
"""
with tempfile.TemporaryDirectory() as d:
    c = Path(d) / "count.c"
    exe = Path(d) / "count"
    c.write_text(front + body + tail, encoding="utf-8")
    subprocess.run(["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", app, c,
                    app / "modbus_uptime_protocol.c", app / "modbus_detector_telemetry.c",
                    app / "config_store.c", "-o", exe], check=True)
    result = subprocess.run([exe], timeout=5)
    sys.exit(result.returncode if result.returncode >= 0 else 1)
