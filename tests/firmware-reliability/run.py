"""Run the firmware handlers on a host, with no device or network access."""
import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
FW = HERE.parents[1] / "lince_FireExitingGuisherController"
APP = FW / "applications"
FDB = FW / "packages/FlashDB-latest"


def section(file, start, end):
    # Some comments are GBK. Keep the original bytes and report source lines.
    src = (APP / file).read_bytes().replace(b"\r\n", b"\n")
    if src.count(start.encode()) != 1:
        raise ValueError(f"{file}: expected a unique start marker {start!r}")
    first = src.index(start.encode())
    last = src.find(end.encode(), first)
    if last < 0:
        raise ValueError(f"{file}: missing end marker {end!r} after {start!r}")
    line = src.count(b"\n", 0, first) + 1
    return f'#line {line} "{file}"\n'.encode() + src[first:last] + b"\n"


def run(name, source, dependencies):
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        (work / (name + ".inc")).write_bytes(source)
        exe = work / (name + ".exe")
        subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-Wall", "-Wextra",
                        "-Werror=implicit-function-declaration", "-Wno-unused-parameter",
                        "-I", work, "-I", HERE, "-I", APP, "-I", FDB / "inc",
                        HERE / (name + ".c"), *dependencies, "-o", exe], check=True)
        subprocess.run([exe], cwd=work, check=True, timeout=20)
        print(name, "passed", flush=True)


if __name__ == "__main__":
    run("pvd", section("../board/ports/drv_sram.c", "void PVD_IRQHandler(", "\n#endif"), [])
    run("paras",
        section("paras.c", "static enum { SETTING_LEGACY", "static rt_thread_t paras_flash_th")
        + section("paras.c", "static rt_mutex_t paras_wlock", "static void paras_flash_worker_init")
        + section("paras.c", "static void paras_flash_post_running", "static QState paras_initial")
        + section("paras.c", "static QState paras_active(Paras *me, QEvt const * const e) {",
                  "void Paras_ctor(")
        + section("paras.c", "static rt_err_t read_legacy_at_boot", "INIT_ENV_EXPORT"),
        [APP / "config_store.c", APP / "config_store_flashdb.c",
         *(FDB / "src" / f"fdb{part}.c" for part in ("", "_kvdb", "_utils", "_file"))])
    run("can",
        section("canbus.c", "typedef struct {\n    rt_device_t dev;", "static const char *can_dev_names")
        + section("canbus.c", "static CanCbEvt const can_cb_evt", "static QState Canbus_initial")
        + section("canbus.c", "static void process_pending_rx(Canbus *me, CanPort notified_port)\n{",
                  "static inline ml_bool send_one_port")
        + section("canbus.c", "static rt_err_t canbus_rx_callback(rt_device_t dev, rt_size_t size) {",
                  "\n/*====")
        + section("canbus.c", "static QState Canbus_active(Canbus *me, QEvt const * const e) {",
                  "\n/*====")
        + section("detector.c", "static CanRxDrops detector_drops", "static Detector Detector_inst")
        + section("detector.c", "static void Detector_processRx(Detector * const me, CanRxEvt const * const e){",
                  "\n/*====")
        + section("bms.c", "static CanRxDrops bms_drops", "static BMS BMS_inst")
        + section("bms.c", "static uint8_t BMS_calcChecksum(const uint8_t *data, uint8_t len) {",
                  "\n/*====")
        + section("bms.c", "static inline void BMS_parseTemp(BMS * const me, const uint8_t * const data) {",
                  "\n/*===="),
        [APP / "modbus_detector_telemetry.c"])
