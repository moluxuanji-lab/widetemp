"""Check the versioned IDE contract without a compiler or hardware."""
import json
import runpy
from tempfile import TemporaryDirectory
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET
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
        self.assertEqual(len(tasks) - len(visible), 3)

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
        for c in (c for c in all_launch if c["type"] == "cortex-debug"):
            g = "Bootloader (GCC)" if "bootloader" in c["executable"] else "Firmware (GCC)"
            self.assertEqual(c["preLaunchTask"], g + ": Build")
            self.assertIn(c["preLaunchTask"], tasks)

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
if __name__ == "__main__":
    unittest.main()
