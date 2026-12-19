"""Offline failure-path tests. Never invoke an IDE or touch real build outputs."""
import os
from pathlib import Path
import runpy
import subprocess
import tempfile
import unittest
from unittest.mock import patch


class Guards(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.dev = runpy.run_path(str(Path(__file__).with_name("dev.py")))["main"].__globals__
        self.desk = self.root / "widetemp-desktop"
        self.dev.update(ROOT=self.root, DESK=self.desk)
        self.app = self.root / self.dev["APP"]
        self.boot = self.root / (self.dev["APP"] + "-bootloader")
        self.clean = self.dev["discard_gcc_outputs"]

    def file(self, path, body="keep"):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(body, encoding="utf-8")
        return path

    def test_gcc_clean_scope(self):
        for base in (self.app, self.boot):
            outputs = [self.file(base / n) for n in
                       ("rt-thread.elf", "rtthread.bin", "rt-thread.map", ".sconsign.dblite",
                        "build/kernel/nested/example.o")]
            keep = [self.file(base / n) for n in
                    ("applications/main.c", "build/kernel/x.c", "build/keil/x.o", "other.o")]
            sibling = self.file((self.boot if base == self.app else self.app) / "rtthread.bin")
            with patch("subprocess.check_output", return_value=b"applications/main.c\0"):
                self.assertEqual(self.clean(base), len(outputs))
            self.assertFalse(any(f.exists() for f in outputs))
            self.assertTrue(all(f.read_bytes() == b"keep" for f in keep + [sibling]))

    def test_gcc_clean_checks_all_files_before_removing_any(self):
        first = self.file(self.app / "rt-thread.elf")
        tracked = self.file(self.app / "build/board/tracked.o")
        with self.assertRaisesRegex(SystemExit, "Unexpected"):
            self.clean(self.root)
        with patch("subprocess.check_output", return_value=b"other\0build/board/tracked.o\0"):
            with self.assertRaisesRegex(SystemExit, "Git-tracked"):
                self.clean(self.app)
        for error in (FileNotFoundError("git unavailable"),
                      subprocess.CalledProcessError(128, "git", stderr=b"git ownership")):
            with patch("subprocess.check_output", side_effect=error):
                with self.assertRaisesRegex(SystemExit, "git (ownership|unavailable)"):
                    self.clean(self.app)
        self.assertTrue(first.exists() and tracked.exists())

    @unittest.skipIf(os.name == "nt", "Linux CI creates real symlinks without Windows privileges")
    def test_redirected_cleanup(self):
        outside = self.file(self.root / "external/a.o")
        self.app.mkdir()
        for name in ("build", "build/kernel", "rtthread.bin"):
            link = self.app / name
            link.parent.mkdir(exist_ok=True)
            link.symlink_to(outside if name == "rtthread.bin" else outside.parent)
            with self.assertRaisesRegex(SystemExit, "redirected"):
                self.clean(self.app)
            link.unlink()
        (self.root / ".widetemp-tools").symlink_to(outside.parent)
        with self.assertRaisesRegex(SystemExit, "itself a link"):
            self.dev["links"]({})
        self.assertEqual(outside.read_bytes(), b"keep")

    @unittest.skipUnless(os.name == "nt", "Windows directory junction")
    def test_windows_junction(self):
        outside = self.file(self.root / "external/keep.o")
        self.app.mkdir()
        for link in (self.app / "build", self.root / ".widetemp-tools"):
            subprocess.run(["powershell.exe", "-NoProfile", "-Command",
                            "$ErrorActionPreference='Stop'; New-Item -ItemType Junction "
                            "-Path $env:LINK -Target $env:DEST | Out-Null"],
                           env=dict(os.environ, LINK=str(link), DEST=str(outside.parent)), check=True)
        with self.assertRaisesRegex(SystemExit, "redirected"):
            self.clean(self.app)
        with self.assertRaisesRegex(SystemExit, "itself a link"):
            self.dev["links"]({})
        self.assertEqual(outside.read_bytes(), b"keep")

    def test_keil_redirected_directories(self):
        outside = self.file(self.root / "external/rt-thread.map")
        obj = self.file(outside.parent / "rt-thread.axf")
        for name in ("Obj", "List"):
            link = self.app / "build/keil" / name
            link.parent.mkdir(parents=True, exist_ok=True)
            if os.name == "nt":
                subprocess.run(["powershell.exe", "-NoProfile", "-Command",
                                "$ErrorActionPreference='Stop'; New-Item -ItemType Junction "
                                "-Path $env:LINK -Target $env:DEST | Out-Null"],
                               env=dict(os.environ, LINK=str(link), DEST=str(outside.parent)), check=True)
            else:
                link.symlink_to(outside.parent)
            with self.assertRaisesRegex(SystemExit, "redirected Keil"):
                self.dev["discard_keil_outputs"](self.app)
            if os.name == "nt":
                link.rmdir()
            else:
                link.unlink()
            self.assertEqual(outside.read_bytes(), b"keep")
            self.assertEqual(obj.read_bytes(), b"keep")

    @unittest.skipIf(os.name == "nt", "Linux CI creates file symlinks")
    def test_keil_redirected_files(self):
        outside = self.file(self.root / "external/image")
        original = self.file(self.app / "build/keil/Obj/rt-thread.axf")
        for path in (self.app / "rt-thread.axf", original.parent / "other.o"):
            path.symlink_to(outside)
            with self.assertRaisesRegex(SystemExit, "redirected"):
                self.dev["discard_keil_outputs"](self.app)
            path.unlink()
            self.assertEqual(original.read_bytes(), b"keep")
            self.assertEqual(outside.read_bytes(), b"keep")

    def test_desktop_clean(self):
        out = self.root / "build/vscode-desktop"
        clean = self.dev["clean_desktop"]
        tools = {"ninja": "ninja"}
        self.file(out / "build.ninja")
        with patch("subprocess.run") as run, patch("subprocess.check_output") as query:
            with self.assertRaisesRegex(SystemExit, "incomplete"):
                clean(tools)
            cache = ("CMAKE_HOME_DIRECTORY:INTERNAL=" + str(self.desk) +
                     "\nCMAKE_CACHEFILE_DIR:INTERNAL=" + str(out) +
                     "\nCMAKE_GENERATOR:INTERNAL=Ninja")
            for bad in (cache.replace("Ninja", "Make"), cache.replace("widetemp-desktop", "foreign")):
                self.file(out / "CMakeCache.txt", bad)
                with self.assertRaisesRegex(SystemExit, "different project"):
                    clean(tools)
            query.assert_not_called()
            self.file(out / "CMakeCache.txt", cache)
            for row in ("bad format", "../foreign: CXX", ": rule", "a: "):
                query.return_value = row
                with self.assertRaises(SystemExit):
                    clean(tools)
            run.assert_not_called()
            query.return_value = "all: phony\nmain.obj: CXX"
            clean(tools)
            run.assert_called_once_with(["ninja", "-C", str(out), "-t", "clean"], check=True)

    def test_alias_mismatch(self):
        tools = dict.fromkeys(("qt", "mingw", "cmake", "jlink", "svd", "armclang", "ninja", "armBin"), "")
        tools["qt"] = str(self.root / "real")
        Path(tools["qt"]).mkdir()
        link = self.root / ".widetemp-tools/qt"
        with patch("subprocess.run") as run:
            run.side_effect = lambda *a, **kw: link.mkdir()
            with self.assertRaisesRegex(SystemExit, "alias mismatch"):
                self.dev["links"](tools)
            with self.assertRaisesRegex(SystemExit, "refusing to replace"):
                self.dev["links"](tools)
            run.assert_called_once()
            self.assertTrue(link.is_dir())

    def test_bad_override_and_presets(self):
        fallback = self.file(self.root / "good")
        with patch.dict(os.environ, WIDETEMP_TEST=str(self.root / "absent")), patch("sys.stderr") as err:
            self.assertEqual(self.dev["paths"]("WIDETEMP_TEST", [fallback]), "")
            self.assertIn("WIDETEMP_TEST", str(err.write.call_args_list))
        bad = self.file(self.desk / "CMakeUserPresets.json", "{")
        with self.assertRaisesRegex(SystemExit, "repair"):
            self.dev["read_presets"](bad)
        self.assertEqual(bad.read_bytes(), b"{")

    def test_keil_clean_scope(self):
        clean = self.dev["discard_keil_outputs"]
        out = self.app / "build/keil"
        generated = [self.file(out / name) for name in (
            "Obj/main.o", "Obj/main.d", "Obj/main.crf", "Obj/rt-thread.axf",
            "Obj/rtthread.bin", "Obj/rt-thread.build_log.htm", "List/rt-thread.map")]
        keep = [self.file(p) for p in (out / "Obj/notes.txt",
                                      self.boot / "build/keil/Obj/main.o")]
        gcc = self.file(self.app / "rtthread.bin", "gcc")
        with patch("subprocess.check_output", return_value=b"build/keil/Obj/main.o\0"):
            with self.assertRaisesRegex(SystemExit, "Git-tracked"):
                clean(self.app)
        self.assertTrue(all(p.exists() for p in generated))
        with patch("subprocess.check_output", return_value=b""):
            self.assertEqual(clean(self.app), len(generated))
            self.assertEqual(clean(self.app), 0)
        self.assertFalse(any(p.exists() for p in generated))
        self.assertTrue(all(p.exists() for p in keep))
        self.assertEqual(gcc.read_bytes(), b"gcc")

    def test_keil_root_bin(self):
        for base in (self.app, self.boot):
            image = self.file(base / "build/keil/Obj/rtthread.bin", "keil")
            root = self.file(base / "rtthread.bin", "gcc")
            self.dev["publish_artifact"](base, image)
            self.assertEqual(root.read_bytes(), b"keil")
            with patch("subprocess.check_output", return_value=b""):
                self.clean(base)
                self.assertTrue(root.exists())
                self.dev["discard_keil_outputs"](base)
                self.assertFalse(root.exists())

    def test_keil_guards_and_log(self):
        self.dev.update(find_tools=lambda: {"keil": "UV4"}, links=lambda _: None)
        project = self.app / "project.uvprojx"
        obj = self.app / "build/keil/Obj"
        xml = ("<Project><Targets><Target><TargetName>rt-thread</TargetName><TargetOption>"
               "<TargetCommonOption><OutputDirectory>build/keil/Obj</OutputDirectory>"
               "<ListingPath>build/keil/List</ListingPath></TargetCommonOption>"
               "</TargetOption></Target></Targets></Project>")
        with patch("sys.argv", ["dev.py", "app-keil-build"]), patch("subprocess.run") as run:
            for bad, reason in (
                (xml.replace("rt-thread", "unknown"), "unknown Keil project layout"),
                (xml.replace("build/keil/Obj", "../other"), "redirects outside its target"),
                (xml.replace("build/keil/List", ""), "incomplete Keil output settings"),
                (xml.replace("TargetCommonOption", "Absent"), "incomplete Keil output settings"),
            ):
                self.file(project, bad)
                with self.subTest(reason=reason), self.assertRaisesRegex(SystemExit, reason):
                    self.dev["main"]()
            run.assert_not_called()
            self.file(project, xml)
            self.file(obj / "rt-thread.axf", "symbols")
            self.file(obj / "rtthread.bin", "image")
            def uv4(args, **kwargs):
                self.file(Path(args[-1]), summary)
                return subprocess.CompletedProcess(args, 1)
            run.side_effect = uv4
            summary = "unexpected format"
            with self.assertRaisesRegex(SystemExit, "could not be verified"):
                self.dev["main"]()
            summary = 'compiling main.c...\n' + '...\n'*5 + '"rt-thread.axf" - 0 Error(s), 98 Warning(s).'
            with patch("builtins.print") as output:
                self.dev["main"]()
                self.assertIn("compiling main.c", str(output.call_args_list))
            self.assertEqual(run.call_args.args[0][1], "-b")
            self.assertEqual((self.app / "rtthread.bin").read_bytes(), b"image")
            self.assertEqual((self.app / "rt-thread.axf").read_bytes(), b"symbols")
            (obj / "rtthread.bin").unlink()
            with self.assertRaisesRegex(SystemExit, "could not be verified"):
                self.dev["main"]()
            self.file(obj / "rtthread.bin", "image")
            with patch("sys.argv", ["dev.py", "app-keil"]), patch("subprocess.check_output", return_value=b""):
                with self.assertRaisesRegex(SystemExit, "could not be verified"):
                    self.dev["main"]()
                self.assertEqual(run.call_args.args[0][1], "-r")
                self.assertFalse((obj / "rt-thread.axf").exists())
                self.assertFalse((self.app / "rt-thread.axf").exists())

        for prefix, base in (("app", self.app), ("boot", self.boot)):
            artifact = self.file(base / "build/keil/Obj/main.o")
            notes = self.file(base / "build/keil/Obj/notes.txt")
            with patch("sys.argv", ["dev.py", prefix + "-keil-clean"]), patch("subprocess.run") as run, \
                    patch("subprocess.check_output", return_value=b""):
                self.file(base / project.name, xml.replace("build/keil/Obj", "../other"))
                with self.assertRaisesRegex(SystemExit, "redirects"):
                    self.dev["main"]()
                self.assertTrue(artifact.exists())
                self.file(base / project.name, xml)
                self.dev["main"]()
                self.assertFalse(artifact.exists())
                self.assertTrue(notes.exists())
                run.assert_not_called()

    @patch("datetime.datetime")
    def test_gcc_bin_after_scons(self, clock):
        clock.now.return_value.strftime.return_value = "20261218-003250-553283"
        self.dev.update(find_tools=lambda: {"scons": "scons", "armBin": str(self.root / "arm")},
                        links=lambda _: None)
        for action, base in (("app", self.app), ("boot", self.boot),
                             ("app-rebuild", self.app), ("boot-rebuild", self.boot)):
            for case in ("keil", "missing", "same", "relinked"):
                binary = base / "rtthread.bin"
                elf = self.file(base / "rt-thread.elf", "old")
                (base / "build").mkdir(exist_ok=True)
                binary.unlink(missing_ok=True)
                if case != "missing":
                    self.file(binary, "gcc" if case == "same" else "keil")
                    self.file(base / "build/keil/Obj/rtthread.bin", binary.read_text())
                    os.utime(binary, (100, 100))

                def output(args, **kwargs):
                    return "10.3.1" if kwargs.get("text") else b""

                def compile_target(args, cwd, **kwargs):
                    self.assertEqual(cwd, base)
                    self.assertEqual(elf.exists(), not action.endswith("-rebuild"))
                    self.file(elf, "new")
                    if case == "relinked":
                        self.file(binary, "gcc")
                        os.utime(binary, (200, 200))
                    return proc

                def objcopy(args, cwd, check):
                    self.assertEqual(cwd, base)
                    self.assertTrue(check)
                    self.assertEqual(args[1:4], ["-O", "binary", "rt-thread.elf"])
                    self.file(Path(args[-1]), "gcc")

                with self.subTest(action=action, case=case), patch("sys.argv", ["dev.py", action]), \
                        patch("subprocess.check_output", side_effect=output), patch("builtins.print"), \
                        patch("subprocess.Popen") as popen, patch("subprocess.run", side_effect=objcopy) as run:
                    proc = popen.return_value
                    proc.__enter__.return_value.stdout = []
                    proc.__enter__.return_value.wait.return_value = 0
                    popen.side_effect = compile_target
                    self.dev["main"]()
                    popen.assert_called_once()
                    self.assertEqual(run.call_count, int(case != "relinked"))
                    self.assertEqual(binary.read_bytes(), b"gcc")
                    if case == "same":
                        self.assertEqual(binary.stat().st_mtime, 100)

        self.assertEqual(len(list((self.root / "build/ide-logs").glob("*.log"))), 16)

    def test_artifact_publication_guards(self):
        dest = self.file(self.app / "rtthread.bin")
        source = self.app / "build/rtthread.bin"
        publish = self.dev["publish_artifact"]
        for value in (None, ""):
            if value is not None:
                self.file(source, value)
            with self.assertRaisesRegex(SystemExit, "Missing or empty"):
                publish(self.app, source)
        self.file(source, "new")
        with patch.object(Path, "resolve", return_value=self.root), self.assertRaisesRegex(SystemExit, "redirected"):
            publish(self.app, source)
        self.assertEqual(dest.read_bytes(), b"keep")

    def test_qt_root(self):
        with patch.dict(os.environ, {"SystemDrive": str(self.root), "WIDETEMP_QT_ROOT": "",
                                     "USERPROFILE": str(self.root), "HOME": str(self.root)}, clear=True):
            qt = self.root / "Qt/6.12.0/mingw_64"
            self.file(qt / "bin/Qt6Core.dll")
            self.assertEqual(self.dev["find_tools"]()["qt"], str(qt))
            os.environ["WIDETEMP_QT_ROOT"] = str(self.root / "typo")
            with patch("sys.stderr") as err:
                self.assertFalse(self.dev["find_tools"]()["qt"])
                self.assertIn("WIDETEMP_QT_ROOT", str(err.write.call_args_list))

    def test_curl_identity_and_partial_install(self):
        script = self.file(self.root / ".github/scripts/build-windows-tftp-curl.ps1")
        cc = self.file(self.root / "bin/gcc.exe")
        curl = self.root / "curl"
        stamp = curl / "compiler.json"
        lib = curl / "install/lib/libcurl.a"
        prepare = self.dev["prepare_curl"]
        env = {"PATH": "test"}
        stages = set()

        def build(args, **kwargs):
            self.assertEqual(kwargs, dict(env=env, cwd=self.root, check=True))
            self.assertEqual(stamp.read_bytes(), b"")
            stage = Path(args[5])
            self.assertEqual(stage.parent, curl)
            self.assertNotIn(stage, stages)
            self.assertEqual(list(stage.iterdir()), [])
            stages.add(stage)
            self.assertEqual(args[1:], ["-NoProfile", "-File", str(script), "-WorkDirectory",
                                        str(stage), "-ArchiveDirectory", str(curl), "-CCompiler", str(cc)])
            self.file(stage / "install/LICENSE-libcurl.txt")
            self.file(stage / "install/lib/cmake/CURL/CURLConfig.cmake")
            self.file(stage / "install/lib/libcurl.a", str(len(stages)))

        with patch("subprocess.run", side_effect=build) as run:
            self.file(curl / "build/CMakeCache.txt", "old source")
            prepare(curl, cc, env)
            self.assertTrue(stamp.read_bytes())
            prepare(curl, cc, env)
            run.assert_called_once()
            self.file(cc, "new compiler")
            prepare(curl, cc, env)
            cc = self.file(self.root / "other/gcc.exe", "new compiler")
            prepare(curl, cc, env)
            self.file(script, "new version")
            prepare(curl, cc, env)
            self.assertEqual(lib.read_bytes(), b"4")
            lib.write_bytes(b"")
            prepare(curl, cc, env)
            self.assertEqual(lib.read_bytes(), b"5")
            self.file(script, "interrupted")
            run.side_effect = subprocess.CalledProcessError(1, "powershell")
            with self.assertRaisesRegex(SystemExit, "build-windows-tftp-curl.ps1"):
                prepare(curl, cc, env)
            self.assertEqual(stamp.read_bytes(), b"")
            run.side_effect = None
            with self.assertRaisesRegex(SystemExit, "Incomplete"):
                prepare(curl, cc, env)
            self.assertEqual(stamp.read_bytes(), b"")
            run.side_effect = build
            prepare(curl, cc, env)
            self.assertEqual(lib.read_bytes(), b"6")
            self.file(script, "changed before build")
            def changing_build(args, **kwargs):
                build(args, **kwargs)
                self.file(cc, "changed during build")
            run.side_effect = changing_build
            with self.assertRaisesRegex(SystemExit, "changed during build"):
                prepare(curl, cc, env)
            self.assertEqual(stamp.read_bytes(), b"")
            self.assertEqual(lib.read_bytes(), b"6")
            run.side_effect = build
            prepare(curl, cc, env)
            (curl / "install/LICENSE-libcurl.txt").unlink()
            prepare(curl, cc, env)
            prepare(curl, cc, env)
            self.assertEqual(lib.read_bytes(), b"9")
            script.unlink()
            with self.assertRaisesRegex(SystemExit, "build-windows-tftp-curl.ps1"):
                prepare(curl, cc, env)

    def test_curl_redirects(self):
        cc = self.file(self.root / "gcc.exe")
        self.file(self.root / ".github/scripts/build-windows-tftp-curl.ps1")
        curl = self.root / "curl"
        resolve = Path.resolve
        for name in (".", "build", "compiler.json", "install/lib/libcurl.a", "install/LICENSE-libcurl.txt",
                     "install/lib/cmake/CURL/CURLConfig.cmake"):
            def redirect(path):
                return self.root / "outside" if path == curl / name else resolve(path)
            with self.subTest(name=name), patch.object(Path, "resolve", redirect), patch("subprocess.run") as run:
                with self.assertRaisesRegex(SystemExit, "redirected curl cache"):
                    self.dev["prepare_curl"](curl, cc, {})
                run.assert_not_called()


if __name__ == "__main__":
    unittest.main()
