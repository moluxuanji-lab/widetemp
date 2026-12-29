#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only e0 bench check. Run alone on an isolated board with saved config."""
import argparse
import socket
import struct
import time

DEADLINE = 1.5  # ModbusUptimeWidget read deadline, in seconds


def receive(sock, count, deadline):
    data = bytearray()
    while len(data) < count:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("Modbus read deadline exceeded")
        sock.settimeout(remaining)
        chunk = sock.recv(count - len(data))
        if not chunk:
            raise EOFError("Board closed the Modbus connection")
        data.extend(chunk)
    return data


def read(sock, tid, addr, count):
    start = time.monotonic()
    deadline = start + DEADLINE
    sock.settimeout(DEADLINE)
    sock.sendall(struct.pack(">HHHBBHH", tid, 0, 6, 1, 3, addr, count))
    transaction, proto, size, unit = struct.unpack(">HHHB", receive(sock, 7, deadline))
    if (transaction, proto, unit) != (tid, 0, 1) or size not in (3, 3 + count * 2):
        raise ValueError("Invalid MBAP response")
    pdu = receive(sock, size - 1, deadline)
    elapsed = time.monotonic() - start
    if elapsed > DEADLINE:
        raise TimeoutError(f"FC03 {addr:#06x} took {elapsed:.3f}s")
    if addr == 0x0110 and pdu == b"\x83\x06":
        return None, elapsed  # FlashDB lock busy. Other reads must still complete.
    if pdu[:2] != bytes((3, 2 * count)):
        raise ValueError(f"Unexpected FC03 response at {addr:#06x}: {pdu[:2].hex()}")
    return pdu[2:], elapsed


def monitor(sock):
    start = time.monotonic()
    peak = 0
    tid = 0
    last = None
    first = None
    busy = False
    recovered = 0
    while time.monotonic() - start < 150:
        for addr, count in ((0x0042, 2), (0x0080, 42), (0x0110, 15)):
            tid += 1
            data, elapsed = read(sock, tid, addr, count)
            peak = max(peak, elapsed)
            if addr == 0x0042:
                uptime = int.from_bytes(data, "big")
                if last is not None and uptime < last:
                    raise RuntimeError("Board restarted during polling")
                if first is None:
                    first = uptime
                last = uptime
            elif addr == 0x0110 and busy != (data is None):
                busy = data is None
                if not busy:
                    recovered += 1
                print(f"uptime={last}s config_busy={busy}", flush=True)
        time.sleep(0.42)
    print(f"requests={tid} peak={peak:.4f}s busy_recoveries={recovered}")
    if last - first < 120:
        raise RuntimeError("Did not observe two minutes of board uptime")
    if not recovered:
        print("No busy interval sampled. Check pflash activity on COM5 separately.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", help="Maintenance interface IPv4 address")
    args = parser.parse_args()
    with socket.create_connection((args.host, 502), timeout=3) as connection:
        monitor(connection)
