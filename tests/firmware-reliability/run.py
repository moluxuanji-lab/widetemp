"""Run the firmware handlers on a host, with no device or network access."""
import os
from pathlib import Path
import re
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


def run(name, source, dependencies, extra_flags=()):
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        (work / (name + ".inc")).write_bytes(source)
        exe = work / (name + ".exe")
        subprocess.run([os.environ.get("CC", "gcc"), "-std=c11", "-Wall", "-Wextra",
                        "-Werror=implicit-function-declaration", "-Wno-unused-parameter",
                        *extra_flags,
                        "-I", work, "-I", HERE, "-I", APP, "-I", FDB / "inc",
                        HERE / (name + ".c"), *dependencies, "-o", exe], check=True)
        subprocess.run([exe], cwd=work, check=True, timeout=20)
        print(name, "passed", flush=True)


if __name__ == "__main__":
    sfud = "../rt-thread/components/drivers/spi/sfud/"
    storage_src = (
        section("../board/ports/drv_sram.c", "#ifdef RT_USING_MEMHEAP_AS_HEAP\nstatic struct rt_memheap",
                "static SRAM_HandleTypeDef")
        + section("../board/ports/spi_flash_init.c", "static sfud_err (*bus_wr)", "static int rt_hw_spi_flash_init")
        + section(sfud + "inc/sfud_def.h", "#define SFUD_RETRY_PROCESS", "/* software version")
        + section(sfud + "src/sfud.c", "static sfud_err wait_busy(const sfud_flash *flash) {",
                  "static void make_address_byte_array")
    )
    run("storage", storage_src, [], ["-DBSP_SRAM_HEAP_RESERVE=8192", "-DRT_ALIGN_SIZE=8"])
    run("storage", storage_src, [], ["-DBSP_SRAM_HEAP_RESERVE=0", "-DRT_ALIGN_SIZE=8"])
    run("pvd", section("../board/ports/drv_sram.c", "void PVD_IRQHandler(", "\n#endif"), [])
    run("paras",
        section("paras.c", "static enum { SETTING_LEGACY", "static rt_thread_t paras_flash_th")
        + section("paras.c", "static rt_mutex_t paras_wlock", "static void paras_flash_worker_init")
        + section("paras.c", "static void paras_flash_post_running", "static QState paras_initial")
        + section("paras.c", "static QState paras_active(Paras *me, QEvt const * const e) {",
                  "void Paras_ctor(")
        + section("paras.c", "static rt_err_t read_legacy_at_boot", "INIT_ENV_EXPORT")
        + section("paras.c", "void __wrap_rt_hw_cpu_reset(void)", "\n}") + b"}\n"
        + section("paras_shell.c", "static bool parse_setting_word(", "static void paras(int argc"),
        [APP / "config_store.c", APP / "config_store_flashdb.c",
         *(FDB / "src" / f"fdb{part}.c" for part in ("", "_kvdb", "_utils", "_file"))],
        ["-Wl,--wrap=fdb_kv_set_blob", "-Wl,--wrap=fdb_blob_read"])
    run("can",
        section("canbus.c", "typedef struct {\n    rt_device_t dev;", "static const char *can_dev_names")
        + section("canbus.c", "static CanCbEvt const can_cb_evt", "static QState Canbus_initial")
        + section("canbus.c", "static void process_pending_rx(Canbus *me, CanPort notified_port)\n{",
                  "static inline ml_bool send_one_port")
        + section("canbus.c", "static rt_err_t canbus_rx_callback(rt_device_t dev, rt_size_t size) {",
                  "\n/*====")
        + section("canbus.c", "static QState Canbus_active(Canbus *me, QEvt const * const e) {",
                  "\n/*====")
        + section("detector.c", "static uint8_t installed_count", "static CanRxDrops detector_drops")
        + section("detector.c", "static CanRxDrops detector_drops", "static Detector Detector_inst")
        + section("detector.c", "static uint8_t Detector_shouldBeMasked(Detector * const me, uint8_t idx){", "\n/*====")
        + section("detector.c", "static void Detector_processRx(Detector * const me, CanRxEvt const * const e){",
                  "\n/*====")
        + section("bms.c", "static CanRxDrops bms_drops", "static BMS BMS_inst")
        + section("bms.c", "static void BMS_processPollTx(BMS * const me) {", "\n/*====")
        + section("bms.c", "static inline void BMS_parseTemp(BMS * const me, const uint8_t * const data) {",
                  "\n/*====")
        + section("bms.c", "static void BMS_updateDetectorSummary(BMS * const me) {",
                  "\n/*===="),
        [APP / "modbus_detector_telemetry.c", APP / "bms_codec.c"])

    # Exercise actual application barrier callbacks, crash-record lifecycle,
    # syswatch hook, and USB flush failure handling behind deterministic doubles.
    log_control_src = (
        section("app.c", "typedef struct {\n    uint32_t magic;\n    uint32_t reason;", "/* Only the normal async consumer")
        + b"static AppRebootRecord retained_reboot;\nstatic AppAssertRecord retained_assert;\n"
        + b"static AppAliveSentinel retained_alive;\n"
        + b"#define APP_REBOOT_CCM_ADDR ((uintptr_t)&retained_reboot)\n"
        + b"#define APP_ASSERT_CCM_ADDR ((uintptr_t)&retained_assert)\n"
        + b"#define APP_ALIVE_CCM_ADDR ((uintptr_t)&retained_alive)\n"
        + b"#define APP_REBOOT_MAGIC 0x52425452UL\n#define APP_ASSERT_MAGIC 0x41535254UL\n"
        + b"#define APP_ALIVE_MAGIC 0x414C4956UL\n"
        + section("app.c", "/* Only the normal async consumer", "rt_bool_t App_isLogReady")
        + section("app.c", "static uint32_t app_crc32", "static void app_assert_hook")
        + section("app.c", "static void app_finish_boot_records(void) {", "static void app_append_rst_flag")
        + section("app.c", "#ifdef PKG_USING_SYSWATCH\nstatic void app_syswatch_hook(syswatch_event_t eid, rt_thread_t t) {",
                  "\n#ifdef RT_USING_NETDEV")
        + section("logxfer.c", "static void copy_logs_worker(LogXfer *me) {",
                  "/* ======================== Worker thread")
    )
    run("log_control", log_control_src, [])

    # These integration entry points cannot expose stale exports if the
    # barrier failed, and the assertion hook runs before ENV init.
    app_src = (APP / "app.c").read_text(encoding="utf-8")
    assert "INIT_PREV_EXPORT(app_install_assert_hook)" in app_src
    assert_hook = app_src[app_src.index("static void app_assert_hook("):
                          app_src.index("static int app_install_assert_hook(")]
    assert assert_hook.index("app_record_assert_ccm(") < assert_hook.index("s_app_log_ready")
    # ulog_be.h pulls in ulog_def.h, which locks LOG_TAG to "NO_TAG" if DBG_TAG
    # and rtdbg.h have not already been processed. app_sys_output matches "app".
    assert app_src.index('#define DBG_TAG     "app"') < app_src.index("#include <rtdbg.h>")
    assert app_src.index("#include <rtdbg.h>") < app_src.index("#include <ulog_be.h>")
    tftp_src = (APP / "tftp_service.c").read_text(encoding="utf-8")
    read_path = tftp_src.index("tftp_policy_requires_log_flush(session->is_write != RT_FALSE, session->path)")
    assert read_path < tftp_src.index("if (tftp_policy_is_log_index(session->path))", read_path)
    guard = tftp_src[read_path:tftp_src.index("/* TFTP client calls", read_path)]
    assert "App_ulogFlush(1000) != RT_EOK" in guard and "goto _fail;" in guard
    usb_src = (APP / "logxfer.c").read_text(encoding="utf-8")
    worker = usb_src[usb_src.index("static void copy_logs_worker"):usb_src.index("/* ======================== Worker thread")]
    assert worker.index("App_ulogFlush(1500) != RT_EOK") < worker.index("copy_one_set(")
    assert "me->abort = RT_TRUE;" in worker[:worker.index("copy_one_set(")]
    assert "return;" in worker[:worker.index("copy_one_set(")]
    print("log_export_and_early_assert_hooks passed", flush=True)

    # P3-8: shell configuration persistence must rely on the static shell
    # priority instead of mutating current_priority at runtime.
    rtconfig = (FW / "rtconfig.h").read_text(encoding="utf-8", errors="replace")
    match = re.search(r"^#define\s+FINSH_THREAD_PRIORITY\s+(\d+)", rtconfig, re.M)
    assert match and int(match.group(1)) == 25, "FINSH_THREAD_PRIORITY must be 25"
    shell_src = (APP / "paras_shell.c").read_text(encoding="utf-8", errors="replace")
    for forbidden in ("current_priority", "RT_THREAD_CTRL_CHANGE_PRIORITY", "rt_thread_control"):
        assert forbidden not in shell_src, f"paras_shell.c must not use {forbidden}"
    print("shell_priority_config passed", flush=True)

    for base in ("lince_FireExitingGuisherController",
                 "lince_FireExitingGuisherController-bootloader"):
        project_dir = HERE.parents[1] / base
        manifest = (project_dir / "project.uvprojx").read_text(encoding="utf-8", errors="replace")
        for source in sorted((project_dir / "applications").glob("*.c")):
            entry = "applications\\" + source.name
            assert entry in manifest, f"{base}/project.uvprojx missing {entry}"
    print("keil_project_manifest passed", flush=True)
