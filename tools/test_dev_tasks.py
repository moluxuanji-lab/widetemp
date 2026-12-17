"""Check the versioned IDE contract without a compiler or hardware."""
import hashlib
import json
from pathlib import Path
import runpy
import struct
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET

if __package__:
    from . import attach
else:
    import attach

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
        self.assertEqual(len(visible), 15)
        self.assertEqual({t["label"] for t in visible}, {f"{g}: {a}" for g in groups for a in ("Build", "Rebuild", "Clean")})
        self.assertEqual(len({t["args"][-1] for t in visible}), 15)
        self.assertEqual(len(tasks) - len(visible), 5)
        self.assertEqual(len({t["label"] for t in tasks}), len(tasks))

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
            program = launches[prefix + "Download and Debug"]
            self.assertEqual(program["request"], "launch")
            self.assertEqual(program["preLaunchTask"], title + " (GCC): Build")
            self.assertIn(program["preLaunchTask"], tasks)
            self.assertEqual(program["executable"],
                             "${workspaceFolder}/lince_FireExitingGuisherController" + suffix + "/rt-thread.elf")
            self.assertEqual(program["runToEntryPoint"], "main")

            c = launches[prefix + "Attach"]
            self.assertEqual(c["request"], "attach")
            self.assertEqual(c["executable"], program["executable"])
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
            folder = program["executable"].rsplit("/", 1)[0]
            self.assertEqual(verify["args"], ["-3", "${workspaceFolder}/tools/attach.py", "pair", target,
                                              c["executable"], folder + "/rtthread.bin"])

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
        attach = [c for c in config("launch.json")["configurations"] if c.get("request") == "attach"]
        self.assertEqual(len(attach), 2)
        for c in attach:
            self.assertTrue({"-noreset", "-nohalt", "-noir"} <= set(c.get("serverArgs", [])))


class AttachBinding(unittest.TestCase):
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

    def test_bind_preserves_the_original_and_separates_targets(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            source = root / "reused elf.elf"
            for target in ("application", "bootloader"):
                raw, expected = self.fixture(target)
                source.write_bytes(raw)
                attach.bind(root, target, source, expected.upper())
            source.write_bytes(b"fresh local build")
            for target in ("application", "bootloader"):
                raw, expected = self.fixture(target)
                pin = attach.check(root, target)
                self.assertEqual(pin["elf_sha256"], hashlib.sha256(raw).hexdigest())
                self.assertEqual(pin["bin_sha256"], expected)

    def test_rebind_failure_does_not_fall_back_to_old_symbols(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            source = root / "original.elf"
            raw, expected = self.fixture("application")
            source.write_bytes(raw)
            attach.bind(root, "application", source, expected)
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                attach.bind(root, "application", source, "0" * 64)
            with self.assertRaises(ValueError):
                attach.check(root, "application")

    def test_tampered_symbols_even_with_unchanged_flash_bytes(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            source = root / "original.elf"
            raw, expected = self.fixture("bootloader")
            source.write_bytes(raw)
            attach.bind(root, "bootloader", source, expected)
            elf, _ = attach.locations(root, "bootloader")
            elf.write_bytes(raw[:-1] + b"X")
            self.assertEqual(attach.image_digest(elf.read_bytes(), "bootloader"), expected)
            with self.assertRaises(ValueError):
                attach.check(root, "bootloader")

    def test_wrong_slot_ranges_truncation_reset_vector_and_missing_symbols(self):
        raw, _ = self.fixture("application")
        with self.assertRaises(ValueError):
            attach.image_digest(raw, "bootloader")
        for pos, value in ((64, 0x08020004), (96, 0x08020004), (96, 0x08080000),
                           (100, 200), (160, 0), (200, 0x0802000A)):
            bad = bytearray(raw)
            struct.pack_into("<I", bad, pos, value)
            with self.subTest(pos=pos, value=value), self.assertRaises(ValueError):
                attach.image_digest(bad, "application")
        with self.assertRaises(ValueError):
            attach.image_digest(raw[:-4], "application")

    def test_refuse_redirected_or_missing_binding(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            with self.assertRaises(FileNotFoundError):
                attach.check(root, "application")
            with patch.object(Path, "is_symlink", return_value=True):
                with self.assertRaisesRegex(ValueError, "redirected"):
                    attach.locations(root, "application")


if __name__ == "__main__":
    unittest.main()
