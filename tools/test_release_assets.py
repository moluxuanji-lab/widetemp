"""Check the release asset verifier and the workflow hardening rules offline."""
import importlib.util
import io
import re
import struct
import tempfile
import unittest
import zipfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from zlib import crc32

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location(
    "verify_release_assets", ROOT / ".github" / "scripts" / "verify-release-assets.py")
verify = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(verify)

VERSION = "v1.2.3"
PRODUCT = "WTEMP01"


def crc(data):
    return crc32(data) & 0xFFFFFFFF


def build_rbl(app, version=VERSION, product=PRODUCT, part="app", raw_size=None,
              payload=None, corrupt_header=False, corrupt_payload=False):
    payload = bytes(range(64)) if payload is None else payload
    package_crc = crc(payload) ^ (1 if corrupt_payload else 0)
    header = struct.pack(
        "<4sHHI16s24s24sIIII", b"RBL", 0x0200, 0x0001, 1700000000,
        part.encode("ascii"), version.encode("ascii"), product.encode("ascii"),
        package_crc, crc(app), len(app) if raw_size is None else raw_size, len(payload))
    header_crc = crc(header) ^ (1 if corrupt_header else 0)
    return header + struct.pack("<I", header_crc) + payload


def build_zip(path, missing=()):
    with zipfile.ZipFile(path, "w") as archive:
        for name in verify.REQUIRED_ZIP_ENTRIES:
            if name not in missing:
                archive.writestr(name, b"content of " + name.encode("ascii"))


def build_release(root, **rbl_options):
    app = bytes(range(256)) * 4
    for name in verify.REQUIRED_ASSETS:
        if name not in ("application.rbl", "widetemp-windows-x64.zip"):
            (root / name).write_bytes(app if name == "application.bin" else b"data " + name.encode("ascii"))
    (root / "application.rbl").write_bytes(build_rbl(app, **rbl_options))
    build_zip(root / "widetemp-windows-x64.zip")
    return app


def run(root, *extra):
    out, err = io.StringIO(), io.StringIO()
    with redirect_stdout(out), redirect_stderr(err):
        code = verify.main([str(root), *extra])
    return code, err.getvalue()


class ReleaseAssets(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def config(self, product=PRODUCT):
        path = self.root / "rtconfig.h"
        path.write_text(f'#define QBOOT_PRODUCT_CODE "{product}"\n', encoding="utf-8")
        return path

    def test_valid_release_passes(self):
        build_release(self.root)
        code, err = run(self.root, "--expected-version", VERSION, "--boot-config", str(self.config()))
        self.assertEqual((code, err), (0, ""))

    def test_missing_or_empty_asset_fails(self):
        for name in verify.REQUIRED_ASSETS:
            with self.subTest(name=name):
                with tempfile.TemporaryDirectory() as tmp:
                    root = Path(tmp)
                    build_release(root)
                    (root / name).unlink()
                    code, err = run(root)
                    self.assertEqual(code, 1)
                    self.assertIn(name, err)
        build_release(self.root)
        (self.root / "bootloader.hex").write_bytes(b"")
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("empty release asset: bootloader.hex", err)

    def test_damaged_rbl_fails(self):
        cases = {
            "header CRC": ({"corrupt_header": True}, "header CRC-32"),
            "payload CRC": ({"corrupt_payload": True}, "package CRC-32"),
            "partition": ({"part": "factory"}, "expected 'app'"),
            "raw size": ({"raw_size": 5}, "does not match application.bin"),
            "version": ({"version": "v9.9.9"}, "expected 'v1.2.3'"),
            "product": ({"product": "OTHER"}, "product code"),
        }
        for label, (options, message) in cases.items():
            with self.subTest(label=label), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                build_release(root, **options)
                config = root / "rtconfig.h"
                config.write_text(f'#define QBOOT_PRODUCT_CODE "{PRODUCT}"\n', encoding="utf-8")
                code, err = run(root, "--expected-version", VERSION, "--boot-config", str(config))
                self.assertEqual(code, 1)
                self.assertIn(message, err)

    def test_truncated_rbl_fails(self):
        build_release(self.root)
        path = self.root / "application.rbl"
        path.write_bytes(path.read_bytes()[:-1])
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("package size", err)
        path.write_bytes(b"RBL")
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("too short", err)

    def test_bad_boot_config_fails(self):
        build_release(self.root)
        config = self.root / "rtconfig.h"
        config.write_text("/* no product code */\n", encoding="utf-8")
        code, err = run(self.root, "--boot-config", str(config))
        self.assertEqual(code, 1)
        self.assertIn("QBOOT_PRODUCT_CODE", err)

    def test_bad_desktop_zip_fails(self):
        build_release(self.root)
        build_zip(self.root / "widetemp-windows-x64.zip", missing=("Qt6Widgets.dll",))
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("missing Qt6Widgets.dll", err)
        (self.root / "widetemp-windows-x64.zip").write_bytes(b"not a zip archive")
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("not a valid zip", err)


class WorkflowHardening(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.workflows = {name: (ROOT / ".github" / "workflows" / name).read_text(encoding="utf-8")
                         for name in ("build-release.yml", "mirror-gitee.yml")}
        cls.build = cls.workflows["build-release.yml"]

    def jobs(self):
        top = re.split(r"^jobs:\n", self.build, maxsplit=1, flags=re.M)[1]
        parts = re.split(r"^  (\w+):\n", top, flags=re.M)
        return dict(zip(parts[1::2], parts[2::2]))

    def test_every_action_is_pinned_to_a_commit(self):
        for name, content in self.workflows.items():
            uses = re.findall(r"^\s*-?\s*uses:\s*(\S.*)$", content, re.M)
            self.assertTrue(uses, name)
            for line in uses:
                with self.subTest(workflow=name, uses=line):
                    self.assertRegex(line, r"^[\w.-]+/[\w./-]+@[0-9a-f]{40}\s+#\s+v\d\S*$")

    def test_concurrency_and_timeouts(self):
        self.assertRegex(self.build, r"(?m)^concurrency:\n  group: \$\{\{ github\.workflow \}\}-\$\{\{ github\.ref \}\}\n"
                                     r"  cancel-in-progress: \$\{\{ github\.event_name == 'pull_request' \}\}\n")
        self.assertEqual(set(self.jobs()), {"firmware", "windows", "release"})
        for name, body in self.jobs().items():
            with self.subTest(job=name):
                self.assertRegex(body, r"(?m)^    timeout-minutes: \d+$")
        self.assertNotIn("release-${{ github.ref }}", self.build)

    def test_tests_do_not_depend_on_the_event(self):
        self.assertNotIn("github.event_name == 'pull_request' &&", self.build)
        self.assertEqual(len(re.findall(r"github\.event_name == 'pull_request'", self.build)), 1)
        windows = self.jobs()["windows"]
        self.assertIn("tests/maintenance-ui", windows)
        self.assertIn("build/maintenance-ui-ci", windows)
        self.assertIn("tools.test_release_assets", windows)
        upload = windows.index("name: desktop-windows-x64")
        for marker in ("tests/maintenance-ui", "tests/history", "-DWIDETEMP_BUILD_MODBUS_TESTS=ON"):
            self.assertLess(windows.index(marker), upload, marker)
        self.assertIn("tools/test_release_assets.py", self.jobs()["firmware"])

    def test_release_verifies_before_publishing(self):
        release = self.jobs()["release"]
        self.assertIn("needs: [firmware, windows]", release)
        self.assertLess(release.index("verify-release-assets.py"), release.index("gh release"))
        self.assertLess(release.index("actions/download-artifact"), release.index("verify-release-assets.py"))


if __name__ == "__main__":
    unittest.main()
