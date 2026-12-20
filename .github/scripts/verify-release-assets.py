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
from pathlib import Path
from zlib import crc32

RBL_HEADER_FORMAT = "<4sHHI16s24s24sIIII"
RBL_HEADER_SIZE = 96
RBL_CRC_OFFSET = 92
RBL_MAGIC = b"RBL\x00"
QBOOT_ALGO_CMPRS_QUICKLZ = 0x0200
QBOOT_ALGO2_VERIFY_CRC = 0x0001
APP_PARTITION_SIZE = 384 * 1024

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
    return crc32(data) & 0xFFFFFFFF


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


def check_zip(release: Path) -> list:
    path = release / "widetemp-windows-x64.zip"
    try:
        with zipfile.ZipFile(path) as archive:
            bad = archive.testzip()
            if bad is not None:
                return [f"widetemp-windows-x64.zip entry fails its CRC-32: {bad}"]
            sizes = {info.filename.replace("\\", "/"): info.file_size for info in archive.infolist()}
    except zipfile.BadZipFile as error:
        return [f"widetemp-windows-x64.zip is not a valid zip file: {error}"]

    problems = []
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
