import argparse
import re
import struct
from pathlib import Path
from zlib import crc32


def main():
    parser = argparse.ArgumentParser(description="Build an uncompressed QBoot RBL.")
    parser.add_argument("firmware", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("version")
    parser.add_argument("timestamp", type=int)
    parser.add_argument("boot_config", type=Path)
    args = parser.parse_args()

    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,22}", args.version):
        parser.error("version must be 1–23 ASCII letters, digits, dots, underscores or hyphens")

    config = args.boot_config.read_text(encoding="utf-8", errors="replace")
    product = re.search(r'^#define QBOOT_PRODUCT_CODE "([A-Za-z0-9]{1,23})"$', config, re.M)
    if not product:
        parser.error("QBOOT_PRODUCT_CODE is missing or invalid in the bootloader config")

    firmware = args.firmware.read_bytes()
    header_size = 96
    if not 0 < len(firmware) <= 384 * 1024 - header_size:
        parser.error("firmware must fit in the application partition with room for the QBoot header")

    checksum = crc32(firmware)
    # QBoot fw_info_t uses little-endian fields and CRC-32 for header and body.
    header = struct.pack(
        "<4sHHI16s24s24sIIII",
        b"RBL", 0, 1, args.timestamp, b"app", args.version.encode("ascii"),
        product[1].encode("ascii"), checksum, checksum, len(firmware), len(firmware),
    )
    args.output.write_bytes(header + struct.pack("<I", crc32(header)) + firmware)


if __name__ == "__main__":
    main()
