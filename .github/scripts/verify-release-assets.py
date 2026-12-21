#!/usr/bin/env python3
"""Verify the release assets before they are published.

Standard library only. Exits non-zero with a clear message on the first group
of problems found, so a broken artifact never reaches a GitHub Release.
"""
import argparse
import re
import struct
import sys
import zipfile
import zlib
from pathlib import Path

RBL_HEADER_FORMAT = "<4sHHI16s24s24sIIII"
RBL_HEADER_SIZE = 96
RBL_CRC_OFFSET = 92
RBL_MAGIC = b"RBL\x00"
QBOOT_ALGO_CMPRS_QUICKLZ = 0x0200
QBOOT_ALGO2_VERIFY_CRC = 0x0001
APP_PARTITION_SIZE = 384 * 1024
APP_MAX_RAW_SIZE = APP_PARTITION_SIZE - RBL_HEADER_SIZE
BOOT_PARTITION_SIZE = 128 * 1024
STM32F407_SRAM_START = 0x20000000
STM32F407_SRAM_END = 0x20020000
STM32F407_VECTOR_TABLE_MIN_SIZE = 0x188

SLOTS = {
    "application": (0x08020000, 0x08020000 + APP_MAX_RAW_SIZE),
    "bootloader": (0x08000000, 0x08000000 + BOOT_PARTITION_SIZE),
}

REQUIRED_ASSETS = (
    "application.bin",
    "application.hex",
    "application.elf",
    "bootloader.bin",
    "bootloader.hex",
    "bootloader.elf",
    "application.rbl",
    "widetemp-windows-x64.zip",
)

REQUIRED_ZIP_ENTRIES = (
    "Widetemp.exe",
    "README.md",
    "LICENSE",
    "LICENSE-libcurl.txt",
    "Qt6Core.dll",
    "Qt6Gui.dll",
    "Qt6Widgets.dll",
    "Qt6Network.dll",
    "Qt6Sql.dll",
    "platforms/qwindows.dll",
    "sqldrivers/qsqlite.dll",
    "libstdc++-6.dll",
    "libgcc_s_seh-1.dll",
    "libwinpthread-1.dll",
)


def crc(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def text(field: bytes) -> str:
    return field.split(b"\x00", 1)[0].decode("ascii", errors="replace")


def check_assets(release: Path) -> list:
    problems = []
    for name in REQUIRED_ASSETS:
        path = release / name
        if not path.is_file():
            problems.append(f"missing release asset: {name}")
        elif path.stat().st_size == 0:
            problems.append(f"empty release asset: {name}")
    return problems


def parse_intel_hex(content: str, name: str, lo: int, hi: int) -> bytes:
    """Parse Intel HEX records and reconstruct a contiguous image in [lo, hi]."""
    base = 0
    saw_eof = False
    segments = []

    for lineno, raw_line in enumerate(content.splitlines(), 1):
        line = raw_line.strip()
        if not line:
            continue
        if saw_eof:
            raise ValueError(f"{name}: record after EOF on line {lineno}")
        if not line.startswith(":"):
            raise ValueError(f"{name}: invalid Intel HEX prefix on line {lineno}")
        body = line[1:]
        if len(body) < 10 or len(body) % 2 != 0:
            raise ValueError(f"{name}: invalid Intel HEX length on line {lineno}")
        try:
            raw = bytes.fromhex(body)
        except ValueError as error:
            raise ValueError(f"{name}: invalid hexadecimal data on line {lineno}: {error}") from error
        count = raw[0]
        if len(raw) != count + 5:
            raise ValueError(f"{name}: byte count mismatch on line {lineno}")
        if (sum(raw) & 0xFF) != 0:
            raise ValueError(f"{name}: checksum mismatch on line {lineno}")

        addr = (raw[1] << 8) | raw[2]
        rtype = raw[3]
        data = raw[4:-1]
        if rtype == 0x00:
            start = base + addr
            end = start + len(data)
            if len(data) > 0:
                if start < lo or end > hi:
                    raise ValueError(
                        f"{name}: address 0x{start:08X}..0x{end:08X} outside 0x{lo:08X}..0x{hi:08X} on line {lineno}"
                    )
                segments.append((start, data))
        elif rtype == 0x01:
            if count != 0 or addr != 0:
                raise ValueError(f"{name}: malformed EOF record on line {lineno}")
            saw_eof = True
        elif rtype == 0x02:
            if count != 2 or addr != 0:
                raise ValueError(f"{name}: malformed extended segment address on line {lineno}")
            base = ((data[0] << 8) | data[1]) << 4
        elif rtype == 0x04:
            if count != 2 or addr != 0:
                raise ValueError(f"{name}: malformed extended linear address on line {lineno}")
            base = ((data[0] << 8) | data[1]) << 16
        elif rtype in (0x03, 0x05):
            if count != 4 or addr != 0:
                raise ValueError(f"{name}: malformed start address record on line {lineno}")
        else:
            raise ValueError(f"{name}: unsupported record type 0x{rtype:02X} on line {lineno}")

    if not saw_eof:
        raise ValueError(f"{name}: missing EOF record")
    if not segments:
        raise ValueError(f"{name}: contains no data records")

    segments.sort(key=lambda item: item[0])
    if segments[0][0] != lo:
        raise ValueError(f"{name}: starts at 0x{segments[0][0]:08X}, expected 0x{lo:08X}")
    image = bytearray()
    for start, data in segments:
        gap = start - lo - len(image)
        if gap < 0:
            raise ValueError(f"{name}: overlapping data records at 0x{start:08X}")
        if gap > 0:
            image.extend(bytes(gap))
        image.extend(data)
    return bytes(image)


def check_firmware_images(release: Path) -> list:
    problems = []
    for target, (base, end) in SLOTS.items():
        bin_name = f"{target}.bin"
        max_size = end - base
        image = (release / bin_name).read_bytes()
        if len(image) > max_size:
            problems.append(f"{bin_name} size ({len(image)} bytes) exceeds partition limit ({max_size} bytes)")
        if len(image) < STM32F407_VECTOR_TABLE_MIN_SIZE:
            problems.append(f"{bin_name} is too short for an STM32F407 vector table ({len(image)} bytes)")
            continue
        sp, reset = struct.unpack_from("<II", image, 0)
        if not (STM32F407_SRAM_START < sp <= STM32F407_SRAM_END and (sp & 0x3) == 0):
            problems.append(f"{bin_name} has invalid initial stack pointer: 0x{sp:08X}")
        reset_addr = reset & ~1
        if (reset & 1) == 0 or not (base + STM32F407_VECTOR_TABLE_MIN_SIZE <= reset_addr < base + len(image)):
            problems.append(f"{bin_name} has invalid Reset_Handler vector: 0x{reset:08X}")
    return problems


def check_hex(release: Path) -> list:
    problems = []
    for target, (lo, hi) in SLOTS.items():
        hex_name = f"{target}.hex"
        bin_name = f"{target}.bin"
        try:
            content = (release / hex_name).read_bytes().decode("ascii")
        except (OSError, UnicodeDecodeError) as error:
            problems.append(f"{hex_name}: cannot read as ASCII Intel HEX: {error}")
            continue
        try:
            reconstructed = parse_intel_hex(content, hex_name, lo, hi)
        except ValueError as error:
            problems.append(str(error))
            continue
        binary = (release / bin_name).read_bytes()
        if reconstructed != binary:
            problems.append(
                f"{hex_name}: payload ({len(reconstructed)} bytes) does not match {bin_name} ({len(binary)} bytes)"
            )
    return problems


def check_rbl(release: Path, expected_version, product_code) -> list:
    rbl = (release / "application.rbl").read_bytes()
    app = (release / "application.bin").read_bytes()
    if len(rbl) <= RBL_HEADER_SIZE:
        return [f"application.rbl is too short ({len(rbl)} bytes)"]

    (magic, algo, algo2, _timestamp, part_name, fw_ver, prod_code,
     pkg_crc, raw_crc, raw_size, pkg_size) = struct.unpack_from(RBL_HEADER_FORMAT, rbl, 0)
    header_crc = struct.unpack_from("<I", rbl, RBL_CRC_OFFSET)[0]

    problems = []
    if magic != RBL_MAGIC:
        problems.append("application.rbl has a bad magic")
    if header_crc != crc(rbl[:RBL_CRC_OFFSET]):
        problems.append("application.rbl header CRC-32 does not match")
    if algo != QBOOT_ALGO_CMPRS_QUICKLZ:
        problems.append(f"application.rbl algorithm is 0x{algo:04x}, expected QuickLZ 0x0200")
    if algo2 != QBOOT_ALGO2_VERIFY_CRC:
        problems.append(f"application.rbl algorithm flags are 0x{algo2:04x}, expected 0x0001")
    if text(part_name) != "app":
        problems.append(f"application.rbl partition is '{text(part_name)}', expected 'app'")
    if raw_size != len(app):
        problems.append(f"application.rbl raw size {raw_size} does not match application.bin ({len(app)})")
    if not 0 < raw_size <= APP_PARTITION_SIZE - RBL_HEADER_SIZE:
        problems.append(f"application.rbl raw size {raw_size} does not fit the application partition")
    if raw_crc != crc(app):
        problems.append("application.rbl raw CRC-32 does not match application.bin")
    if pkg_size == 0 or RBL_HEADER_SIZE + pkg_size != len(rbl):
        problems.append(f"application.rbl package size {pkg_size} does not match the file length {len(rbl)}")
    if pkg_crc != crc(rbl[RBL_HEADER_SIZE:]):
        problems.append("application.rbl package CRC-32 does not match its payload")
    if expected_version is not None and text(fw_ver) != expected_version:
        problems.append(f"application.rbl version is '{text(fw_ver)}', expected '{expected_version}'")
    if product_code is not None and text(prod_code) != product_code:
        problems.append(f"application.rbl product code is '{text(prod_code)}', expected '{product_code}'")
    return problems


def _is_unsafe_zip_path(norm: str) -> bool:
    if not norm or "\x00" in norm or norm.startswith("/"):
        return True
    parts = norm.split("/")
    if ":" in parts[0]:
        return True
    return any(part == ".." for part in parts)


def check_zip(release: Path) -> list:
    path = release / "widetemp-windows-x64.zip"
    sizes = {}
    problems = []
    try:
        with zipfile.ZipFile(path) as archive:
            for info in archive.infolist():
                norm = info.filename.replace("\\", "/")
                if _is_unsafe_zip_path(norm):
                    problems.append(f"widetemp-windows-x64.zip contains unsafe path: {info.filename}")
                    continue
                if norm.endswith("/"):
                    continue
                if norm in sizes:
                    problems.append(f"widetemp-windows-x64.zip contains duplicate entry: {norm}")
                    continue
                actual = 0
                with archive.open(info, "r") as stream:
                    while True:
                        chunk = stream.read(65536)
                        if not chunk:
                            break
                        actual += len(chunk)
                if actual != info.file_size:
                    problems.append(
                        f"widetemp-windows-x64.zip entry size mismatch for {norm}: {actual} != {info.file_size}"
                    )
                    continue
                sizes[norm] = actual
    except (zipfile.BadZipFile, zlib.error, RuntimeError, NotImplementedError, OSError) as error:
        return [f"widetemp-windows-x64.zip is not a valid zip file: {error}"]

    for name in REQUIRED_ZIP_ENTRIES:
        if name not in sizes:
            problems.append(f"widetemp-windows-x64.zip is missing {name}")
        elif sizes[name] == 0:
            problems.append(f"widetemp-windows-x64.zip contains an empty {name}")
    return problems


def read_product_code(config: Path) -> str:
    content = config.read_text(encoding="utf-8", errors="replace")
    match = re.search(r'^#define QBOOT_PRODUCT_CODE "([A-Za-z0-9]{1,23})"$', content, re.M)
    if not match:
        raise ValueError(f"QBOOT_PRODUCT_CODE is missing or invalid in {config}")
    return match.group(1)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description="Verify release assets before publishing.")
    parser.add_argument("release_dir", type=Path)
    parser.add_argument("--expected-version")
    parser.add_argument("--boot-config", type=Path)
    args = parser.parse_args(argv)

    problems = check_assets(args.release_dir)
    if not problems:
        product = None
        if args.boot_config is not None:
            try:
                product = read_product_code(args.boot_config)
            except (OSError, ValueError) as error:
                problems.append(str(error))
        problems += check_firmware_images(args.release_dir)
        problems += check_hex(args.release_dir)
        problems += check_rbl(args.release_dir, args.expected_version, product)
        problems += check_zip(args.release_dir)

    if problems:
        for problem in problems:
            print(f"error: {problem}", file=sys.stderr)
        return 1
    print(f"Verified {len(REQUIRED_ASSETS)} release assets in {args.release_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
