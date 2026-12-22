"""Shared STM32F407 firmware image validation constants and checks.

Standard library only. Imported by package-ota.py and verify-release-assets.py
so both packaging and release verification enforce the exact same slot bounds
and vector-table rules.
"""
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


def firmware_image_problems(image: bytes, name: str, base: int, max_size: int) -> list[str]:
    problems: list[str] = []
    if len(image) > max_size:
        problems.append(f"{name} size ({len(image)} bytes) exceeds partition limit ({max_size} bytes)")
    if len(image) < STM32F407_VECTOR_TABLE_MIN_SIZE:
        problems.append(f"{name} is too short for an STM32F407 vector table ({len(image)} bytes)")
        return problems
    sp, reset = struct.unpack_from("<II", image, 0)
    if not (STM32F407_SRAM_START < sp <= STM32F407_SRAM_END and (sp & 0x3) == 0):
        problems.append(f"{name} has invalid initial stack pointer: 0x{sp:08X}")
    reset_addr = reset & ~1
    if (reset & 1) == 0 or not (base + STM32F407_VECTOR_TABLE_MIN_SIZE <= reset_addr < base + len(image)):
        problems.append(f"{name} has invalid Reset_Handler vector: 0x{reset:08X}")
    return problems


def validate_application_firmware(firmware: bytes) -> None:
    if not 0 < len(firmware) <= APP_MAX_RAW_SIZE:
        raise ValueError(
            f"firmware size ({len(firmware)} bytes) must be 1..{APP_MAX_RAW_SIZE} bytes "
            "to fit the application partition with room for the 96-byte QBoot tail fw_info"
        )
    problems = firmware_image_problems(firmware, "firmware", APP_BASE_ADDR, APP_MAX_RAW_SIZE)
    if problems:
        msg = problems[0]
        if "is too short for an STM32F407 vector table" in msg:
            raise ValueError(msg)
        if "has invalid initial stack pointer:" in msg:
            sp_hex = msg.rsplit(": ", 1)[1]
            raise ValueError(f"invalid initial stack pointer in vector table: {sp_hex}")
        if "has invalid Reset_Handler vector:" in msg:
            reset_hex = msg.rsplit(": ", 1)[1]
            raise ValueError(f"invalid Reset_Handler vector: {reset_hex}")
        raise ValueError(msg)
