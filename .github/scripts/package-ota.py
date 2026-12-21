import argparse
import os
import re
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path
from zlib import crc32

QBOOT_ALGO_CMPRS_QUICKLZ = 0x0200
QBOOT_ALGO2_VERIFY_CRC = 0x0001
QBOOT_BUF_SIZE = 4096
QLZ_PADDING = 400
RBL_HEADER_SIZE = 96
APP_PARTITION_SIZE = 384 * 1024
APP_MAX_RAW_SIZE = APP_PARTITION_SIZE - RBL_HEADER_SIZE
APP_BASE_ADDR = 0x08020000
STM32F407_SRAM_START = 0x20000000
STM32F407_SRAM_END = 0x20020000
STM32F407_VECTOR_TABLE_MIN_SIZE = 0x188


def validate_application_firmware(firmware: bytes) -> None:
    if not 0 < len(firmware) <= APP_MAX_RAW_SIZE:
        raise ValueError(
            f"firmware size ({len(firmware)} bytes) must be 1..{APP_MAX_RAW_SIZE} bytes "
            "to fit the application partition with room for the 96-byte QBoot tail fw_info"
        )
    if len(firmware) < STM32F407_VECTOR_TABLE_MIN_SIZE:
        raise ValueError(
            f"firmware is too short for an STM32F407 vector table ({len(firmware)} bytes)"
        )
    sp, reset = struct.unpack_from("<II", firmware, 0)
    if not (STM32F407_SRAM_START < sp <= STM32F407_SRAM_END and (sp & 0x3) == 0):
        raise ValueError(f"invalid initial stack pointer in vector table: 0x{sp:08X}")
    reset_addr = reset & ~1
    if (reset & 1) == 0 or not (
        APP_BASE_ADDR + STM32F407_VECTOR_TABLE_MIN_SIZE
        <= reset_addr
        < APP_BASE_ADDR + len(firmware)
    ):
        raise ValueError(f"invalid Reset_Handler vector: 0x{reset:08X}")


def find_c_compiler(repo_root: Path) -> str:
    env_cc = os.environ.get("CC")
    candidates = [env_cc] if env_cc else []
    candidates += ["gcc", "cc"]
    for cand in candidates:
        resolved = shutil.which(cand)
        if resolved:
            return resolved
    local_mingw = repo_root / ".widetemp-tools" / "mingw" / "gcc.exe"
    if local_mingw.is_file():
        return str(local_mingw)
    raise RuntimeError("No C compiler found to build host QuickLZ compressor (tried CC, gcc, cc)")


def compress_quicklz(firmware: bytes, quicklz_dir: Path, qlz_level: int, repo_root: Path) -> bytes:
    quicklz_c = quicklz_dir / "quicklz.c"
    if not quicklz_c.is_file():
        raise FileNotFoundError(f"Missing QuickLZ source: {quicklz_c}")

    helper_c = """
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quicklz.h"

#define QBOOT_BUF_SIZE 4096U

int main(int argc, char **argv)
{
    FILE *fin;
    FILE *fout;
    uint8_t in_buf[QBOOT_BUF_SIZE];
    uint8_t out_buf[QBOOT_BUF_SIZE + QLZ_BUFFER_PADDING];
    uint8_t verify_buf[QBOOT_BUF_SIZE + QLZ_BUFFER_PADDING];
    qlz_state_compress *cstate;
    qlz_state_decompress *dstate;
    size_t n;
    int read_err;

    if (argc != 3)
    {
        return 2;
    }

    fin = fopen(argv[1], "rb");
    fout = fopen(argv[2], "wb");
    if (!fin || !fout)
    {
        if (fin) fclose(fin);
        if (fout) fclose(fout);
        return 3;
    }

    cstate = (qlz_state_compress *)calloc(1, sizeof(qlz_state_compress));
    dstate = (qlz_state_decompress *)calloc(1, sizeof(qlz_state_decompress));
    if (!cstate || !dstate)
    {
        free(cstate);
        free(dstate);
        fclose(fin);
        fclose(fout);
        return 4;
    }

    while ((n = fread(in_buf, 1, sizeof(in_buf), fin)) > 0)
    {
        size_t comp_len;
        size_t decomp_len;
        uint8_t hdr[4];

        memset(cstate, 0, sizeof(*cstate));
        comp_len = qlz_compress((const void *)in_buf, (char *)out_buf, n, cstate);
        if (comp_len == 0 || comp_len > sizeof(out_buf))
        {
            free(cstate);
            free(dstate);
            fclose(fin);
            fclose(fout);
            return 5;
        }

        /* Round-trip verify each chunk to match qboot_quicklz.c decompression. */
        memset(dstate, 0, sizeof(*dstate));
        decomp_len = qlz_decompress((const char *)out_buf, (void *)verify_buf, dstate);
        if (decomp_len != n || memcmp(verify_buf, in_buf, n) != 0)
        {
            free(cstate);
            free(dstate);
            fclose(fin);
            fclose(fout);
            return 6;
        }

        hdr[0] = (uint8_t)((comp_len >> 24) & 0xFFU);
        hdr[1] = (uint8_t)((comp_len >> 16) & 0xFFU);
        hdr[2] = (uint8_t)((comp_len >> 8) & 0xFFU);
        hdr[3] = (uint8_t)(comp_len & 0xFFU);

        if (fwrite(hdr, 1, sizeof(hdr), fout) != sizeof(hdr) ||
            fwrite(out_buf, 1, comp_len, fout) != comp_len)
        {
            free(cstate);
            free(dstate);
            fclose(fin);
            fclose(fout);
            return 7;
        }
    }

    read_err = ferror(fin);
    free(cstate);
    free(dstate);
    fclose(fin);
    fclose(fout);
    return read_err ? 8 : 0;
}
"""
    cc = find_c_compiler(repo_root)
    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = Path(tmp)
        (tmp_path / "rtconfig.h").write_text("/* host stub for quicklz */\n", encoding="utf-8")
        helper_src = tmp_path / "qlz_pack.c"
        helper_src.write_text(helper_c, encoding="utf-8")
        exe_name = "qlz_pack.exe" if os.name == "nt" else "qlz_pack"
        helper_exe = tmp_path / exe_name
        raw_bin = tmp_path / "raw.bin"
        pkg_bin = tmp_path / "pkg.bin"
        raw_bin.write_bytes(firmware)

        cmd = [
            cc,
            "-O2",
            f"-DQLZ_COMPRESSION_LEVEL={qlz_level}",
            f"-I{tmp_path}",
            f"-I{quicklz_dir}",
            str(helper_src),
            str(quicklz_c),
            "-o",
            str(helper_exe),
        ]
        env = os.environ.copy()
        if os.name == "nt":
            cc_dir = str(Path(cc).parent)
            env["PATH"] = cc_dir + os.pathsep + env.get("PATH", "")
        subprocess.run(cmd, check=True, env=env)
        subprocess.run([str(helper_exe), str(raw_bin), str(pkg_bin)], check=True, env=env)
        return pkg_bin.read_bytes()


def main(argv=None):
    parser = argparse.ArgumentParser(description="Build a QuickLZ-compressed QBoot RBL.")
    parser.add_argument("firmware", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("version")
    parser.add_argument("timestamp", type=int)
    parser.add_argument("boot_config", type=Path)
    args = parser.parse_args(argv)

    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,22}", args.version):
        parser.error("version must be 1–23 ASCII letters, digits, dots, underscores or hyphens")

    config = args.boot_config.read_text(encoding="utf-8", errors="replace")
    product = re.search(r'^#define QBOOT_PRODUCT_CODE "([A-Za-z0-9]{1,23})"$', config, re.M)
    if not product:
        parser.error("QBOOT_PRODUCT_CODE is missing or invalid in the bootloader config")
    if not re.search(r"^#define\s+QBOOT_USING_QUICKLZ\b", config, re.M):
        parser.error("QBOOT_USING_QUICKLZ must be enabled in the bootloader config")

    qlz_level_m = re.search(r"^#define\s+QLZ_COMPRESSION_LEVEL\s+([123])\b", config, re.M)
    qlz_level = int(qlz_level_m.group(1)) if qlz_level_m else 1

    firmware = args.firmware.read_bytes()
    try:
        validate_application_firmware(firmware)
    except ValueError as error:
        parser.error(str(error))

    quicklz_dir = args.boot_config.resolve().parent / "packages" / "quicklz-latest"
    repo_root = Path(__file__).resolve().parents[2]
    compressed = compress_quicklz(firmware, quicklz_dir, qlz_level, repo_root)
    if len(compressed) == 0:
        raise RuntimeError("QuickLZ compression produced empty payload")

    raw_crc = crc32(firmware) & 0xFFFFFFFF
    pkg_crc = crc32(compressed) & 0xFFFFFFFF

    # QBoot fw_info_t uses little-endian fields, QuickLZ compression (0x0200), no encryption.
    header = struct.pack(
        "<4sHHI16s24s24sIIII",
        b"RBL",
        QBOOT_ALGO_CMPRS_QUICKLZ,
        QBOOT_ALGO2_VERIFY_CRC,
        args.timestamp,
        b"app",
        args.version.encode("ascii"),
        product[1].encode("ascii"),
        pkg_crc,
        raw_crc,
        len(firmware),
        len(compressed),
    )
    args.output.write_bytes(header + struct.pack("<I", crc32(header) & 0xFFFFFFFF) + compressed)


if __name__ == "__main__":
    main()
