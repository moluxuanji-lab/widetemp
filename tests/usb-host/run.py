"""Compile the actual firmware helpers against a host-side HAL/RT-Thread stub."""
import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
APP = HERE.parents[1] / "lince_FireExitingGuisherController"
BOOT = APP.with_name(APP.name + "-bootloader")


def section(path, start, end):
    # Other parts of the source files include legacy-encoded comments.
    text = path.read_bytes().replace(b"\r\n", b"\n")
    first = text.index(start.encode())
    return text[first:text.index(end.encode(), first)].decode("ascii")


def driver(base):
    return section(base / "libraries/HAL_Drivers/drivers/drv_usbh.c",
                   "void HAL_HCD_Connect_Callback", "static rt_uint16_t pipe_index")


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    usb = driver(APP)
    if usb != driver(BOOT):
        raise RuntimeError("USB host transfer logic differs between application and bootloader")
    (work / "driver.inc").write_text(usb, encoding="utf-8")
    (work / "storage.inc").write_text(
        section(BOOT / "applications/app_ota.c", "static rt_err_t fw_load(", "int fw_from_udisk(")
        + section(APP / "applications/logxfer.c", "static ml_bool check_is_mounted(", "static int write_all("),
        encoding="utf-8")
    (work / "boot_ota.inc").write_text(
        section(BOOT / "applications/app_ota.c", "static rt_err_t check_mount(", "static rt_err_t wait_for_udisk_mount(")
        + section(BOOT / "applications/app_ota.c", "static rt_bool_t is_nor_flash_ready(", "static void mark_rbl_file_done(")
        + section(BOOT / "applications/app_ota.c", "int fw_from_udisk(", "int fw_copy_init("),
        encoding="utf-8")

    policy_src = BOOT / "applications/boot_ota_policy.c"
    builds = (
        ("driver", [HERE / "driver.c"]),
        ("storage", [HERE / "storage.c", policy_src]),
        ("boot_ota", [HERE / "boot_ota.c", policy_src]),
    )
    for name, sources in builds:
        exe = work / (name + ".exe")
        cmd = [os.environ.get("CC", "gcc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
               "-Wno-unused-parameter", "-I", str(work), "-I", str(BOOT / "applications")]
        cmd.extend(str(src) for src in sources)
        cmd.extend(["-o", str(exe)])
        subprocess.run(cmd, check=True)
        subprocess.run([str(exe)], check=True, timeout=10)
        print(name, "passed")
