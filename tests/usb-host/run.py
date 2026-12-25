"""Compile the actual firmware helpers against a host-side HAL/RT-Thread stub."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
APP = HERE.parents[1] / "lince_FireExitingGuisherController"
BOOT = APP.with_name(APP.name + "-bootloader")


def section(path, start, end, *, include_end=False):
    # Other parts of the source files include legacy-encoded comments.
    text = path.read_bytes().replace(b"\r\n", b"\n")
    first = text.index(start.encode())
    last = text.index(end.encode(), first)
    if include_end:
        last += len(end.encode())
    return text[first:last].decode("ascii")


def driver(base):
    return section(base / "libraries/HAL_Drivers/drivers/drv_usbh.c",
                   "void HAL_HCD_Connect_Callback", "static rt_uint16_t pipe_index")


def extract_boot_rtconfig(rtconfig_path):
    text = rtconfig_path.read_text(encoding="utf-8", errors="replace")
    lines = ["/* Generated from bootloader rtconfig.h for host tests. */"]
    if re.search(r"^#define\s+QBOOT_USING_PRODUCT_CODE\b", text, re.M):
        lines.append("#define QBOOT_USING_PRODUCT_CODE")
    for name in ("QBOOT_PRODUCT_CODE", "QBOOT_DOWNLOAD_PART_NAME", "QBOOT_APP_PART_NAME"):
        m = re.search(rf'^#define\s+{name}\s+"([^"]+)"', text, re.M)
        if not m:
            raise RuntimeError(f"Missing {name} in {rtconfig_path}")
        lines.append(f'#define {name} "{m.group(1)}"')
    m = re.search(r"^#define\s+QLZ_COMPRESSION_LEVEL\s+([123])\b", text, re.M)
    lines.append(f"#define QLZ_COMPRESSION_LEVEL {m.group(1) if m else 1}")
    return "\n".join(lines) + "\n"


def extract_app_ota_macros(app_ota_path):
    return section(
        app_ota_path,
        "#define DOWNLOAD_PART",
        "#define EXPECTED_PROD_CODE          NULL\n#endif",
        include_end=True,
    ) + "\n"


def boot_state_record_block(path, end_marker):
    text = path.read_text(encoding="utf-8")
    start = text.index("#define BOOT_STATE_MAGIC")
    end = text.index(end_marker, start)
    return text[start:end].rstrip()


app_record = boot_state_record_block(
    APP / "applications/boot_state.h", '\n/* Persist "this firmware booted successfully"')
boot_record = boot_state_record_block(
    BOOT / "applications/boot_state.h", "\ntypedef enum {\n    BOOT_PREPARE_NORMAL")
if app_record != boot_record:
    raise RuntimeError("Application and bootloader boot-state record layouts differ")


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    usb = driver(APP)
    if usb != driver(BOOT):
        raise RuntimeError("USB host transfer logic differs between application and bootloader")
    (work / "driver.inc").write_text(usb, encoding="utf-8")
    (work / "boot_rtconfig_host.h").write_text(
        extract_boot_rtconfig(BOOT / "rtconfig.h"), encoding="utf-8")
    (work / "boot_macros.inc").write_text(
        extract_app_ota_macros(BOOT / "applications/app_ota.c"), encoding="utf-8")
    # Minimal host stubs required by the vendored qboot/QuickLZ headers.
    (work / "rtconfig.h").write_text("/* host stub for package headers */\n", encoding="utf-8")
    (work / "fal_cfg.h").write_text("/* host stub for qboot.h */\n", encoding="utf-8")
    (work / "storage.inc").write_text(
        section(BOOT / "applications/app_ota.c", "typedef struct {\n    FILE *file;", "static void jump_to_app_or_reset(")
        + section(APP / "applications/logxfer.c", "static ml_bool check_is_mounted(", "static int write_all("),
        encoding="utf-8")
    (work / "boot_ota.inc").write_text(
        section(BOOT / "applications/app_ota.c", "static const char *fw_scan_dir(", "typedef struct {\n    FILE *file;")
        + section(BOOT / "applications/app_ota.c", "static void jump_to_app_or_reset(", "int fw_copy_init("),
        encoding="utf-8")

    policy_src = BOOT / "applications/boot_ota_policy.c"
    qboot_inc = BOOT / "packages/qboot-latest/inc"
    quicklz_inc = BOOT / "packages/quicklz-latest"
    builds = (
        ("driver", [HERE / "driver.c"], []),
        ("storage", [HERE / "storage.c", policy_src], ["-DBOOT_OTA_HOST_TEST"]),
        ("storage_validation",
         [HERE / "storage_validation.c", BOOT / "applications/boot_image_check.c",
          policy_src, BOOT / "packages/qboot-latest/src/qboot_quicklz.c",
          BOOT / "packages/quicklz-latest/quicklz.c"],
         ["-DBOOT_OTA_HOST_TEST", "-DBOOT_STATE_HOST_TEST", "-DQBOOT_USING_QUICKLZ",
          "-include", str(work / "boot_rtconfig_host.h"), "-I", str(HERE),
          "-I", str(qboot_inc), "-I", str(quicklz_inc)]),
        ("boot_ota", [HERE / "boot_ota.c", policy_src], ["-DBOOT_OTA_HOST_TEST"]),
        ("boot_ota_nonroot", [HERE / "boot_ota.c", policy_src],
         ["-DBOOT_OTA_HOST_TEST", '-DUDISK_MOUNTPOINT="/usb"']),
        ("boot_state",
         [HERE / "boot_state.c", BOOT / "applications/boot_state.c",
          BOOT / "applications/boot_image_check.c", policy_src,
          BOOT / "packages/qboot-latest/src/qboot_quicklz.c",
          BOOT / "packages/quicklz-latest/quicklz.c"],
         ["-DBOOT_STATE_HOST_TEST", "-DQBOOT_USING_QUICKLZ",
          "-include", str(work / "boot_rtconfig_host.h"), "-I", str(HERE),
          "-I", str(qboot_inc), "-I", str(quicklz_inc)]),
        ("app_boot_state",
         [HERE.parent / "app-boot-state/app_boot_state_test.c",
          APP / "applications/boot_state.c"],
         ["-I", str(HERE.parent / "app-boot-state/stub"),
          "-I", str(APP / "applications")]),
    )
    for name, sources, extra_flags in builds:
        exe = work / (name + ".exe")
        cmd = [os.environ.get("CC", "gcc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
               "-Wno-unused-parameter", *extra_flags, "-I", str(work), "-I", str(BOOT / "applications")]
        cmd.extend(str(src) for src in sources)
        cmd.extend(["-o", str(exe)])
        subprocess.run(cmd, check=True)
        subprocess.run([str(exe)], check=True, timeout=10)
        print(name, "passed")
