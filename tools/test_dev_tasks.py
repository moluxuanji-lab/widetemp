"""Check the versioned IDE contract without a compiler or hardware."""
import hashlib
import io
import json
from pathlib import Path
import re
import runpy
import struct
from tempfile import TemporaryDirectory
import unittest
from contextlib import redirect_stderr
from subprocess import CompletedProcess
from zipfile import ZipFile
from unittest.mock import patch
import xml.etree.ElementTree as ET

if __package__:
    from . import attach, release, probe
else:
    import attach, release, probe

ROOT = Path(__file__).resolve().parents[1]
def config(name):
    return json.loads((ROOT / ".vscode" / name).read_text(encoding="utf-8"))
class Contract(unittest.TestCase):
    profiles = {
        "Debug": ("mingw-debug", "vscode-desktop"),
        "Release": ("mingw-release", "desktop-release"),
        "RelWithDebInfo": ("mingw-relwithdebinfo", "desktop-relwithdebinfo"),
        "MinSizeRel": ("mingw-minsizerel", "desktop-minsizerel"),
    }

    def test_menu(self):
        groups = ("Desktop (Qt)", "Firmware (GCC)", "Firmware (Keil)", "Bootloader (GCC)", "Bootloader (Keil)")
        tasks = config("tasks.json")["tasks"]
        visible = [t for t in tasks if not t.get("hide")]
        labels = {f"{g}: {a}" for g in groups for a in ("Build", "Rebuild", "Clean")}
        labels.add("release")
        labels.update(("Firmware (J-Link): Download", "Bootloader (J-Link): Download"))
        self.assertEqual({t["label"] for t in visible}, labels)
        self.assertEqual(len({t["args"][-1] for t in visible}), len(labels))
        local = next(t for t in visible if t["label"] == "release")
        self.assertEqual(local["args"], ["-3", "-u", "${workspaceFolder}/tools/release.py"])
        self.assertEqual(len(tasks) - len(visible), 7)
        self.assertEqual(len({t["label"] for t in tasks}), len(tasks))

    def test_release_replaces_both_and_preserves_unrelated_files(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            dist = root / "dist"
            dist.mkdir()
            (dist / "notes").write_text("keep")
            for chain in release.CHAINS:
                (dist / chain).mkdir()
                (dist / chain / "obsolete").touch()
                (root / chain).mkdir()
                (root / chain / "new").write_text(chain)
            release.publish(root, dist)
            self.assertTrue((dist / "notes").exists())
            for chain in release.CHAINS:
                self.assertFalse((dist / chain / "obsolete").exists())
                self.assertEqual((dist / chain / "new").read_text(), chain)
            # A failed second rename must roll back both directories.
            (root / "gcc").mkdir()
            with self.assertRaises(OSError):
                release.publish(root, dist)
            for chain in release.CHAINS:
                self.assertEqual((dist / chain / "new").read_text(), chain)

    def test_f5_dispatch(self):
        tasks = {t["label"]: t for t in config("tasks.json")["tasks"]}
        all_launch = config("launch.json")["configurations"]
        self.assertEqual(len(all_launch), 8)
        desktop = {c["name"]: c for c in all_launch if c["type"] == "cppdbg"}
        self.assertEqual(set(desktop), {"Desktop (Qt): "+p for p in self.profiles})
        for profile, (_, folder) in self.profiles.items():
            c = desktop["Desktop (Qt): "+profile]
            task = tasks[c["preLaunchTask"]]
            self.assertEqual(c["program"], "${workspaceFolder}/build/"+folder+"/Widetemp.exe")
            self.assertEqual(c["cwd"], "${workspaceFolder}/build/"+folder)
            self.assertEqual(c["request"], "launch")
            if profile != "Debug":
                self.assertIs(task["hide"], True)
                self.assertEqual(task["args"][-3:], ["desktop", "--profile", profile])
            else:
                self.assertEqual(task["label"], "Desktop (Qt): Build")
                self.assertEqual(task["args"][-1], "desktop")
        launches = {c["name"]: c for c in all_launch if c["type"] == "cortex-debug"}
        self.assertEqual(config("settings.json")["debug.onTaskErrors"], "abort")
        for title, target, suffix in (("Firmware", "application", ""),
                                      ("Bootloader", "bootloader", "-bootloader")):
            prefix = title + " (J-Link): "
            self.assertNotIn(prefix + "Download and Debug", launches)
            folder = "${workspaceFolder}/lince_FireExitingGuisherController" + suffix
            debug = launches[prefix + "Debug"]
            self.assertEqual(debug["cwd"], folder)
            self.assertEqual(debug["executable"], folder + "/build/verify/input.elf")
            self.assertEqual(debug["serverArgs"], ["-noreset", "-noir"])
            self.assertEqual(debug["request"], "attach")
            self.assertEqual(debug["overrideAttachCommands"], [
                "monitor halt", "set trust-readonly-sections off", "source build/verify/read.gdb",
                "symbol-file build/verify/verified.elf"])
            for task, action in ((tasks[debug["preLaunchTask"]], "debug"),
                                 (tasks[prefix + "Download"], "download")):
                self.assertEqual(task["args"], ["-3", "${workspaceFolder}/tools/probe.py", action, target])
                self.assertNotIn("dependsOn", task)

            c = launches[prefix + "Attach"]
            self.assertEqual(c["request"], "attach")
            self.assertEqual(c["cwd"], folder)
            self.assertEqual(c["executable"], folder + "/build/attach/rt-thread.elf")
            self.assertEqual(c["overrideAttachCommands"], [])
            self.assertEqual(c["overrideRestartCommands"], [])
            self.assertEqual(c["serverArgs"], ["-noreset", "-noir", "-nohalt"])
            for name in ("preAttachCommands", "postAttachCommands", "loadFiles", "runToEntryPoint",
                         "postStartSessionCommands", "symbolFiles"):
                self.assertNotIn(name, c)
            verify = tasks[c["preLaunchTask"]]
            self.assertEqual(verify["label"], prefix + "Verify Attach")
            self.assertTrue(verify["hide"])
            self.assertNotIn("dependsOn", verify)
            self.assertEqual((verify["type"], verify["command"]), ("process", "py"))
            self.assertEqual(verify["args"], ["-3", "${workspaceFolder}/tools/attach.py", "select", target])

    def test_gcc_intellisense_preserves_toolchain_layout(self):
        configs = config("c_cpp_properties.json")["configurations"]
        gcc = {c["name"]: c["compilerPath"] for c in configs if c["name"].endswith("(gcc)")}
        compiler = "${workspaceFolder}/.widetemp-tools/armHome/bin/arm-none-eabi-gcc.exe"
        self.assertEqual(gcc, {"Firmware application (gcc)": compiler, "Firmware bootloader (gcc)": compiler})

    def test_arm_aliases_keep_gdb_and_compiler_paths_separate(self):
        links = runpy.run_path(str(ROOT / "tools/dev.py"))["links"]
        with TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            arm = root / "GNU Arm" / "bin"
            arm.mkdir(parents=True)
            tools = dict.fromkeys(("qt", "mingw", "cmake", "jlink", "svd", "armclang", "ninja", "armBin"), "")
            with patch.dict(links.__globals__, ROOT=root), patch("subprocess.run") as run, patch("os.path.samefile", return_value=True):
                links(tools)
                run.assert_not_called()
                links(dict(tools, armBin=str(arm)))
                envs = [call.kwargs["env"] for call in run.call_args_list]
                aliases = {Path(e["WIDETEMP_LINK"]): Path(e["WIDETEMP_DEST"]) for e in envs}
                self.assertEqual(aliases, {root / ".widetemp-tools/armBin": arm,
                                           root / ".widetemp-tools/armHome": arm.parent})

    def test_keil_ac6_intellisense_uses_project_c_settings(self):
        app = "lince_FireExitingGuisherController"
        xml = ET.parse(ROOT / app / "project.uvprojx")
        cc = xml.find("./Targets/Target/TargetOption/TargetArmAds/Cads/VariousControls")
        configs = {c["name"]: c for c in config("c_cpp_properties.json")["configurations"]}
        ac6 = configs["Firmware application (Keil AC6)"]
        self.assertTrue(ac6["compilerPath"].endswith("/armclang/armclang.exe"))
        self.assertEqual(ac6["defines"], [d.strip() for d in cc.findtext("Define").split(",")])
        prefix = "${workspaceFolder}/" + app
        includes = [prefix if p == "." else prefix + "/" + p.replace(chr(92), "/")
                    for p in cc.findtext("IncludePath").split(";")]
        self.assertEqual(ac6["includePath"], list(dict.fromkeys(includes)))
        for target in ("application", "bootloader"):
            gcc = configs["Firmware " + target + " (gcc)"]
            self.assertIn("RT_USING_NEWLIBC", gcc["defines"])
            self.assertNotIn("RT_USING_ARMLIBC", gcc["defines"])

    def test_cmake_uses_same_four_profiles_and_active_target(self):
        obj = json.loads((ROOT / "widetemp-desktop/CMakePresets.json").read_text(encoding="utf-8"))
        base = next(p for p in obj["configurePresets"] if p["name"] == "mingw-base")
        self.assertNotIn("CMAKE_C_COMPILER", base["cacheVariables"])
        self.assertNotIn("CMAKE_CXX_COMPILER", base["cacheVariables"])
        self.assertTrue(base["environment"]["CC"].endswith("/mingw/gcc.exe"))
        self.assertTrue(base["environment"]["CXX"].endswith("/mingw/g++.exe"))
        visible = {p["name"]: p for p in obj["configurePresets"] if not p.get("hidden")}
        self.assertEqual(set(visible), {n for n, _ in self.profiles.values()})
        build = {p["name"]: p["configurePreset"] for p in obj["buildPresets"]}
        self.assertEqual(build, {p: p for p in visible})
        for profile, (preset, folder) in self.profiles.items():
            self.assertEqual(visible[preset]["cacheVariables"], {"CMAKE_BUILD_TYPE": profile})
            self.assertEqual(visible[preset]["binaryDir"], "${sourceDir}/../build/"+folder)
        settings = config("settings.json")
        self.assertEqual(settings["cmake.useCMakePresets"], "always")
        self.assertTrue(settings["cmake.buildBeforeRun"])
        self.assertNotIn("program", settings["cmake.debugConfig"])
        self.assertEqual(settings["cmake.debugConfig"]["MIMode"], "gdb")
    def test_migration_leaves_customized_legacy_presets_untouched(self):
        t = {k: str(Path('example') / k) for k in ('qt','mingw','cmake','ninja')}
        ns = runpy.run_path(str(ROOT/'tools/dev.py'))
        setup = ns['setup']
        with TemporaryDirectory() as tmp:
            setup.__globals__.update(DESK=Path(tmp).resolve(), links=lambda _: None)
            dest = Path(tmp) / 'CMakeUserPresets.json'
            old = ns['old_generated_presets'](t)
            custom=json.loads(json.dumps(old))
            custom['configurePresets'][0]['cacheVariables']['CUSTOM_SETTING'] = 'keep'
            dest.write_text(json.dumps(custom), encoding='utf-8')
            preserved=dest.read_bytes()
            setup(t)
            self.assertEqual(dest.read_bytes(), preserved)
            dest.write_text(json.dumps(old), encoding='utf-8')
            setup(t)
            retired=json.loads(dest.read_text(encoding='utf-8'))
            self.assertEqual(retired['configurePresets'], [])
            self.assertEqual(retired['buildPresets'], [])

    def test_bin_separation(self):
        for name in ("lince_FireExitingGuisherController", "lince_FireExitingGuisherController-bootloader"):
            x = ET.parse(ROOT/name/"project.uvprojx")
            cmd = x.findtext("./Targets/Target/TargetOption/TargetCommonOption/AfterMake/UserProg1Name")
            self.assertTrue(cmd.replace(chr(92), "/").endswith("--output ./build/keil/Obj/rtthread.bin"))
    def test_keil_probe_and_flash_algorithm_match_project(self):
        for folder in ("lince_FireExitingGuisherController", "lince_FireExitingGuisherController-bootloader"):
            project = ET.parse(ROOT / folder / "project.uvprojx")
            self.assertEqual(project.findtext(".//TargetCommonOption/Device"), "STM32F407ZETx")
            opt = ET.parse(ROOT / folder / "project.uvoptx")
            args = next(e.findtext("Name") for e in opt.findall(".//SetRegEntry") if e.findtext("Key") == "JL2CM3")
            self.assertNotRegex(args, r"(?:^| )-U[0-9]+(?: |$)")
            self.assertIn("-FL080000 ", args)  # Total internal flash: 512 KiB.
            self.assertIn("-FF0STM32F4xx_512.FLM", args)
            self.assertIn("$$Device:STM32F407ZETx$", args)
            self.assertNotIn("1024.FLM", args)
    def test_debug_entry_does_not_implicitly_program_flash(self):
        for name in ("lince_FireExitingGuisherController", "lince_FireExitingGuisherController-bootloader"):
            project = ET.parse(ROOT / name / "project.uvprojx")
            options = ET.parse(ROOT / name / "project.uvoptx").find(".//DebugOpt")
            self.assertEqual(project.findtext(".//Utilities/Flash1/UpdateFlashBeforeDebugging"), "0")
            self.assertEqual([options.findtext(k) for k in ("uTrg", "tLdApp", "tGomain")], ["1", "0", "0"])
            ini = ROOT / name / options.findtext("tIfile").replace(chr(92), "/")
            self.assertEqual(ini.resolve(), (ROOT / "tools/keil-attach.ini").resolve())
            self.assertEqual(ini.read_text(encoding="ascii").split(), ["LOAD", "%L", "INCREMENTAL", "NOCODE"])
        attach = [c for c in config("launch.json")["configurations"] if c["name"].endswith(": Attach")]
        self.assertEqual(len(attach), 2)
        for c in attach:
            self.assertTrue({"-noreset", "-nohalt", "-noir"} <= set(c.get("serverArgs", [])))


class FirmwareArtifacts(unittest.TestCase):
    """Tiny ELF fixtures exercise load addresses, not probe or Cortex-Debug behavior."""

    @staticmethod
    def fixture(target):
        start = 0x08020000 if target == "application" else 0x08000000
        entry = start + 9
        ident = bytes.fromhex("7f454c46010101")
        header = struct.pack("<16sHHIIIIIHHHHHH", ident, 2, 40, 1, entry, 52, 116, 0,
                             52, 32, 2, 40, 2, 0)
        text = struct.pack("<III", 0x20001000, entry, 0x12345678)
        data = b"DATA"
        # Initialized RAM lives at VMA 0x20000000, but its LMA belongs in flash.
        ph = struct.pack("<8I", 1, 196, start, start, len(text), len(text), 5, 4)
        ph += struct.pack("<8I", 1, 208, 0x20000000, start + 16, len(data), 64, 6, 4)
        sh = bytes(40) + struct.pack("<10I", 0, 2, 0, 0, 212, 32, 0, 0, 4, 16)
        raw = header + ph + sh + text + data + bytes(32)
        return raw, hashlib.sha256(text + bytes(4) + data).hexdigest()

    def test_release_payload_and_manifest(self):
        for chain, ext in (("gcc", "elf"), ("keil", "axf")):
            with self.subTest(chain=chain), TemporaryDirectory() as tmp:
                base = Path(tmp).resolve()
                out = base / chain
                out.mkdir()
                expected = {"application.rbl": b"ota", release.DESKTOP: b"zip"}
                for target, address in (("application", 0x08020000), ("bootloader", 0x08000000)):
                    raw, _ = self.fixture(target)
                    image = raw[196:208] + bytes(4) + raw[208:212]
                    (base / ("rt-thread." + ext)).write_bytes(raw)
                    binary = base / "rtthread.bin"
                    binary.write_bytes(b"wrong")
                    before = set(out.iterdir())
                    with patch.object(release, "run") as run:
                        with self.assertRaisesRegex(RuntimeError, "payloads differ"):
                            release.collect(out, target, base, ext, "objcopy")
                        run.assert_not_called()
                        self.assertEqual(set(out.iterdir()), before)
                        binary.write_bytes(image)
                        release.collect(out, target, base, ext, "objcopy")
                        hexfile = out / (target + ".hex")
                        run.assert_called_once_with("objcopy", "-I", "binary", "-O", "ihex",
                                                    "--change-addresses", hex(address), binary, hexfile)
                        hexfile.write_bytes(b"hex")
                    expected.update({target + "." + ext: raw, target + ".bin": image, target + ".hex": b"hex"})
                archive = base / release.DESKTOP
                archive.write_bytes(b"zip")
                with self.assertRaisesRegex(RuntimeError, "missing"):
                    release.finish(out, archive)
                ota = out / "application.rbl"
                ota.touch()
                with self.assertRaisesRegex(RuntimeError, "empty"):
                    release.finish(out, archive)
                ota.write_bytes(b"ota")
                extra = out / "stray"
                extra.touch()
                with self.assertRaisesRegex(RuntimeError, "stray"):
                    release.finish(out, archive)
                extra.unlink()
                release.finish(out, archive)
                expected = {(n if n == release.DESKTOP else f"widetemp-{Path(n).stem}-v0.1.0{Path(n).suffix}"): data
                            for n, data in expected.items()}
                sums = "".join(f"{hashlib.sha256(expected[n]).hexdigest()}  {n}\n" for n in sorted(expected))
                self.assertEqual((out / "SHA256SUMS.txt").read_bytes(), sums.encode())

    def test_release_main(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            tools = dict(armBin="arm", scons="scons", keil="UV4", qt=str(root / "qt"),
                         mingw="mingw", ninja="ninja", cmake="cmake")
            for name in ("README.md", "LICENSE", "build/curl/install/LICENSE-libcurl.txt",
                         "qt/translations/qtbase_zh_CN.qm", "qt/translations/qt_zh_CN.qm"):
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"data")
            for suffix in ("", "-bootloader"):
                src = root / (release.dev.APP + suffix)
                src.mkdir()
                (src / "rtconfig.h").write_text("config" + suffix)

            def build(*args, **kwargs):
                if args[0] == "cmake":
                    if args[1] == "--build":
                        args[2].mkdir()
                        (args[2] / "Widetemp.exe").write_bytes(b"exe")
                    else:
                        self.assertIn(f"-DCURL_DIR={root / 'build/curl/install/lib/cmake/CURL'}", args)
                elif args[0] == root / "qt/bin/windeployqt.exe":
                    self.assertIn("--compiler-runtime", args)
                    self.assertIn("--translations", args)
                    for name in ("Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll", "Qt6Network.dll", "Qt6SerialPort.dll",
                                 "platforms/qwindows.dll",
                                 "libstdc++-6.dll", "libgcc_s_seh-1.dll", "libwinpthread-1.dll"):
                        path = args[-1].parent / name
                        path.parent.mkdir(exist_ok=True)
                        path.write_bytes(b"dll")
                elif args[0] == "scons":
                    self.assertEqual(kwargs["env"]["RTT_BUILD"], "release")
                    self.assertEqual(kwargs["env"]["RTT_ROOT"], str(kwargs["cwd"] / "rt-thread"))
                else:
                    self.assertEqual(args[1], root / ".github/scripts/package-ota.py")
                    self.assertEqual(args[2], args[3].parent / "application.bin")
                    self.assertEqual(args[6], args[3].parents[1] / "bootloader/rtconfig.h")
                    self.assertEqual(args[6].read_text(), "config-bootloader")
                    args[3].write_bytes(args[2].read_bytes())

            def rebuild(args, cwd):
                self.assertEqual(args[:3], ["UV4", "-r", "project.uvprojx"])
                log = Path(args[args.index("-o") + 1])
                self.assertEqual(log.parent, cwd)
                log.write_text("build - 0 Error(s),")
                return CompletedProcess(args, 0)

            def collect(out, target, source, ext, objcopy):
                base = out.parent / target
                self.assertEqual(source, base if ext == "elf" else base / "build/keil/Obj")
                for suffix in (ext, "hex", "bin"):
                    (out / f"{target}.{suffix}").write_bytes(out.name.encode())

            with patch.object(release, "ROOT", root), patch.object(release.dev, "prepare_curl"), \
                    patch.dict(release.os.environ, {"WIDETEMP_ALLOW_MISSING_ZLGCAN": "1"}), \
                    patch.object(release.dev, "find_tools", return_value=tools), \
                    patch.object(release, "run", side_effect=build), \
                    patch.object(release, "collect", side_effect=collect), \
                    patch.object(release.subprocess, "run", side_effect=rebuild) as keil:
                release.main()
                self.assertEqual([c.kwargs["cwd"].name for c in keil.call_args_list],
                                 ["application", "bootloader"])
            for chain, symbol in (("gcc", "elf"), ("keil", "axf")):
                out = root / "dist" / chain
                expected = {f"widetemp-{target}-v0.1.0.{ext}" for target in ("application", "bootloader")
                            for ext in ("bin", "hex", symbol)}
                self.assertEqual({p.name for p in out.iterdir()},
                                 expected | {"SHA256SUMS.txt", "widetemp-application-v0.1.0.rbl", release.DESKTOP})
                self.assertEqual((out / "widetemp-application-v0.1.0.rbl").read_bytes(), chain.encode())
                with ZipFile(out / release.DESKTOP) as archive:
                    self.assertEqual(archive.read("Widetemp.exe"), b"exe")
                    self.assertIn("LICENSE-libcurl.txt", archive.namelist())
                    self.assertEqual(archive.read("translations/qtbase_zh_CN.qm"), b"data")
                    self.assertEqual(archive.read("translations/qt_zh_CN.qm"), b"data")

    def test_release_keil_failure(self):
        tools = dict(armBin="arm", scons="scons", keil="UV4")
        for status, report in ((2, "app - 0 Error(s),"), (1, "incomplete"), (0, None)):
            with self.subTest(status=status), TemporaryDirectory() as tmp, patch.object(release, "run"), \
                    patch.object(release.shutil, "copytree"), patch.object(release, "collect") as collect, \
                    patch.object(release.subprocess, "run") as uv4:
                work = Path(tmp)
                (work / "application").mkdir()
                if report:
                    (work / "application/release.log").write_text(report)
                uv4.return_value.returncode = status
                with self.assertRaisesRegex(RuntimeError, "Keil application failed"):
                    release.firmware(work, tools, {})
                collect.assert_called_once()
                self.assertEqual(collect.call_args.args[3], "elf")

    def test_release_desktop_missing_dll_without_source_archive(self):
        required_dlls = (
            "Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll", "Qt6Network.dll", "Qt6SerialPort.dll",
            "platforms/qwindows.dll",
            "libstdc++-6.dll", "libgcc_s_seh-1.dll", "libwinpthread-1.dll",
        )
        for omit in required_dlls:
            for mode in ("missing", "empty"):
                with self.subTest(omit=omit, mode=mode), TemporaryDirectory() as tmp, \
                        patch.object(release, "ROOT", Path(tmp)), \
                        patch.dict(release.os.environ, {"WIDETEMP_ALLOW_MISSING_ZLGCAN": "1"}), \
                        patch.object(release.dev, "prepare_curl"):
                    work = Path(tmp)
                    for name in ("README.md", "LICENSE", "qt/Widetemp.exe",
                                 "build/curl/install/LICENSE-libcurl.txt",
                                 "qt/translations/qtbase_zh_CN.qm", "qt/translations/qt_zh_CN.qm"):
                        path = work / name
                        path.parent.mkdir(exist_ok=True, parents=True)
                        path.write_bytes(b"data")

                    def fake_run(*args, _omit=omit, _mode=mode, **kwargs):
                        if args[0] == work / "qt/bin/windeployqt.exe":
                            out_dir = args[-1].parent
                            for name in required_dlls:
                                if name == _omit and _mode == "missing":
                                    continue
                                dll = out_dir / name
                                dll.parent.mkdir(exist_ok=True, parents=True)
                                dll.write_bytes(b"" if name == _omit else b"dll")

                    with patch.object(release, "run", side_effect=fake_run):
                        with self.assertRaisesRegex(RuntimeError, re.escape(omit)):
                            release.desktop(work, dict(qt=str(work / "qt"), mingw="mingw", cmake="cmake"), {})
                    self.assertEqual((work / "windows/LICENSE-libcurl.txt").read_bytes(), b"data")
                    self.assertFalse((work / release.DESKTOP).exists())

    def test_release_desktop_requires_chinese_translations(self):
        for omit in ("qtbase_zh_CN.qm", "qt_zh_CN.qm"):
            for mode in ("missing", "empty"):
                with self.subTest(omit=omit, mode=mode), TemporaryDirectory() as tmp, \
                        patch.object(release, "ROOT", Path(tmp)), \
                        patch.dict(release.os.environ, {"WIDETEMP_ALLOW_MISSING_ZLGCAN": "1"}), \
                        patch.object(release.dev, "prepare_curl"):
                    work = Path(tmp)
                    for name in ("README.md", "LICENSE", "qt/Widetemp.exe",
                                 "build/curl/install/LICENSE-libcurl.txt"):
                        path = work / name
                        path.parent.mkdir(exist_ok=True, parents=True)
                        path.write_bytes(b"data")
                    for catalog in ("qtbase_zh_CN.qm", "qt_zh_CN.qm"):
                        if catalog == omit:
                            continue
                        path = work / "qt/translations" / catalog
                        path.parent.mkdir(exist_ok=True, parents=True)
                        path.write_bytes(b"qm")
                    if mode == "empty":
                        source = work / "qt/translations" / omit
                        source.write_bytes(b"")

                    def fake_run(*args, **kwargs):
                        if args[0] == work / "qt/bin/windeployqt.exe":
                            out_dir = args[-1].parent
                            for name in ("Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll",
                                         "Qt6Network.dll", "Qt6SerialPort.dll",
                                         "platforms/qwindows.dll",
                                         "libstdc++-6.dll", "libgcc_s_seh-1.dll",
                                         "libwinpthread-1.dll"):
                                dll = out_dir / name
                                dll.parent.mkdir(exist_ok=True, parents=True)
                                dll.write_bytes(b"dll")

                    with patch.object(release, "run", side_effect=fake_run):
                        with self.assertRaisesRegex(RuntimeError, re.escape(omit)):
                            release.desktop(work, dict(qt=str(work / "qt"), mingw="mingw", cmake="cmake"), {})
                    self.assertFalse((work / release.DESKTOP).exists())

    def test_redirected_outputs(self):
        with TemporaryDirectory() as tmp:
            base = Path(tmp).resolve()
            with patch.object(Path, "resolve", return_value=base / "outside"):
                for operation in (probe.prepare_debug, probe.check, attach.select_symbols):
                    with self.assertRaisesRegex(ValueError, "(?i)redirect"):
                        operation(base, "application")
                with self.assertRaisesRegex(RuntimeError, "distribution path"):
                    release.publish(base, base / "dist")
            (base / "dist").write_bytes(b"keep")
            with self.assertRaisesRegex(RuntimeError, "distribution path"):
                release.publish(base, base / "dist")
            self.assertEqual((base / "dist").read_bytes(), b"keep")

    def test_verified_debug_and_download(self):
        for target, (start, _) in attach.SLOTS.items():
            with TemporaryDirectory() as tmp:
                base = Path(tmp).resolve()
                raw, _ = self.fixture(target)
                image = raw[196:208] + bytes(4) + raw[208:212]
                (base / "rt-thread.elf").write_bytes(raw)
                (base / "rtthread.bin").write_bytes(image)
                folder = base / "build/verify"
                folder.mkdir(parents=True)
                for name in ("verified.elf", "flash.bin", "read.gdb"):
                    (folder / name).write_bytes(b"stale")
                probe.prepare_debug(base, target)
                self.assertFalse((folder / "verified.elf").exists() or (folder / "flash.bin").exists())
                self.assertNotIn(b"stale", (folder / "read.gdb").read_bytes())
                self.assertIn(f"shell py -3 ../tools/probe.py check {target}",
                              (folder / "read.gdb").read_text().splitlines())
                self.assertIn(f"{start:#x} {start+len(image):#x}", (folder / "read.gdb").read_text())
                flash = folder / "flash.bin"
                verified = folder / "verified.elf"
                flash.write_bytes(image)
                probe.check(base, target)
                self.assertEqual(verified.read_bytes(), raw)
                (folder / "input.elf").write_bytes(raw + b"changed")
                flash.write_bytes(image)
                with self.assertRaisesRegex(ValueError, "Debug refused"):
                    probe.check(base, target)
                self.assertFalse(verified.exists() or flash.exists())
                (folder / "input.elf").write_bytes(raw)
                flash.write_bytes(image[:-1] + b"X")
                with self.assertRaisesRegex(ValueError, "Flash differs"):
                    probe.check(base, target)
                self.assertFalse(verified.exists() or flash.exists())
                def commander(args, cwd, check):
                    self.assertTrue(check)
                    self.assertEqual(args[:7], ["JLink.exe", "-Device", "STM32F407ZE",
                                                "-If", "SWD", "-Speed", "4000"])
                    self.assertEqual(args[args.index("-ExitOnError")+1], "1")
                    self.assertEqual((cwd / "image.bin").read_bytes(), image)
                    self.assertEqual((cwd / "download.jlink").read_text().splitlines(),
                                     [f"LoadFile image.bin {start:#x}", f"VerifyBin image.bin {start:#x}",
                                      "r", "g", "exit"])
                with patch.object(probe.dev, "find_tools", return_value={"jlink": "server.exe"}), \
                        patch.object(probe.subprocess, "run", side_effect=commander) as run:
                    probe.download(base, target)
                    (base / "rtthread.bin").write_bytes(b"wrong")
                    with self.assertRaises(ValueError):
                        probe.download(base, target)
                    run.assert_called_once()

    def test_attach_selects_unique_matching_payload(self):
        for target in ("application", "bootloader"):
            with TemporaryDirectory() as tmp:
                base = Path(tmp).resolve()
                gcc, _ = self.fixture(target)
                keil = bytearray(gcc)
                struct.pack_into("<I", keil, 24, attach.SLOTS[target][0] + 11)
                keil[204] ^= 1
                (base / "rt-thread.elf").write_bytes(gcc)
                axf = base / "rt-thread.axf"
                axf.write_bytes(keil)
                binary = base / "rtthread.bin"
                staged = base / "build/attach/rt-thread.elf"
                for raw, suffix in ((keil, ".axf"), (gcc, ".elf")):
                    binary.write_bytes(raw[196:208] + bytes(4) + raw[208:212])
                    self.assertEqual(attach.select_symbols(base, target).suffix, suffix)
                    self.assertEqual(staged.read_bytes(), raw)
                axf.write_bytes(gcc)
                with self.assertRaisesRegex(ValueError, "Both"):
                    attach.select_symbols(base, target)
                self.assertFalse(staged.exists())
                binary.write_bytes(b"other")
                with self.assertRaisesRegex(ValueError, "No symbols"):
                    attach.select_symbols(base, target)
                struct.pack_into("<I", keil, 24, 0)
                with self.assertRaisesRegex(ValueError, "outside executable"):
                    attach.image_digest(keil, target, keil=True)

    def test_wrong_slot_ranges_truncation_reset_vector_and_missing_symbols(self):
        import sys
        scripts_dir = str(ROOT / ".github" / "scripts")
        if scripts_dir not in sys.path:
            sys.path.insert(0, scripts_dir)
        import ota_image
        self.assertEqual(attach.SLOTS, ota_image.SLOTS)
        self.assertEqual(attach.SLOTS["application"], (0x08020000, 0x0807FFA0))
        raw, _ = self.fixture("application")
        with self.assertRaises(ValueError):
            attach.image_digest(raw, "bootloader")
        # Tail reservation boundary: 0x0807FFA0 accepted, 0x0807FFA1..0x08080000 rejected.
        at_limit = bytearray(raw)
        struct.pack_into("<I", at_limit, 96, 0x0807FFA0 - 4)
        attach.image_digest(at_limit, "application")
        for pos, value in ((64, 0x08020004), (96, 0x08020004), (96, 0x0807FFA0 - 3),
                           (96, 0x08080000), (100, 200), (160, 0), (200, 0x0802000A)):
            bad = bytearray(raw)
            struct.pack_into("<I", bad, pos, value)
            with self.subTest(pos=pos, value=value), self.assertRaises(ValueError):
                attach.image_digest(bad, "application")
        with self.assertRaises(ValueError):
            attach.image_digest(raw[:-4], "application")

    def test_release_desktop_validates_zlg_sdk_root(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            work = root / "work"
            work.mkdir()
            sdk = root / "zlg"
            (sdk / "kerneldlls").mkdir(parents=True)
            curl_license = root / "build/curl/install/LICENSE-libcurl.txt"
            curl_license.parent.mkdir(parents=True)
            curl_license.write_text("curl", encoding="utf-8")
            readme = root / "README.md"
            readme.write_text("readme", encoding="utf-8")
            lic = root / "LICENSE"
            lic.write_text("license", encoding="utf-8")
            qt_trans = root / "qt/translations"
            qt_trans.mkdir(parents=True)
            for name in ("qtbase_zh_CN.qm", "qt_zh_CN.qm"):
                (qt_trans / name).write_bytes(b"qm")
            deps = (
                "Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll", "Qt6Network.dll", "Qt6SerialPort.dll",
                "platforms/qwindows.dll",
                "libstdc++-6.dll", "libgcc_s_seh-1.dll", "libwinpthread-1.dll",
            )
            tools = {"mingw": str(root / "mingw"), "cmake": "cmake", "qt": str(root / "qt")}

            def run_desktop(case_name, sdk_root=str(sdk), allow_missing=None):
                case_work = work / case_name
                case_work.mkdir()
                environment = dict(release.os.environ)
                environment.pop("ZLGCAN_SDK_ROOT", None)
                environment.pop("WIDETEMP_ALLOW_MISSING_ZLGCAN", None)
                if sdk_root is not None:
                    environment["ZLGCAN_SDK_ROOT"] = sdk_root
                if allow_missing is not None:
                    environment["WIDETEMP_ALLOW_MISSING_ZLGCAN"] = allow_missing
                with patch.object(release, "ROOT", root), \
                     patch.object(release.dev, "prepare_curl"), \
                     patch.object(release, "run", side_effect=lambda *a, **k: (
                         (case_work / "qt").mkdir(parents=True, exist_ok=True),
                         (case_work / "qt/Widetemp.exe").write_bytes(b"exe"),
                     ) if "--build" in a else (
                         [
                             ((case_work / "windows" / rel).parent.mkdir(parents=True, exist_ok=True),
                              (case_work / "windows" / rel).write_bytes(b"dll"))
                             for rel in deps
                         ] if "windeployqt.exe" in str(a[0]) else None
                     )), \
                     patch.dict(release.os.environ, environment, clear=True):
                    release.desktop(case_work, tools, {})
                return case_work

            with self.assertRaisesRegex(RuntimeError, "ZLGCAN_SDK_ROOT"):
                run_desktop("missing-env", sdk_root=None)
            with redirect_stderr(io.StringIO()) as warning:
                no_can = run_desktop("explicit-no-can", sdk_root=None, allow_missing="1")
            self.assertIn("CAN-less", warning.getvalue())
            with ZipFile(no_can / release.DESKTOP) as zf:
                names = set(zf.namelist())
                self.assertNotIn("zlgcan.dll", names)
                self.assertNotIn("kerneldlls/dll_cfg.ini", names)

            # Missing both files -> fails on zlgcan.dll first.
            with self.assertRaisesRegex(RuntimeError, "zlgcan\\.dll"):
                run_desktop("missing-dll")

            import struct
            dll = sdk / "zlgcan.dll"
            for name, data in [("empty", b""), ("invalid", b"zlg")]:
                dll.write_bytes(data)
                with self.assertRaisesRegex(RuntimeError, "zlgcan"):
                    run_desktop(name)

            def pe(machine, magic):
                image = bytearray(512)
                image[:2] = b"MZ"
                struct.pack_into("<I", image, 60, 128)
                struct.pack_into("<4sHH12xHHH", image, 128, b"PE\0\0", machine, 1, 240, 0x2002, magic)
                return image

            for machine, magic in [(0x14C, 0x10B), (0xAA64, 0x20B), (0x8664, 0x10B)]:
                dll.write_bytes(pe(machine, magic))
                with self.assertRaisesRegex(RuntimeError, "x64"):
                    run_desktop(f"bad-{machine}")

            dll.write_bytes(pe(0x8664, 0x20B))
            with self.assertRaisesRegex(RuntimeError, "dll_cfg\\.ini"):
                run_desktop("missing-ini")

            (sdk / "kerneldlls/dll_cfg.ini").write_bytes(b"")
            with self.assertRaisesRegex(RuntimeError, "dll_cfg"):
                run_desktop("empty-ini")
            (sdk / "kerneldlls/dll_cfg.ini").write_text("[cfg]\n", encoding="utf-8")
            with self.assertRaisesRegex(RuntimeError, "USBCAN"):
                run_desktop("missing-driver")
            driver = sdk / "kerneldlls/USBCAN.dll"
            driver.write_bytes(pe(0x14C, 0x10B))
            with self.assertRaisesRegex(RuntimeError, "x64"):
                run_desktop("wrong-driver")
            driver.write_bytes(pe(0x8664, 0x20B))
            (driver.parent / "CANDevCore.dll").write_bytes(pe(0x14C, 0x10B))
            link = driver.parent / "external"
            try:
                link.symlink_to(root, target_is_directory=True)
            except OSError:
                # Windows without developer mode cannot create symlinks.
                with patch.object(Path, "is_symlink", return_value=True):
                    with self.assertRaisesRegex(RuntimeError, "SDK link"):
                        release.validate_zlg_sdk(sdk)
            else:
                with self.assertRaisesRegex(RuntimeError, "SDK link"):
                    release.validate_zlg_sdk(sdk)
                link.unlink()
            case_work = run_desktop("complete")
            with ZipFile(case_work / release.DESKTOP) as zf:
                names = set(zf.namelist())
                self.assertIn("zlgcan.dll", names)
                self.assertIn("kerneldlls/dll_cfg.ini", names)

if __name__ == "__main__":
    unittest.main()
