#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run only the read-only dispatch / counter cases in memory. No board or socket."""
from pathlib import Path
import subprocess
import sys
import tempfile

src = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parents[2]).resolve()
app = src / "lince_FireExitingGuisherController/applications"
server = (app / "modbus_uptime_server.c").read_text(encoding="utf-8")
# Compile the MCU's own request loop against in-memory I/O. Do not copy
# this logic into a host-only server that could silently drift from firmware.
signature = "static void serve_client("
if server.count(signature) != 1:
    raise ValueError("serve_client signature changed; update the host fixture")
start = server.index(signature)
body = server[start:server.index("\n}\n", start) + 3]
if body.count("wd_restart_reply(") != 1:
    raise ValueError("expected one capability handler in serve_client")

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
#include "config_store.h"
struct timeval { long tv_sec; long tv_usec; };
#define MODBUS_IO_TIMEOUT_SECONDS 3
#define RT_NULL NULL
#define SW_REVISION 10000U
#define is_maintenance_socket(fd) true
#define paras_production_config_read NULL
#define paras_production_config_write NULL
#define rt_hw_cpu_reset() abort()
#define rt_kprintf(...) abort()
#define rt_thread_mdelay(...) abort()
#define lwip_setsockopt(fd,level,option,t,n) ((void)(t),0)
static struct modbus_boot_version boot_version;
static int boot_version_valid;
void Detector_getModbusSnapshot(ModbusDetectorSnapshot *s) { (void)s; abort(); }
static uint32_t status_modbus_diagnostic_state(void) { return 0; }
static uint32_t uptime_seconds(void) { return 42; }
static const uint8_t *input;
static size_t remaining;
static int fail_send, sent;
static uint32_t visible;
static int read_exact(int fd, uint8_t *out, size_t n)
{
    assert(fd == -1);
    if (n > remaining) return 0;
    memcpy(out, input, n); input += n; remaining -= n; return 1;
}
static int send_exact(int fd, const uint8_t *out, size_t n)
{
    assert(fd == -1 && n >= 9 && (out[7] == 3 || out[7] == 0x83));
    if (fail_send) return 0;
    if (n == 17) {
        visible = ((uint32_t)out[9] << 24) | ((uint32_t)out[10] << 16) |
                  ((uint32_t)out[11] << 8) | out[12];
    }
    ++sent; return 1;
}
"""
tail = r"""
static int check(const char *name, const void *data, size_t n, int fail, uint32_t initial,
                 uint32_t expected, uint32_t errors, int expected_sent, uint32_t reported)
{
    struct modbus_uptime_counters c = { .accepted_requests = initial };
    input = data; remaining = n; fail_send = fail; sent = 0; visible = UINT32_MAX;
    serve_client(-1, &c);
    const bool pass = c.accepted_requests == expected && c.exception_responses == errors &&
                      sent == expected_sent && visible == reported;
    printf("%s: %s accepted=%u exceptions=%u sent=%d", name, pass ? "PASS" : "FAIL",
           (unsigned)c.accepted_requests, (unsigned)c.exception_responses, sent);
    if (reported != UINT32_MAX) printf(" diagnostic=%u", (unsigned)visible);
    putchar('\n');
    return pass ? 0 : 1;
}
int main(void)
{
    const uint8_t good[3][12] = {
        {0,1,0,0,0,6,1,3,0,0x42,0,2},  /* uptime */
        {0,2,0,0,0,6,1,3,3,0x10,0,1},  /* read capability */
        {0,3,0,0,0,6,1,3,3,0x00,0,4}   /* counters */
    };
    const uint8_t invalid_count[] = {0,4,0,0,0,6,1,3,3,0x10,0,2};
    int failed = 0;
    failed += check("three reads", good, sizeof good, 0, 0, 3, 0, 3, 3);
    failed += check("read rejected", invalid_count, sizeof invalid_count, 0, 0, 1, 1, 1, UINT32_MAX);
    failed += check("exception send fails", invalid_count, sizeof invalid_count, 1, 0, 1, 0, 0, UINT32_MAX);
    failed += check("normal send fails", good[1], 12, 1, 0, 1, 0, 0, UINT32_MAX);
    failed += check("short read", good[1], 11, 0, 0, 0, 0, 0, UINT32_MAX);
    failed += check("counter wraps", good[1], 12, 0, UINT32_MAX, 0, 0, 1, UINT32_MAX);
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
