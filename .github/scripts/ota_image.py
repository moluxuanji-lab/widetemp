"""Shared STM32F407 firmware image validation constants and checks.

Standard library only. Imported by package-ota.py, verify-release-assets.py,
and tools/attach.py so packaging, release verification, and symbol attachment
enforce the exact same slot bounds and vector-table rules.
"""
from __future__ import annotations

import struct

RBL_HEADER_SIZE = 96
APP_PARTITION_SIZE = 384 * 1024
APP_MAX_RAW_SIZE = APP_PARTITION_SIZE - RBL_HEADER_SIZE
BOOT_PARTITION_SIZE = 128 * 1024
APP_BASE_ADDR = 0x08020000
BOOT_BASE_ADDR = 0x08000000
STM32F407_SRAM_START = 0x20000000
STM32F407_SRAM_END = 0x20020000
STM32F407_VECTOR_TABLE_MIN_SIZE = 0x188

SLOTS = {
    "application": (APP_BASE_ADDR, APP_BASE_ADDR + APP_MAX_RAW_SIZE),
    "bootloader": (BOOT_BASE_ADDR, BOOT_BASE_ADDR + BOOT_PARTITION_SIZE),
}


def firmware_image_issues(image: bytes, base: int, max_size: int) -> list[tuple[str, int]]:
    issues: list[tuple[str, int]] = []
    if len(image) == 0 or len(image) > max_size:
        issues.append(("size", len(image)))
    if len(image) < STM32F407_VECTOR_TABLE_MIN_SIZE:
        issues.append(("short", len(image)))
        return issues
    sp, reset = struct.unpack_from("<II", image, 0)
    if not (STM32F407_SRAM_START < sp <= STM32F407_SRAM_END and (sp & 0x3) == 0):
        issues.append(("sp", sp))
    reset_addr = reset & ~1
    if (reset & 1) == 0 or not (base + STM32F407_VECTOR_TABLE_MIN_SIZE <= reset_addr < base + len(image)):
        issues.append(("reset", reset))
    return issues


def firmware_image_problems(image: bytes, name: str, base: int, max_size: int) -> list[str]:
    problems: list[str] = []
    for kind, value in firmware_image_issues(image, base, max_size):
        if kind == "size":
            if value > max_size:
                problems.append(f"{name} size ({value} bytes) exceeds partition limit ({max_size} bytes)")
        elif kind == "short":
            problems.append(f"{name} is too short for an STM32F407 vector table ({value} bytes)")
        elif kind == "sp":
            problems.append(f"{name} has invalid initial stack pointer: 0x{value:08X}")
        elif kind == "reset":
            problems.append(f"{name} has invalid Reset_Handler vector: 0x{value:08X}")
    return problems


def validate_application_firmware(firmware: bytes) -> None:
    issues = firmware_image_issues(firmware, APP_BASE_ADDR, APP_MAX_RAW_SIZE)
    if not issues:
        return
    kind, value = issues[0]
    if kind == "size":
        raise ValueError(
            f"firmware size ({value} bytes) must be 1..{APP_MAX_RAW_SIZE} bytes "
            "to fit the application partition with room for the 96-byte QBoot tail fw_info"
        )
    if kind == "short":
        raise ValueError(f"firmware is too short for an STM32F407 vector table ({value} bytes)")
    if kind == "sp":
        raise ValueError(f"invalid initial stack pointer in vector table: 0x{value:08X}")
    if kind == "reset":
        raise ValueError(f"invalid Reset_Handler vector: 0x{value:08X}")
