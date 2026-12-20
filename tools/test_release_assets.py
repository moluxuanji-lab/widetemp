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

# Independent expected lists: never generate test fixtures from the verifier's constants.
EXPECTED_ASSETS = (
    "application.bin",
    "application.hex",
    "application.elf",
    "bootloader.bin",
    "bootloader.hex",
    "bootloader.elf",
    "application.rbl",
    "widetemp-windows-x64.zip",
)
EXPECTED_RUNTIME_DLLS = (
    "Qt6Core.dll",
    "Qt6Gui.dll",
    "Qt6Widgets.dll",
    "Qt6Network.dll",
    "Qt6Sql.dll",
    "platforms/qwindows.dll",
    "sqldrivers/qsqlite.dll",
    "libstdc++-6.dll",
    "libgcc_s_seh-1.dll",
    "libwinpthread-1.dll",
)
EXPECTED_ZIP_ENTRIES = (
    "Widetemp.exe",
    "README.md",
    "LICENSE",
    "LICENSE-libcurl.txt",
) + EXPECTED_RUNTIME_DLLS

WORKFLOW_FILES = (
    "ci-pipeline.yml",
    "pr-check.yml",
    "build-release.yml",
    "mirror-gitee.yml",
)
ACTION_REF_RE = re.compile(r"^[\w.-]+/[\w./-]+@[0-9a-f]{40}\s+#\s+v\d\S*$")
LOCAL_REUSABLE_RE = re.compile(r"^\./\.github/workflows/([\w.-]+\.ya?ml)$")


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


def build_zip(path, missing=(), empty=()):
    with zipfile.ZipFile(path, "w") as archive:
        for name in EXPECTED_ZIP_ENTRIES:
            if name in missing:
                continue
            archive.writestr(name, b"" if name in empty else b"content of " + name.encode("ascii"))


def build_release(root, **rbl_options):
    app = bytes(range(256)) * 4
    for name in EXPECTED_ASSETS:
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


def _strip_comment(value):
    return value.split(" #", 1)[0].strip()


def _parse_block(lines, start, indent):
    """Parse a minimal YAML block mapping or sequence (stdlib only)."""
    i = start
    while i < len(lines):
        raw = lines[i]
        stripped = raw.strip()
        if not stripped or stripped.startswith("#"):
            i += 1
            continue
        cur = len(raw) - len(raw.lstrip(" "))
        if cur < indent:
            return None, i
        if stripped.startswith("- "):
            return _parse_seq(lines, i, cur)
        return _parse_map(lines, i, cur)
    return None, i


def _parse_seq(lines, start, indent):
    items = []
    i = start
    while i < len(lines):
        raw = lines[i]
        stripped = raw.strip()
        if not stripped or stripped.startswith("#"):
            i += 1
            continue
        cur = len(raw) - len(raw.lstrip(" "))
        if cur < indent or not stripped.startswith("- "):
            break
        if cur > indent:
            raise ValueError(f"unexpected sequence indent on line {i + 1}: {raw!r}")
        rest = raw[cur + 2:]
        kv = re.match(r"^([\w.-]+):(?:\s*(.*))?$", rest)
        if kv:
            item = {}
            key, val = kv.group(1), (kv.group(2) or "")
            if val in ("|", "|-", "|+", ">", ">-", ">+"):
                text, i = _parse_literal(lines, i + 1, cur + 2)
                item[key] = text
            elif val == "":
                child, i = _parse_block(lines, i + 1, cur + 3)
                item[key] = child
            else:
                item[key] = val.strip()
                i += 1
            while i < len(lines):
                nxt = lines[i]
                ns = nxt.strip()
                if not ns or ns.startswith("#"):
                    i += 1
                    continue
                nc = len(nxt) - len(nxt.lstrip(" "))
                if nc < cur + 2:
                    break
                if nc > cur + 2:
                    raise ValueError(f"unexpected item indent on line {i + 1}: {nxt!r}")
                mkv = re.match(r"^([\w.-]+):(?:\s*(.*))?$", ns)
                if not mkv:
                    raise ValueError(f"expected mapping entry on line {i + 1}: {nxt!r}")
                mk, mv = mkv.group(1), (mkv.group(2) or "")
                if mv in ("|", "|-", "|+", ">", ">-", ">+"):
                    text, i = _parse_literal(lines, i + 1, cur + 2)
                    item[mk] = text
                elif mv == "":
                    child, i = _parse_block(lines, i + 1, cur + 3)
                    item[mk] = child
                else:
                    item[mk] = mv.strip()
                    i += 1
            items.append(item)
        else:
            items.append(rest.strip())
            i += 1
    return items, i


def _parse_literal(lines, start, min_indent):
    buf = []
    block_indent = None
    i = start
    while i < len(lines):
        raw = lines[i]
        if not raw.strip():
            buf.append("")
            i += 1
            continue
        cur = len(raw) - len(raw.lstrip(" "))
        if block_indent is None:
            if cur <= min_indent - 1:
                break
            block_indent = cur
        if cur < block_indent:
            break
        buf.append(raw[block_indent:])
        i += 1
    while buf and buf[-1] == "":
        buf.pop()
    return "\n".join(buf), i


def _parse_map(lines, start, indent):
    mapping = {}
    i = start
    while i < len(lines):
        raw = lines[i]
        stripped = raw.strip()
        if not stripped or stripped.startswith("#"):
            i += 1
            continue
        cur = len(raw) - len(raw.lstrip(" "))
        if cur < indent:
            break
        if cur > indent:
            raise ValueError(f"unexpected mapping indent on line {i + 1}: {raw!r}")
        kv = re.match(r"^([\w.-]+):(?:\s*(.*))?$", stripped)
        if not kv:
            raise ValueError(f"expected mapping entry on line {i + 1}: {raw!r}")
        key, val = kv.group(1), (kv.group(2) or "")
        if val in ("|", "|-", "|+", ">", ">-", ">+"):
            text, i = _parse_literal(lines, i + 1, cur + 1)
            mapping[key] = text
        elif val == "":
            child, i = _parse_block(lines, i + 1, cur + 1)
            mapping[key] = child
        else:
            mapping[key] = val.strip()
            i += 1
    return mapping, i


def parse_workflow(text):
    data, _ = _parse_block(text.splitlines(), 0, 0)
    if not isinstance(data, dict):
        raise ValueError("workflow root must be a mapping")
    return data


def _needs_list(value):
    if value is None:
        return []
    if isinstance(value, list):
        return [_strip_comment(str(x)) for x in value]
    text = str(value).strip()
    if text.startswith("[") and text.endswith("]"):
        return [item.strip() for item in text[1:-1].split(",") if item.strip()]
    return [text]


def _effective_if(expr, allowed_ifs):
    if expr is None:
        return True
    cleaned = _strip_comment(str(expr)).strip()
    return cleaned in allowed_ifs


def _find_step(steps, required_tokens, allowed_ifs=(), action_prefix=None):
    for index, step in enumerate(steps):
        if not isinstance(step, dict):
            continue
        if action_prefix is not None:
            uses = str(step.get("uses", "")).strip()
            if uses.startswith(action_prefix) and _effective_if(step.get("if"), allowed_ifs):
                return index, step
            continue
        if "run" not in step:
            continue
        if not _effective_if(step.get("if"), allowed_ifs):
            continue
        body = step["run"]
        if all(token in body for token in required_tokens):
            return index, step
    return None, None


def validate_workflows(workflows):
    errors = []
    parsed = {}
    for name, content in workflows.items():
        try:
            parsed[name] = parse_workflow(content)
        except ValueError as exc:
            errors.append(f"{name}: failed to parse workflow: {exc}")
    if errors:
        return errors

    # 1. Pin every action reference and verify local reusable workflow targets exist.
    for name, wf in parsed.items():
        jobs = wf.get("jobs") or {}
        if not isinstance(jobs, dict) or not jobs:
            errors.append(f"{name}: missing jobs")
            continue
        for job_id, job in jobs.items():
            if not isinstance(job, dict):
                continue
            if "uses" in job:
                ref = str(job["uses"]).strip()
                match = LOCAL_REUSABLE_RE.match(ref)
                if match:
                    target = match.group(1)
                    if target not in workflows:
                        errors.append(f"{name} job '{job_id}': reusable workflow '{target}' does not exist")
                elif not ACTION_REF_RE.match(ref):
                    errors.append(f"{name} job '{job_id}': unpinned uses '{ref}'")
            for step in job.get("steps") or []:
                if isinstance(step, dict) and "uses" in step:
                    ref = str(step["uses"]).strip()
                    if not ACTION_REF_RE.match(ref):
                        errors.append(f"{name} job '{job_id}': unpinned action '{ref}'")

    # 2. Entry workflows, concurrency strategies, and permissions.
    pr = parsed.get("pr-check.yml")
    if pr is None:
        errors.append("missing pr-check.yml")
    else:
        on_cfg = pr.get("on")
        if not isinstance(on_cfg, dict) or set(on_cfg) != {"pull_request"}:
            errors.append("pr-check.yml: must trigger only on pull_request")
        conc = pr.get("concurrency") or {}
        if _strip_comment(str(conc.get("cancel-in-progress", ""))).lower() != "true":
            errors.append("pr-check.yml: concurrency must set cancel-in-progress: true")
        if "queue" in conc:
            errors.append("pr-check.yml: concurrency must not combine queue with cancel-in-progress: true")
        if "contents: write" in workflows.get("pr-check.yml", ""):
            errors.append("pr-check.yml: must remain read-only")
        ci_job = (pr.get("jobs") or {}).get("ci") or {}
        if str(ci_job.get("uses", "")).strip() != "./.github/workflows/ci-pipeline.yml":
            errors.append("pr-check.yml: job 'ci' must call ./.github/workflows/ci-pipeline.yml")
        if "timeout-minutes" in ci_job:
            errors.append("pr-check.yml: reusable workflow call job 'ci' must not set timeout-minutes")

    build = parsed.get("build-release.yml")
    if build is None:
        errors.append("missing build-release.yml")
    else:
        on_cfg = build.get("on")
        if not isinstance(on_cfg, dict) or "push" not in on_cfg or "pull_request" in on_cfg:
            errors.append("build-release.yml: must trigger on push and not pull_request")
        else:
            push = on_cfg.get("push") or {}
            branches = _needs_list(push.get("branches"))
            tags = _needs_list(push.get("tags"))
            if "main" not in branches:
                errors.append("build-release.yml: push.branches must include main")
            if not any("v*" in t for t in tags):
                errors.append("build-release.yml: push.tags must include v*")
        conc = build.get("concurrency") or {}
        if _strip_comment(str(conc.get("queue", ""))) != "max":
            errors.append("build-release.yml: concurrency must set queue: max")
        if _strip_comment(str(conc.get("cancel-in-progress", ""))).lower() == "true":
            errors.append("build-release.yml: concurrency must not combine queue: max with cancel-in-progress: true")
        jobs = build.get("jobs") or {}
        ci_job = jobs.get("ci") or {}
        if str(ci_job.get("uses", "")).strip() != "./.github/workflows/ci-pipeline.yml":
            errors.append("build-release.yml: job 'ci' must call ./.github/workflows/ci-pipeline.yml")
        release = jobs.get("release") or {}
        if "ci" not in _needs_list(release.get("needs")):
            errors.append("build-release.yml: job 'release' must depend on ci")
        if _strip_comment(str(release.get("if", ""))) != "startsWith(github.ref, 'refs/tags/v')":
            errors.append("build-release.yml: job 'release' must guard on v* tag ref")
        if not re.fullmatch(r"\d+", _strip_comment(str(release.get("timeout-minutes", "")))):
            errors.append("build-release.yml: job 'release' must set numeric timeout-minutes")
        rel_perms = release.get("permissions") or {}
        if _strip_comment(str(rel_perms.get("contents", ""))) != "write":
            errors.append("build-release.yml: job 'release' must declare contents: write")
        dl_idx, _ = _find_step(release.get("steps") or [], (), action_prefix="actions/download-artifact@")
        pub_idx, _ = _find_step(release.get("steps") or [], ("gh release",))
        if dl_idx is None or pub_idx is None or dl_idx >= pub_idx:
            errors.append("build-release.yml: job 'release' must download artifacts before gh release")

    # 3. Reusable read-only CI pipeline checks.
    pipe = parsed.get("ci-pipeline.yml")
    if pipe is None:
        errors.append("missing ci-pipeline.yml")
    else:
        on_cfg = pipe.get("on")
        if not isinstance(on_cfg, dict) or set(on_cfg) != {"workflow_call"}:
            errors.append("ci-pipeline.yml: must trigger only on workflow_call")
        if "contents: write" in workflows.get("ci-pipeline.yml", ""):
            errors.append("ci-pipeline.yml: must remain read-only")
        jobs = pipe.get("jobs") or {}
        for jname in ("firmware", "windows", "verify-release"):
            job = jobs.get(jname)
            if not isinstance(job, dict):
                errors.append(f"ci-pipeline.yml: missing job '{jname}'")
                continue
            if not re.fullmatch(r"\d+", _strip_comment(str(job.get("timeout-minutes", "")))):
                errors.append(f"ci-pipeline.yml: job '{jname}' must set numeric timeout-minutes")

        # firmware job
        fw = jobs.get("firmware") or {}
        fw_steps = fw.get("steps") or []
        fw_upload, _ = _find_step(fw_steps, (), action_prefix="actions/upload-artifact@")
        if fw_upload is None:
            errors.append("ci-pipeline.yml firmware: missing upload-artifact step")
        fw_allowed = ("matrix.target == 'application'",)
        fw_checks = [
            ("Python tests", ("tools/test_dev_tasks.py", "tools/test_dev_guards.py", "tools/test_release_assets.py")),
            ("USB host tests", ("tests/usb-host/run.py",)),
            ("config storage regressions", ("cmake -S tests/modbus/config-shadow", "cmake --build", "ctest --test-dir build/config-storage-ci")),
            ("TFTP policy regressions", ("cmake -S tests/tftp-policy", "cmake --build", "ctest --test-dir build/tftp-policy-ci")),
            ("Modbus counters test", ("tests/modbus/server_counters_test.py",)),
            ("ELF/BIN pairing", ("tools/attach.py pair",)),
            ("OTA packaging", (".github/scripts/package-ota.py",)),
        ]
        for label, tokens in fw_checks:
            allowed = () if label == "ELF/BIN pairing" else fw_allowed
            idx, _ = _find_step(fw_steps, tokens, allowed_ifs=allowed)
            if idx is None:
                errors.append(f"ci-pipeline.yml firmware: missing or disabled {label} step")
            elif fw_upload is not None and idx >= fw_upload:
                errors.append(f"ci-pipeline.yml firmware: {label} must run before upload-artifact")

        # windows job
        win = jobs.get("windows") or {}
        win_steps = win.get("steps") or []
        win_upload, _ = _find_step(win_steps, (), action_prefix="actions/upload-artifact@")
        if win_upload is None:
            errors.append("ci-pipeline.yml windows: missing upload-artifact step")
        win_checks = [
            ("Python tests", ("tools.test_release_assets",)),
            ("TFTP smoke and DLL checks", ("tests/tftp-download", "ctest --test-dir build/tftp-smoke") + EXPECTED_RUNTIME_DLLS),
            ("Modbus/restart/network tests", ("-DWIDETEMP_BUILD_MODBUS_TESTS=ON", "-DWIDETEMP_BUILD_RESTART_TESTS=ON", "ctest --test-dir build/modbus-ci")),
            ("history tests", ("cmake -S tests/history", "cmake --build build/history-ci", "ctest --test-dir build/history-ci")),
            ("maintenance-ui tests", ("cmake -S tests/maintenance-ui", "cmake --build build/maintenance-ui-ci", "ctest --test-dir build/maintenance-ui-ci")),
        ]
        for label, tokens in win_checks:
            idx, _ = _find_step(win_steps, tokens)
            if idx is None:
                errors.append(f"ci-pipeline.yml windows: missing or disabled {label} step")
            elif win_upload is not None and idx >= win_upload:
                errors.append(f"ci-pipeline.yml windows: {label} must run before upload-artifact")

        # verify-release job
        vr = jobs.get("verify-release") or {}
        if vr.get("if") is not None:
            errors.append("ci-pipeline.yml verify-release: job must not have an if condition")
        needs = set(_needs_list(vr.get("needs")))
        if not {"firmware", "windows"} <= needs:
            errors.append("ci-pipeline.yml verify-release: must depend on firmware and windows")
        vr_steps = vr.get("steps") or []
        vr_dl, _ = _find_step(vr_steps, (), action_prefix="actions/download-artifact@")
        vr_idx, _ = _find_step(
            vr_steps,
            (
                ".github/scripts/verify-release-assets.py",
                "tools/attach.py pair application",
                "tools/attach.py pair bootloader",
            ),
        )
        if vr_dl is None:
            errors.append("ci-pipeline.yml verify-release: missing download-artifact step")
        if vr_idx is None:
            errors.append("ci-pipeline.yml verify-release: missing or disabled verification step")
        elif vr_dl is not None and vr_idx <= vr_dl:
            errors.append("ci-pipeline.yml verify-release: verification must run after download-artifact")

    return errors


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
        for name in EXPECTED_ASSETS:
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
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

    def test_missing_or_empty_zip_entry_fails(self):
        for name in EXPECTED_ZIP_ENTRIES:
            with self.subTest(mode="missing", name=name), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                build_release(root)
                build_zip(root / "widetemp-windows-x64.zip", missing=(name,))
                code, err = run(root)
                self.assertEqual(code, 1)
                self.assertIn(f"missing {name}", err)
            with self.subTest(mode="empty", name=name), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                build_release(root)
                build_zip(root / "widetemp-windows-x64.zip", empty=(name,))
                code, err = run(root)
                self.assertEqual(code, 1)
                self.assertIn(f"empty {name}", err)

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
        (self.root / "widetemp-windows-x64.zip").write_bytes(b"not a zip archive")
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("not a valid zip", err)


class WorkflowHardening(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.workflows = {
            name: (ROOT / ".github" / "workflows" / name).read_text(encoding="utf-8")
            for name in WORKFLOW_FILES
        }

    def copy(self):
        return dict(self.workflows)

    def test_real_workflows_pass_all_checks(self):
        self.assertEqual(validate_workflows(self.workflows), [])

    def test_counterexample_verify_step_disabled(self):
        mutated = self.copy()
        mutated["ci-pipeline.yml"] = mutated["ci-pipeline.yml"].replace(
            "      - name: Verify release artifacts before publishing\n",
            "      - name: Verify release artifacts before publishing\n        if: false\n",
            1,
        )
        self.assertTrue(validate_workflows(mutated))

        mutated_job = self.copy()
        mutated_job["ci-pipeline.yml"] = mutated_job["ci-pipeline.yml"].replace(
            "  verify-release:\n",
            "  verify-release:\n    if: false\n",
            1,
        )
        self.assertTrue(validate_workflows(mutated_job))

    def test_counterexample_missing_attach_pair(self):
        mutated = self.copy()
        lines = [line for line in mutated["ci-pipeline.yml"].splitlines(True)
                 if "tools/attach.py pair application" not in line
                 and "tools/attach.py pair bootloader" not in line]
        mutated["ci-pipeline.yml"] = "".join(lines)
        self.assertTrue(validate_workflows(mutated))

        mutated_one = self.copy()
        lines = [line for line in mutated_one["ci-pipeline.yml"].splitlines(True)
                 if "tools/attach.py pair bootloader" not in line]
        mutated_one["ci-pipeline.yml"] = "".join(lines)
        self.assertTrue(validate_workflows(mutated_one))

    def test_counterexample_maintenance_ui_missing_ctest(self):
        mutated = self.copy()
        target = "          ctest --test-dir build/maintenance-ui-ci --output-on-failure --no-tests=error\n"
        self.assertIn(target, mutated["ci-pipeline.yml"])
        mutated["ci-pipeline.yml"] = mutated["ci-pipeline.yml"].replace(target, "", 1)
        self.assertTrue(validate_workflows(mutated))

    def test_counterexample_missing_config_storage_step(self):
        mutated = self.copy()
        pattern = r"      - name: Run configuration storage regressions\n.*?(?=      - name: )"
        replaced, count = re.subn(pattern, "", mutated["ci-pipeline.yml"], count=1, flags=re.S)
        self.assertEqual(count, 1)
        mutated["ci-pipeline.yml"] = replaced
        self.assertTrue(validate_workflows(mutated))

    def test_counterexample_queue_max_with_cancel_in_progress(self):
        mutated = self.copy()
        mutated["build-release.yml"] = mutated["build-release.yml"].replace(
            "  queue: max\n",
            "  queue: max\n  cancel-in-progress: true\n",
            1,
        )
        self.assertTrue(validate_workflows(mutated))

    def test_counterexample_event_gate_or_late_test(self):
        mutated_gate = self.copy()
        mutated_gate["ci-pipeline.yml"] = mutated_gate["ci-pipeline.yml"].replace(
            "      - name: Run history and SQLite widget tests\n",
            "      - name: Run history and SQLite widget tests\n        if: github.event_name == 'pull_request'\n",
            1,
        )
        self.assertTrue(validate_workflows(mutated_gate))

        mutated_order = self.copy()
        text = mutated_order["ci-pipeline.yml"]
        upload = (
            "      - uses: actions/upload-artifact@b7c566a772e6b6bfb58ed0dc250532a479d7789f # v6.0.0\n"
            "        with:\n"
            "          name: desktop-windows-x64\n"
            "          path: ${{ runner.temp }}/widetemp-windows-x64.zip\n"
            "          if-no-files-found: error\n"
        )
        self.assertIn(upload, text)
        text = text.replace(upload, "", 1)
        anchor = "      - name: Run maintenance UI widget tests\n"
        self.assertIn(anchor, text)
        mutated_order["ci-pipeline.yml"] = text.replace(anchor, upload + "\n" + anchor, 1)
        self.assertTrue(validate_workflows(mutated_order))


if __name__ == "__main__":
    unittest.main()
