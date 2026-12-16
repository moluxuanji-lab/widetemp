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

    def test_keil_guards_and_log(self):
        self.dev.update(find_tools=lambda: {"keil": "UV4"}, links=lambda _: None)
        project = self.app / "project.uvprojx"
        obj = self.app / "build/keil/Obj"
        xml = ("<Project><Targets><Target><TargetName>rt-thread</TargetName><TargetOption>"
               "<TargetCommonOption><OutputDirectory>build/keil/Obj</OutputDirectory>"
               "<ListingPath>build/keil/List</ListingPath></TargetCommonOption>"
               "</TargetOption></Target></Targets></Project>")
        with patch("sys.argv", ["dev.py", "app-keil"]), patch("subprocess.run") as run:
            for bad in (xml.replace("rt-thread", "unknown"), xml.replace("build/keil/Obj", "../other"),
                        xml.replace("build/keil/List", "")):
                self.file(project, bad)
                with self.assertRaises(SystemExit):
                    self.dev["main"]()
            run.assert_not_called()
            self.file(project, xml)
            self.file(obj / "rt-thread.axf")
            self.file(obj / "rtthread.bin")
            def uv4(args, **kwargs):
                self.file(Path(args[-1]), summary)
                return subprocess.CompletedProcess(args, 1)
            run.side_effect = uv4
            summary = "unexpected format"
            with self.assertRaisesRegex(SystemExit, "could not be verified"):
                self.dev["main"]()
            summary = '"rt-thread.axf" - 0 Error(s), 98 Warning(s).'
            self.dev["main"]()
            (obj / "rtthread.bin").unlink()
            with self.assertRaisesRegex(SystemExit, "could not be verified"):
                self.dev["main"]()

    def test_curl_identity_and_partial_install(self):
        self.file(self.root / ".github/scripts/build-windows-tftp-curl.ps1")
        cc = self.file(self.root / "bin/gcc.exe")
        curl = self.root / "curl"
        lib = curl / "install/lib/libcurl.a"
        self.file(curl / "install/lib/cmake/CURL/CURLConfig.cmake")
        prepare = self.dev["prepare_curl"]
        with patch("subprocess.run") as run:
            with self.assertRaisesRegex(SystemExit, "Incomplete"):
                prepare(curl, cc, {})
            self.file(lib)
            prepare(curl, cc, {})
            prepare(curl, cc, {})
            self.assertEqual(run.call_count, 2)
            self.file(cc, "new compiler")
            prepare(curl, cc, {})
            self.assertEqual(run.call_count, 3)
            lib.unlink()
            with self.assertRaisesRegex(SystemExit, "Incomplete"):
                prepare(curl, cc, {})


if __name__ == "__main__":
    unittest.main()
