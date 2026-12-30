"""Check the release asset verifier and the workflow hardening rules offline."""
import importlib.util
import io
import os
import re
import shutil
import struct
import tempfile
import unittest
import warnings
import zipfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from zlib import crc32

ROOT = Path(__file__).resolve().parents[1]
WORKFLOW_DIR = ROOT / ".github" / "workflows"
SPEC = importlib.util.spec_from_file_location(
    "verify_release_assets", ROOT / ".github" / "scripts" / "verify-release-assets.py")
verify = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(verify)

PKG_SPEC = importlib.util.spec_from_file_location(
    "package_ota", ROOT / ".github" / "scripts" / "package-ota.py")
package_ota = importlib.util.module_from_spec(PKG_SPEC)
PKG_SPEC.loader.exec_module(package_ota)

VERSION = "v1.2.3"
PRODUCT = "WTEMP01"
APP_BASE = 0x08020000
BOOT_BASE = 0x08000000
APP_MAX_RAW = 384 * 1024 - 96
BOOT_MAX_RAW = 128 * 1024
VECTOR_TABLE_MIN = 0x188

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
    "Qt6SerialPort.dll",
    "platforms/qwindows.dll",
    "libstdc++-6.dll",
    "libgcc_s_seh-1.dll",
    "libwinpthread-1.dll",
)
EXPECTED_TRANSLATIONS = (
    "translations/qtbase_zh_CN.qm",
    "translations/qt_zh_CN.qm",
)
EXPECTED_ZIP_ENTRIES = (
    "Widetemp.exe",
    "zlgcan.dll",
    "kerneldlls/dll_cfg.ini",
    "kerneldlls/USBCAN.dll",
    "README.md",
    "LICENSE",
    "LICENSE-libcurl.txt",
) + EXPECTED_RUNTIME_DLLS + EXPECTED_TRANSLATIONS

ACTION_REF_RE = re.compile(r"^[\w.-]+/[\w./-]+@[0-9a-f]{40}\s+#\s+v\d\S*$")
LOCAL_REUSABLE_RE = re.compile(r"^\./\.github/workflows/([\w.-]+\.ya?ml)$")
IGNORE_ERR_RE = re.compile(r"\|\|\s*(?:true|:)(?:\s|$|;)")


def crc(data):
    return crc32(data) & 0xFFFFFFFF


def _ihex_line(addr, rtype, data):
    raw = bytes([len(data), (addr >> 8) & 0xFF, addr & 0xFF, rtype]) + data
    chk = (-sum(raw)) & 0xFF
    return ":" + (raw + bytes([chk])).hex().upper()


def build_hex(data, base_addr, start_addr=None):
    lines = []
    upper = None
    for offset in range(0, len(data), 16):
        addr = base_addr + offset
        cur_upper = (addr >> 16) & 0xFFFF
        if cur_upper != upper:
            upper = cur_upper
            lines.append(_ihex_line(0, 0x04, struct.pack(">H", upper)))
        lines.append(_ihex_line(addr & 0xFFFF, 0x00, data[offset:offset + 16]))
    if start_addr is not None:
        lines.append(_ihex_line(0, 0x05, struct.pack(">I", start_addr)))
    lines.append(_ihex_line(0, 0x01, b""))
    return ("\n".join(lines) + "\n").encode("ascii")


def build_rbl(app, version=VERSION, product=PRODUCT, part="app", magic=b"RBL",
              algo=0x0200, algo2=0x0001, raw_size=None, raw_crc=None,
              payload=None, corrupt_header=False, corrupt_payload=False):
    payload = bytes(range(64)) if payload is None else payload
    package_crc = crc(payload) ^ (1 if corrupt_payload else 0)
    header = struct.pack(
        "<4sHHI16s24s24sIIII", magic, algo, algo2, 1700000000,
        part.encode("ascii"), version.encode("ascii"), product.encode("ascii"),
        package_crc, crc(app) if raw_crc is None else raw_crc,
        len(app) if raw_size is None else raw_size, len(payload))
    header_crc = crc(header) ^ (1 if corrupt_header else 0)
    return header + struct.pack("<I", header_crc) + payload


def build_zip(path, missing=(), empty=(), backslash=False, extra=(), compression=zipfile.ZIP_STORED):
    with zipfile.ZipFile(path, "w", compression=compression) as archive:
        for name in EXPECTED_ZIP_ENTRIES:
            if name in missing:
                continue
            arcname = name.replace("/", "\\") if backslash else name
            content = b"" if name in empty else (b"content of " + name.encode("ascii")) * 4
            archive.writestr(arcname, content)
        for arcname, content in extra:
            archive.writestr(arcname, content)


def build_image(base_addr, size=1024, sp=0x20020000, reset=None, seed=0):
    if reset is None:
        reset = base_addr + VECTOR_TABLE_MIN + 0x11
    body = bytes(((i + seed) & 0xFF) for i in range(size))
    return struct.pack("<II", sp, reset) + body[8:]


def build_release(root, **rbl_options):
    app = build_image(APP_BASE, size=1024, seed=0)
    boot = build_image(BOOT_BASE, size=512, seed=255)
    (root / "application.bin").write_bytes(app)
    (root / "application.hex").write_bytes(build_hex(app, APP_BASE, start_addr=APP_BASE + VECTOR_TABLE_MIN + 0x11))
    (root / "application.elf").write_bytes(b"data application.elf")
    (root / "bootloader.bin").write_bytes(boot)
    (root / "bootloader.hex").write_bytes(build_hex(boot, BOOT_BASE, start_addr=BOOT_BASE + VECTOR_TABLE_MIN + 0x11))
    (root / "bootloader.elf").write_bytes(b"data bootloader.elf")
    (root / "application.rbl").write_bytes(build_rbl(app, **rbl_options))
    build_zip(root / "widetemp-windows-x64.zip")
    return app


def run(root, *extra):
    out, err = io.StringIO(), io.StringIO()
    with redirect_stdout(out), redirect_stderr(err):
        code = verify.main([str(root), *extra])
    return code, err.getvalue()


def _strip_comment(value):
    text = str(value)
    in_quote = None
    for idx, ch in enumerate(text):
        if ch in ("'", '"'):
            if in_quote == ch:
                in_quote = None
            elif in_quote is None:
                in_quote = ch
        elif ch == "#" and in_quote is None and (idx == 0 or text[idx - 1].isspace()):
            return text[:idx].strip()
    return text.strip()


def _unquote(value):
    cleaned = _strip_comment(value)
    if len(cleaned) >= 2 and cleaned[0] == cleaned[-1] and cleaned[0] in ("'", '"'):
        return cleaned[1:-1]
    return cleaned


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


def _string_list(value):
    if value is None:
        return []
    if isinstance(value, list):
        return [_unquote(x) for x in value]
    text = _strip_comment(value)
    if text.startswith("[") and text.endswith("]"):
        return [_unquote(item) for item in text[1:-1].split(",") if item.strip()]
    return [_unquote(text)]


def _normalize_if(expr):
    if expr is None:
        return None
    cleaned = _strip_comment(expr)
    wrapped = re.fullmatch(r"\$\{\{\s*(.*?)\s*\}\}", cleaned)
    return wrapped.group(1).strip() if wrapped else cleaned


def _effective_if(expr, allowed_ifs):
    norm = _normalize_if(expr)
    if norm is None:
        return True
    return norm in allowed_ifs


def _continues(step):
    val = step.get("continue-on-error")
    if val is None:
        return False
    return _normalize_if(val).lower() != "false"


def _active_commands(script):
    """Return logical non-comment shell lines with bash backslash continuations joined."""
    commands = []
    pending = ""
    for raw in script.splitlines():
        stripped = raw.strip()
        if not pending and (not stripped or stripped.startswith("#")):
            continue
        if stripped.endswith("\\") and not stripped.endswith("\\\\"):
            pending += stripped[:-1].rstrip() + " "
            continue
        line = (pending + stripped).strip()
        pending = ""
        if line and not line.startswith("#"):
            commands.append(line)
    if pending.strip():
        commands.append(pending.strip())
    return commands


def _has_active_command(cmds, required_tokens, reject_ignore_error=True):
    for cmd in cmds:
        if all(token in cmd for token in required_tokens):
            if reject_ignore_error and IGNORE_ERR_RE.search(cmd):
                return False
            return True
    return False


def _has_pwsh_exit_check(cmds, prefix):
    for idx, cmd in enumerate(cmds):
        if cmd.startswith(prefix):
            if IGNORE_ERR_RE.search(cmd):
                return False
            if idx + 1 >= len(cmds):
                return False
            nxt = cmds[idx + 1]
            return "$LASTEXITCODE" in nxt and "exit" in nxt
    return False


def _check_permissions(label, perms, allow_contents_write=False):
    errors = []
    if perms is None:
        return errors
    if isinstance(perms, str):
        val = _unquote(perms).lower()
        if val == "write-all":
            errors.append(f"{label}: forbidden permissions: write-all")
        elif val != "read-all" and val != "{}":
            errors.append(f"{label}: unexpected permissions string '{val}'")
        return errors
    if not isinstance(perms, dict):
        errors.append(f"{label}: invalid permissions block")
        return errors
    for scope, level in perms.items():
        lvl = _unquote(level).lower()
        if lvl == "write":
            if allow_contents_write and scope == "contents":
                continue
            errors.append(f"{label}: forbidden write permission '{scope}: write'")
        elif lvl not in ("read", "none"):
            errors.append(f"{label}: unexpected permission '{scope}: {lvl}'")
    return errors


def _find_step(steps, predicate, allowed_ifs=(), action_prefix=None):
    for index, step in enumerate(steps):
        if not isinstance(step, dict):
            continue
        if _continues(step):
            continue
        if not _effective_if(step.get("if"), allowed_ifs):
            continue
        if action_prefix is not None:
            uses = str(step.get("uses", "")).strip()
            if uses.startswith(action_prefix):
                return index, step
            continue
        if "run" not in step:
            continue
        cmds = _active_commands(step["run"])
        if predicate(cmds):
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

    # 1. Pin every action reference and forbid write-all / unexpected write permissions.
    for name, wf in parsed.items():
        top_perms = wf.get("permissions")
        if name in ("pr-check.yml", "build-release.yml", "ci-pipeline.yml"):
            if not isinstance(top_perms, dict) or _unquote(top_perms.get("contents", "")).lower() != "read":
                errors.append(f"{name}: top-level permissions must declare contents: read")
        errors += _check_permissions(name, top_perms, allow_contents_write=False)

        jobs = wf.get("jobs") or {}
        if not isinstance(jobs, dict) or not jobs:
            errors.append(f"{name}: missing jobs")
            continue
        for job_id, job in jobs.items():
            if not isinstance(job, dict):
                continue
            allow_write = (name == "build-release.yml" and job_id == "release")
            errors += _check_permissions(f"{name} job '{job_id}'", job.get("permissions"), allow_contents_write=allow_write)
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

    # 2. Entry workflows, concurrency strategies, and release job.
    pr = parsed.get("pr-check.yml")
    if pr is None:
        errors.append("missing pr-check.yml")
    else:
        on_cfg = pr.get("on")
        if not isinstance(on_cfg, dict) or set(on_cfg) != {"pull_request"}:
            errors.append("pr-check.yml: must trigger only on pull_request")
        conc = pr.get("concurrency") or {}
        if _unquote(conc.get("cancel-in-progress", "")).lower() != "true":
            errors.append("pr-check.yml: concurrency must set cancel-in-progress: true")
        if "queue" in conc:
            errors.append("pr-check.yml: concurrency must not combine queue with cancel-in-progress: true")
        ci_job = (pr.get("jobs") or {}).get("ci") or {}
        if ci_job.get("if") is not None:
            errors.append("pr-check.yml: job 'ci' must not have an if condition")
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
            branches = _string_list(push.get("branches"))
            tags = _string_list(push.get("tags"))
            if "main" not in branches:
                errors.append("build-release.yml: push.branches must include main")
            if "v*" not in tags:
                errors.append("build-release.yml: push.tags must include exact 'v*'")
        conc = build.get("concurrency") or {}
        if _unquote(conc.get("queue", "")) != "max":
            errors.append("build-release.yml: concurrency must set queue: max")
        if _unquote(conc.get("cancel-in-progress", "")).lower() == "true":
            errors.append("build-release.yml: concurrency must not combine queue: max with cancel-in-progress: true")
        jobs = build.get("jobs") or {}
        ci_job = jobs.get("ci") or {}
        if ci_job.get("if") is not None:
            errors.append("build-release.yml: job 'ci' must not have an if condition")
        if str(ci_job.get("uses", "")).strip() != "./.github/workflows/ci-pipeline.yml":
            errors.append("build-release.yml: job 'ci' must call ./.github/workflows/ci-pipeline.yml")
        release = jobs.get("release") or {}
        if "ci" not in _string_list(release.get("needs")):
            errors.append("build-release.yml: job 'release' must depend on ci")
        if _normalize_if(release.get("if")) != "startsWith(github.ref, 'refs/tags/v')":
            errors.append("build-release.yml: job 'release' must guard on v* tag ref")
        if not re.fullmatch(r"\d+", _strip_comment(str(release.get("timeout-minutes", "")))):
            errors.append("build-release.yml: job 'release' must set numeric timeout-minutes")
        rel_perms = release.get("permissions") or {}
        if not isinstance(rel_perms, dict) or _unquote(rel_perms.get("contents", "")).lower() != "write":
            errors.append("build-release.yml: job 'release' must declare contents: write")
        dl_idx, _ = _find_step(release.get("steps") or [], lambda _: True, action_prefix="actions/download-artifact@")
        pub_idx, pub_step = _find_step(release.get("steps") or [], lambda c: _has_active_command(c, ("gh release",)))
        if dl_idx is None or pub_idx is None or dl_idx >= pub_idx:
            errors.append("build-release.yml: job 'release' must download artifacts before gh release")
        bundle_idx, bundle_step = _find_step(
            release.get("steps") or [],
            lambda c: (
                _has_active_command(c, ('bundle="widetemp-all-v0.1.0.zip"',))
                and _has_active_command(c, ("zip", '"$bundle"', '"${assets[@]}"', "SHA256SUMS.txt"))
                and _has_active_command(c, ("sha256sum", '"${assets[@]}"', '"$bundle"', "SHA256SUMS.txt"))
                and _has_active_command(c, ('assets+=("$bundle")',))
            ),
        )
        if bundle_idx is None:
            errors.append("build-release.yml: release must bundle all release assets before upload")
        elif pub_idx is not None:
            if bundle_idx > pub_idx:
                errors.append("build-release.yml: release must create full bundle before gh release")
            elif bundle_idx == pub_idx and bundle_step is not None:
                cmds = _active_commands(bundle_step.get("run", ""))
                zip_idx = next((i for i, cmd in enumerate(cmds) if "zip " in cmd and '"$bundle"' in cmd), None)
                pub_cmd_idx = next((i for i, cmd in enumerate(cmds) if "gh release" in cmd), None)
                if zip_idx is None or pub_cmd_idx is None or zip_idx > pub_cmd_idx:
                    errors.append("build-release.yml: release must create full bundle before gh release")

    # 3. Reusable read-only CI pipeline checks.
    pipe = parsed.get("ci-pipeline.yml")
    if pipe is None:
        errors.append("missing ci-pipeline.yml")
    else:
        on_cfg = pipe.get("on")
        if not isinstance(on_cfg, dict) or set(on_cfg) != {"workflow_call"}:
            errors.append("ci-pipeline.yml: must trigger only on workflow_call")
        jobs = pipe.get("jobs") or {}
        for jname in ("firmware", "windows", "verify-release"):
            job = jobs.get(jname)
            if not isinstance(job, dict):
                errors.append(f"ci-pipeline.yml: missing job '{jname}'")
                continue
            if job.get("if") is not None:
                errors.append(f"ci-pipeline.yml: job '{jname}' must not have an if condition")
            if not re.fullmatch(r"\d+", _strip_comment(str(job.get("timeout-minutes", "")))):
                errors.append(f"ci-pipeline.yml: job '{jname}' must set numeric timeout-minutes")

        # firmware job
        fw = jobs.get("firmware") or {}
        fw_steps = fw.get("steps") or []
        fw_upload, _ = _find_step(fw_steps, lambda _: True, action_prefix="actions/upload-artifact@")
        if fw_upload is None:
            errors.append("ci-pipeline.yml firmware: missing upload-artifact step")
        fw_allowed = ("matrix.target == 'application'",)
        fw_checks = [
            ("Python tests", (), lambda c: all(
                _has_active_command(c, (t,)) for t in
                ("tools/test_dev_tasks.py", "tools/test_dev_guards.py", "tools/test_release_assets.py")
            )),
            ("USB host tests", (), lambda c: _has_active_command(c, ("tests/usb-host/run.py",))),
            ("config storage regressions", (), lambda c: (
                _has_active_command(c, ("cmake -S tests/modbus/config-shadow",))
                and _has_active_command(c, ("cmake --build build/config-storage-ci",))
                and _has_active_command(c, ("ctest --test-dir build/config-storage-ci", "--no-tests=error"))
            )),
            ("TFTP policy regressions", (), lambda c: (
                _has_active_command(c, ("cmake -S tests/tftp-policy",))
                and _has_active_command(c, ("cmake --build build/tftp-policy-ci",))
                and _has_active_command(c, ("ctest --test-dir build/tftp-policy-ci", "--no-tests=error"))
            )),
            ("firmware core unit tests", (), lambda c: (
                _has_active_command(c, ("cmake -S tests/firmware-core",))
                and _has_active_command(c, ("cmake --build build/firmware-core-ci",))
                and _has_active_command(c, ("ctest --test-dir build/firmware-core-ci", "--no-tests=error"))
            )),
            ("Modbus counters test", (), lambda c: _has_active_command(c, ("tests/modbus/server_counters_test.py",))),
            ("firmware size bounds", ("no_app_filter",), lambda c: (
                _has_active_command(c, ("384 * 1024 - 96",))
                and _has_active_command(c, ("128 * 1024",))
            )),
            ("ELF/BIN pairing", ("no_app_filter",), lambda c: _has_active_command(c, ("tools/attach.py pair",))),
            ("OTA packaging", (), lambda c: _has_active_command(c, (".github/scripts/package-ota.py",))),
        ]
        for label, flags, pred in fw_checks:
            allowed = () if "no_app_filter" in flags else fw_allowed
            idx, _ = _find_step(fw_steps, pred, allowed_ifs=allowed)
            if idx is None:
                errors.append(f"ci-pipeline.yml firmware: missing or disabled {label} step")
            elif fw_upload is not None and idx >= fw_upload:
                errors.append(f"ci-pipeline.yml firmware: {label} must run before upload-artifact")

        # windows job
        win = jobs.get("windows") or {}
        win_steps = win.get("steps") or []
        win_upload, _ = _find_step(win_steps, lambda _: True, action_prefix="actions/upload-artifact@")
        if win_upload is None:
            errors.append("ci-pipeline.yml windows: missing upload-artifact step")
        win_checks = [
            ("Python tests", lambda c: _has_active_command(c, ("unittest", "tools.test_release_assets"))),
            ("TFTP smoke and DLL checks", lambda c: (
                _has_pwsh_exit_check(c, "cmake -S widetemp-desktop -B build/desktop")
                and _has_pwsh_exit_check(c, "cmake --build build/desktop")
                and _has_pwsh_exit_check(c, "cmake -S tests/tftp-download -B build/tftp-smoke")
                and _has_pwsh_exit_check(c, "cmake --build build/tftp-smoke")
                and _has_active_command(c, ("ctest --test-dir build/tftp-smoke", "--no-tests=error"))
                and all(dll in "\n".join(c) for dll in EXPECTED_RUNTIME_DLLS)
            )),
            ("Modbus/restart/network tests", lambda c: (
                _has_pwsh_exit_check(c, "cmake -S widetemp-desktop -B build/modbus-ci")
                and _has_active_command(c, ("-DWIDETEMP_BUILD_MODBUS_TESTS=ON", "-DWIDETEMP_BUILD_RESTART_TESTS=ON"))
                and _has_active_command(c, ("ctest --test-dir build/modbus-ci", "--no-tests=error"))
            )),
            ("maintenance-ui tests", lambda c: (
                _has_pwsh_exit_check(c, "cmake -S tests/maintenance-ui -B build/maintenance-ui-ci")
                and _has_pwsh_exit_check(c, "cmake --build build/maintenance-ui-ci")
                and _has_active_command(c, ("ctest --test-dir build/maintenance-ui-ci", "--no-tests=error"))
            )),
        ]
        for label, pred in win_checks:
            idx, _ = _find_step(win_steps, pred)
            if idx is None:
                errors.append(f"ci-pipeline.yml windows: missing or disabled {label} step")
            elif win_upload is not None and idx >= win_upload:
                errors.append(f"ci-pipeline.yml windows: {label} must run before upload-artifact")

        # verify-release job
        vr = jobs.get("verify-release") or {}
        needs = set(_string_list(vr.get("needs")))
        if not {"firmware", "windows"} <= needs:
            errors.append("ci-pipeline.yml verify-release: must depend on firmware and windows")
        vr_steps = vr.get("steps") or []
        vr_dl, _ = _find_step(vr_steps, lambda _: True, action_prefix="actions/download-artifact@")
        vr_idx, _ = _find_step(
            vr_steps,
            lambda c: (
                _has_active_command(c, (
                    ".github/scripts/verify-release-assets.py",
                    "--expected-version",
                    "--boot-config lince_FireExitingGuisherController-bootloader/rtconfig.h",
                ))
                and _has_active_command(c, ("tools/attach.py pair application",))
                and _has_active_command(c, ("tools/attach.py pair bootloader",))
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
            with self.subTest(mode="missing", name=name), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                build_release(root)
                (root / name).unlink()
                code, err = run(root)
                self.assertEqual(code, 1)
                self.assertIn(f"missing release asset: {name}", err)
            with self.subTest(mode="empty", name=name), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                build_release(root)
                (root / name).write_bytes(b"")
                code, err = run(root)
                self.assertEqual(code, 1)
                self.assertIn(f"empty release asset: {name}", err)

    def test_partial_zlg_runtime_fails_even_with_required_entries(self):
        if __package__:
            from .package_zlg import package_zlg
        else:
            from package_zlg import package_zlg

        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "desktop.zip"
            build_zip(archive)
            with self.assertRaisesRegex(RuntimeError, "Missing or modified ZLG"):
                package_zlg(archive)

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
            "magic": ({"magic": b"BAD\x00"}, "bad magic"),
            "header CRC": ({"corrupt_header": True}, "header CRC-32"),
            "algo": ({"algo": 0x0100}, "QuickLZ 0x0200"),
            "algo2": ({"algo2": 0x0002}, "0x0001"),
            "partition": ({"part": "factory"}, "expected 'app'"),
            "raw size": ({"raw_size": 5}, "does not match application.bin"),
            "raw CRC": ({"raw_crc": 0xDEADBEEF}, "raw CRC-32"),
            "payload CRC": ({"corrupt_payload": True}, "package CRC-32"),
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

    def test_rbl_raw_size_exceeding_partition_fails(self):
        oversized = build_image(APP_BASE, size=APP_MAX_RAW + 1)
        build_release(self.root)
        (self.root / "application.bin").write_bytes(oversized)
        (self.root / "application.hex").write_bytes(build_hex(oversized, APP_BASE))
        (self.root / "application.rbl").write_bytes(build_rbl(oversized))
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("does not fit the application partition", err)
        self.assertIn("exceeds partition limit", err)

    def test_bootloader_size_and_vector_table_bounds_fail(self):
        oversized_boot = build_image(BOOT_BASE, size=BOOT_MAX_RAW + 1)
        build_release(self.root)
        (self.root / "bootloader.bin").write_bytes(oversized_boot)
        (self.root / "bootloader.hex").write_bytes(build_hex(oversized_boot, BOOT_BASE))
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("bootloader.bin size", err)

        cases = (
            ("application", APP_BASE, build_image(APP_BASE, size=VECTOR_TABLE_MIN - 4), "too short"),
            ("application", APP_BASE, build_image(APP_BASE, sp=0x20000000), "stack pointer"),
            ("application", APP_BASE, build_image(APP_BASE, sp=0x20020004), "stack pointer"),
            ("application", APP_BASE, build_image(APP_BASE, sp=0x20010001), "stack pointer"),
            ("application", APP_BASE, build_image(APP_BASE, reset=APP_BASE + VECTOR_TABLE_MIN + 0x10), "Reset_Handler"),
            ("application", APP_BASE, build_image(APP_BASE, reset=BOOT_BASE + VECTOR_TABLE_MIN + 0x11), "Reset_Handler"),
            ("application", APP_BASE, build_image(APP_BASE, reset=APP_BASE + 1025), "Reset_Handler"),
            ("bootloader", BOOT_BASE, build_image(BOOT_BASE, reset=APP_BASE + VECTOR_TABLE_MIN + 0x11), "Reset_Handler"),
        )
        for target, base, bad_img, expected in cases:
            with self.subTest(target=target, expected=expected), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                app = build_release(root)
                (root / f"{target}.bin").write_bytes(bad_img)
                (root / f"{target}.hex").write_bytes(build_hex(bad_img, base))
                if target == "application":
                    (root / "application.rbl").write_bytes(build_rbl(bad_img))
                else:
                    (root / "application.rbl").write_bytes(build_rbl(app))
                code, err = run(root)
                self.assertEqual(code, 1)
                self.assertIn(expected, err)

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

    def test_hex_validation_fails(self):
        build_release(self.root)
        valid_app_hex = (self.root / "application.hex").read_text(encoding="ascii")
        valid_app_bin = (self.root / "application.bin").read_bytes()

        # Checksum mismatch
        lines = valid_app_hex.splitlines()
        bad_chk = lines[1][:-1] + ("0" if lines[1][-1] != "0" else "1")
        (self.root / "application.hex").write_text("\n".join([lines[0], bad_chk] + lines[2:]) + "\n", encoding="ascii")
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("checksum mismatch", err)

        # Missing EOF
        (self.root / "application.hex").write_text("\n".join(lines[:-1]) + "\n", encoding="ascii")
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("missing EOF", err)

        # Wrong load address (bootloader address inside application.hex)
        (self.root / "application.hex").write_bytes(build_hex(valid_app_bin, BOOT_BASE))
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("outside 0x08020000", err)

        # Payload mismatch against .bin
        (self.root / "application.hex").write_bytes(build_hex(bytes([0xAA]) * len(valid_app_bin), APP_BASE))
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("does not match application.bin", err)

        # Non-HEX garbage
        (self.root / "application.hex").write_text("not intel hex\n", encoding="ascii")
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("invalid Intel HEX prefix", err)

        # Overlapping data records
        overlap = "\n".join([
            _ihex_line(0, 0x04, struct.pack(">H", APP_BASE >> 16)),
            _ihex_line(0, 0x00, b"\x01\x02\x03\x04"),
            _ihex_line(2, 0x00, b"\x05\x06\x07\x08"),
            _ihex_line(0, 0x01, b""),
        ]) + "\n"
        (self.root / "application.hex").write_text(overlap, encoding="ascii")
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("overlapping data records", err)

    def test_bad_boot_config_fails(self):
        build_release(self.root)
        config = self.root / "rtconfig.h"
        config.write_text("/* no product code */\n", encoding="utf-8")
        code, err = run(self.root, "--boot-config", str(config))
        self.assertEqual(code, 1)
        self.assertIn("QBOOT_PRODUCT_CODE", err)

    def test_zip_edge_cases(self):
        build_release(self.root)
        zpath = self.root / "widetemp-windows-x64.zip"

        # Backslash separators normalize cleanly
        build_zip(zpath, backslash=True)
        code, err = run(self.root)
        self.assertEqual((code, err), (0, ""))

        # Corrupted CRC inside a valid zip container
        build_zip(zpath, compression=zipfile.ZIP_STORED)
        data = bytearray(zpath.read_bytes())
        needle = b"content of Qt6Core.dll"
        pos = data.find(needle)
        self.assertGreater(pos, 0)
        data[pos] ^= 0xFF
        zpath.write_bytes(data)
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("not a valid zip file", err)
        self.assertNotIn("Traceback", err)

        # Corrupted deflate stream (zlib.error) returns clean error
        build_zip(zpath, compression=zipfile.ZIP_DEFLATED)
        with zipfile.ZipFile(zpath) as archive:
            info = archive.getinfo("Qt6Core.dll")
            offset = info.header_offset + 30 + len(info.filename.encode("utf-8")) + len(info.extra)
        data = bytearray(zpath.read_bytes())
        data[offset] ^= 0xFF
        zpath.write_bytes(data)
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("not a valid zip file", err)
        self.assertNotIn("Traceback", err)

        # Duplicate normalized entry (empty before non-empty, and backslash/slash clash)
        with warnings.catch_warnings():
            warnings.simplefilter("ignore", UserWarning)
            build_zip(zpath, extra=[("Qt6Core.dll", b"duplicate")])
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("duplicate entry: Qt6Core.dll", err)

        with warnings.catch_warnings():
            warnings.simplefilter("ignore", UserWarning)
            build_zip(zpath, extra=[(r"platforms\qwindows.dll", b"duplicate")])
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("duplicate entry: platforms/qwindows.dll", err)

        # Unsafe paths
        for bad_path in ("../escape.dll", "/abs.dll", "C:/win.dll"):
            with self.subTest(bad_path=bad_path):
                build_zip(zpath, extra=[(bad_path, b"bad")])
                code, err = run(self.root)
                self.assertEqual(code, 1)
                self.assertIn("unsafe path", err)

        # Non-zip bytes
        zpath.write_bytes(b"not a zip archive")
        code, err = run(self.root)
        self.assertEqual(code, 1)
        self.assertIn("not a valid zip file", err)


class WorkflowHardening(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        paths = sorted(p for p in WORKFLOW_DIR.iterdir() if p.suffix in (".yml", ".yaml"))
        cls.workflows = {p.name: p.read_text(encoding="utf-8") for p in paths}

    def copy(self):
        return dict(self.workflows)

    def assertRejects(self, mutated, expected_substring):
        errors = validate_workflows(mutated)
        self.assertTrue(errors, f"expected error containing {expected_substring!r}")
        for err in errors:
            self.assertNotIn("failed to parse workflow", err)
        self.assertTrue(
            any(expected_substring in err for err in errors),
            f"expected {expected_substring!r} in {errors}",
        )

    def test_real_workflows_pass_all_checks(self):
        self.assertIn("ci-pipeline.yml", self.workflows)
        self.assertIn("pr-check.yml", self.workflows)
        self.assertIn("build-release.yml", self.workflows)
        self.assertIn("mirror-gitee.yml", self.workflows)
        self.assertEqual(validate_workflows(self.workflows), [])

    def test_equivalent_yaml_syntax_passes(self):
        mutated = self.copy()
        mutated["build-release.yml"] = mutated["build-release.yml"].replace(
            "branches: [main]", "branches: ['main']", 1
        )
        mutated["ci-pipeline.yml"] = mutated["ci-pipeline.yml"].replace(
            "if: matrix.target == 'application'",
            "if: ${{ matrix.target == 'application' }}",
            1,
        )
        self.assertEqual(validate_workflows(mutated), [])

    def test_counterexample_verify_step_or_job_disabled(self):
        mutated = self.copy()
        mutated["ci-pipeline.yml"] = mutated["ci-pipeline.yml"].replace(
            "      - name: Verify release artifacts before publishing\n",
            "      - name: Verify release artifacts before publishing\n        if: false\n",
            1,
        )
        self.assertRejects(mutated, "verify-release: missing or disabled verification step")

        for job_anchor, job_name in (("  verify-release:\n", "verify-release"), ("  windows:\n", "windows")):
            mutated_job = self.copy()
            mutated_job["ci-pipeline.yml"] = mutated_job["ci-pipeline.yml"].replace(
                job_anchor, job_anchor + "    if: false\n", 1
            )
            self.assertRejects(mutated_job, f"job '{job_name}' must not have an if condition")

    def test_counterexample_verify_args_removed(self):
        for flag in ('--expected-version "$version"', "--boot-config lince_FireExitingGuisherController-bootloader/rtconfig.h"):
            mutated = self.copy()
            self.assertIn(flag, mutated["ci-pipeline.yml"])
            mutated["ci-pipeline.yml"] = mutated["ci-pipeline.yml"].replace(flag, "", 1)
            self.assertRejects(mutated, "verify-release: missing or disabled verification step")

    def test_counterexample_attach_pair_removed_commented_or_ignored(self):
        for mode in ("delete", "comment", "ignore"):
            mutated = self.copy()
            target = '          python -W error tools/attach.py pair bootloader "$release/bootloader.elf" "$release/bootloader.bin"\n'
            self.assertIn(target, mutated["ci-pipeline.yml"])
            if mode == "delete":
                rep = ""
            elif mode == "comment":
                rep = "          # python -W error tools/attach.py pair bootloader \"$release/bootloader.elf\" \"$release/bootloader.bin\"\n"
            else:
                rep = target.rstrip("\n") + " || true\n"
            mutated["ci-pipeline.yml"] = mutated["ci-pipeline.yml"].replace(target, rep, 1)
            self.assertRejects(mutated, "verify-release: missing or disabled verification step")

    def test_counterexample_firmware_tests_disabled(self):
        mutated = self.copy()
        pattern = r"      - name: Run configuration storage regressions\n.*?(?=      - name: )"
        replaced, count = re.subn(pattern, "", mutated["ci-pipeline.yml"], count=1, flags=re.S)
        self.assertEqual(count, 1)
        mutated["ci-pipeline.yml"] = replaced
        self.assertRejects(mutated, "missing or disabled config storage regressions step")

        mutated_comment = self.copy()
        mutated_comment["ci-pipeline.yml"] = mutated_comment["ci-pipeline.yml"].replace(
            "          python -W error tools/test_dev_tasks.py -v\n",
            "          # python -W error tools/test_dev_tasks.py -v\n",
            1,
        )
        self.assertRejects(mutated_comment, "missing or disabled Python tests step")

    def test_counterexample_firmware_core_tests_disabled(self):
        mutated = self.copy()
        pattern = r"      - name: Run firmware core unit tests\n.*?(?=      - name: )"
        replaced, count = re.subn(pattern, "", mutated["ci-pipeline.yml"], count=1, flags=re.S)
        self.assertEqual(count, 1)
        mutated["ci-pipeline.yml"] = replaced
        self.assertRejects(mutated, "missing or disabled firmware core unit tests step")

        mutated_flag = self.copy()
        mutated_flag["ci-pipeline.yml"] = mutated_flag["ci-pipeline.yml"].replace(
            "ctest --test-dir build/firmware-core-ci --output-on-failure --no-tests=error",
            "ctest --test-dir build/firmware-core-ci --output-on-failure",
            1,
        )
        self.assertRejects(mutated_flag, "missing or disabled firmware core unit tests step")

    def test_counterexample_maintenance_continue_or_missing_no_tests(self):
        mutated_cont = self.copy()
        mutated_cont["ci-pipeline.yml"] = mutated_cont["ci-pipeline.yml"].replace(
            "      - name: Run maintenance UI widget tests\n",
            "      - name: Run maintenance UI widget tests\n        continue-on-error: true\n",
            1,
        )
        self.assertRejects(mutated_cont, "missing or disabled maintenance-ui tests step")

        mutated_comment = self.copy()
        mutated_comment["ci-pipeline.yml"] = mutated_comment["ci-pipeline.yml"].replace(
            "          ctest --test-dir build/maintenance-ui-ci --output-on-failure --no-tests=error\n",
            "          # ctest --test-dir build/maintenance-ui-ci --output-on-failure --no-tests=error\n",
            1,
        )
        self.assertRejects(mutated_comment, "missing or disabled maintenance-ui tests step")

        mutated_flag = self.copy()
        mutated_flag["ci-pipeline.yml"] = mutated_flag["ci-pipeline.yml"].replace(
            "ctest --test-dir build/maintenance-ui-ci --output-on-failure --no-tests=error",
            "ctest --test-dir build/maintenance-ui-ci --output-on-failure",
            1,
        )
        self.assertRejects(mutated_flag, "missing or disabled maintenance-ui tests step")

    def test_counterexample_maintenance_ui_missing_ctest(self):
        mutated = self.copy()
        target = "          ctest --test-dir build/maintenance-ui-ci --output-on-failure --no-tests=error\n"
        self.assertIn(target, mutated["ci-pipeline.yml"])
        mutated["ci-pipeline.yml"] = mutated["ci-pipeline.yml"].replace(target, "", 1)
        self.assertRejects(mutated, "missing or disabled maintenance-ui tests step")

    def test_counterexample_windows_package_cmake_exit_or_no_tests(self):
        mutated_exit = self.copy()
        target = "          cmake -S tests/tftp-download -B build/tftp-smoke @flags\n          if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }\n"
        self.assertIn(target, mutated_exit["ci-pipeline.yml"])
        mutated_exit["ci-pipeline.yml"] = mutated_exit["ci-pipeline.yml"].replace(
            target, "          cmake -S tests/tftp-download -B build/tftp-smoke @flags\n", 1
        )
        self.assertRejects(mutated_exit, "missing or disabled TFTP smoke and DLL checks step")

        mutated_nt = self.copy()
        mutated_nt["ci-pipeline.yml"] = mutated_nt["ci-pipeline.yml"].replace(
            "ctest --test-dir build/tftp-smoke -C Release --output-on-failure --no-tests=error",
            "ctest --test-dir build/tftp-smoke -C Release --output-on-failure",
            1,
        )
        self.assertRejects(mutated_nt, "missing or disabled TFTP smoke and DLL checks step")

    def test_counterexample_permissions_escalation(self):
        mutated_all = self.copy()
        mutated_all["ci-pipeline.yml"] = mutated_all["ci-pipeline.yml"].replace(
            "permissions:\n  contents: read\n",
            "permissions: write-all\n",
            1,
        )
        self.assertRejects(mutated_all, "write-all")

        mutated_job = self.copy()
        mutated_job["ci-pipeline.yml"] = mutated_job["ci-pipeline.yml"].replace(
            "  verify-release:\n    name: Verify release artifacts\n",
            "  verify-release:\n    name: Verify release artifacts\n    permissions:\n      actions: write\n",
            1,
        )
        self.assertRejects(mutated_job, "actions: write")

    def test_counterexample_concurrency_and_tag_filter(self):
        mutated_conc = self.copy()
        mutated_conc["build-release.yml"] = mutated_conc["build-release.yml"].replace(
            "  queue: max\n",
            "  queue: max\n  cancel-in-progress: true\n",
            1,
        )
        self.assertRejects(mutated_conc, "must not combine queue: max with cancel-in-progress: true")

        mutated_tag = self.copy()
        mutated_tag["build-release.yml"] = mutated_tag["build-release.yml"].replace(
            "tags: ['v*']", "tags: ['v*-rc*']", 1
        )
        self.assertRejects(mutated_tag, "exact 'v*'")

    def test_counterexample_event_gate_or_late_test(self):
        mutated_gate = self.copy()
        mutated_gate["ci-pipeline.yml"] = mutated_gate["ci-pipeline.yml"].replace(
            "      - name: Run maintenance UI widget tests\n",
            "      - name: Run maintenance UI widget tests\n        if: github.event_name == 'pull_request'\n",
            1,
        )
        self.assertRejects(mutated_gate, "missing or disabled maintenance-ui tests step")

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
        self.assertRejects(mutated_order, "maintenance-ui tests must run before upload-artifact")

    def test_counterexample_firmware_size_bounds_removed(self):
        mutated = self.copy()
        target = "            max_size=$((384 * 1024 - 96))\n"
        self.assertIn(target, mutated["ci-pipeline.yml"])
        mutated["ci-pipeline.yml"] = mutated["ci-pipeline.yml"].replace(target, "            max_size=$((384 * 1024))\n", 1)
        self.assertRejects(mutated, "missing or disabled firmware size bounds step")

    def test_counterexample_extra_unpinned_workflow(self):
        mutated = self.copy()
        mutated["extra.yml"] = (
            "name: Extra\n"
            "on:\n  workflow_dispatch:\n"
            "jobs:\n"
            "  run:\n"
            "    runs-on: ubuntu-latest\n"
            "    steps:\n"
            "      - uses: actions/checkout@v5\n"
        )
        self.assertRejects(mutated, "unpinned action 'actions/checkout@v5'")


class PackageOta(unittest.TestCase):
    def test_validate_application_firmware(self):
        package_ota.validate_application_firmware(build_image(APP_BASE, size=APP_MAX_RAW))
        bad_cases = (
            (b"", "must be 1.."),
            (build_image(APP_BASE, size=APP_MAX_RAW + 1), "96-byte QBoot tail fw_info"),
            (build_image(APP_BASE, size=VECTOR_TABLE_MIN - 1), "too short"),
            (build_image(APP_BASE, sp=0x00000000), "stack pointer"),
            (build_image(APP_BASE, sp=0x20000000), "stack pointer"),
            (build_image(APP_BASE, sp=0x20020004), "stack pointer"),
            (build_image(APP_BASE, sp=0x20010002), "stack pointer"),
            (build_image(APP_BASE, reset=APP_BASE + VECTOR_TABLE_MIN + 0x10), "Reset_Handler"),
            (build_image(APP_BASE, reset=BOOT_BASE + VECTOR_TABLE_MIN + 0x11), "Reset_Handler"),
            (build_image(APP_BASE, reset=APP_BASE + 0x11), "Reset_Handler"),
            (build_image(APP_BASE, size=1024, reset=APP_BASE + 1025), "Reset_Handler"),
        )
        for image, message in bad_cases:
            with self.subTest(size=len(image), message=message):
                with self.assertRaises(ValueError) as ctx:
                    package_ota.validate_application_firmware(image)
                self.assertIn(message, str(ctx.exception))

    def test_package_and_verifier_reject_same_invalid_images(self):
        cases = (
            (build_image(APP_BASE, size=APP_MAX_RAW + 1), "96-byte QBoot tail fw_info", "exceeds partition limit"),
            (build_image(APP_BASE, size=VECTOR_TABLE_MIN - 1), "too short for an STM32F407 vector table", "too short for an STM32F407 vector table"),
            (build_image(APP_BASE, sp=0x20000000), "invalid initial stack pointer in vector table: 0x20000000", "invalid initial stack pointer: 0x20000000"),
            (build_image(APP_BASE, reset=APP_BASE + 0x11), "invalid Reset_Handler vector: 0x08020011", "invalid Reset_Handler vector: 0x08020011"),
        )
        for image, pkg_msg, ver_msg in cases:
            with self.subTest(pkg_msg=pkg_msg), tempfile.TemporaryDirectory() as tmp:
                with self.assertRaises(ValueError) as ctx:
                    package_ota.validate_application_firmware(image)
                self.assertIn(pkg_msg, str(ctx.exception))
                root = Path(tmp)
                (root / "application.bin").write_bytes(image)
                (root / "bootloader.bin").write_bytes(build_image(BOOT_BASE, size=512, seed=9))
                problems = verify.check_firmware_images(root)
                self.assertTrue(any(ver_msg in p for p in problems), f"Expected {ver_msg!r} in {problems!r}")

    def test_package_roundtrip_passes_verifier(self):
        has_cc = any(shutil.which(c) for c in (os.environ.get("CC") or "", "gcc", "cc") if c)
        if not has_cc and not (ROOT / ".widetemp-tools" / "mingw" / "gcc.exe").is_file():
            self.skipTest("no host C compiler available for QuickLZ round-trip test")
        boot_cfg = ROOT / "lince_FireExitingGuisherController-bootloader" / "rtconfig.h"
        product = verify.read_product_code(boot_cfg)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            app = build_image(APP_BASE, size=4096, seed=7)
            boot = build_image(BOOT_BASE, size=512, seed=9)
            (root / "application.bin").write_bytes(app)
            (root / "application.hex").write_bytes(build_hex(app, APP_BASE))
            (root / "application.elf").write_bytes(b"data application.elf")
            (root / "bootloader.bin").write_bytes(boot)
            (root / "bootloader.hex").write_bytes(build_hex(boot, BOOT_BASE))
            (root / "bootloader.elf").write_bytes(b"data bootloader.elf")
            build_zip(root / "widetemp-windows-x64.zip")
            rbl_path = root / "application.rbl"
            package_ota.main([str(root / "application.bin"), str(rbl_path), VERSION, "1700000000", str(boot_cfg)])
            cfg = root / "rtconfig.h"
            cfg.write_text(f'#define QBOOT_PRODUCT_CODE "{product}"\n', encoding="utf-8")
            code, err = run(root, "--expected-version", VERSION, "--boot-config", str(cfg))
            self.assertEqual((code, err), (0, ""))


if __name__ == "__main__":
    unittest.main()
