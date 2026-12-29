"""Build both local Windows distributions without touching the IDE build trees."""
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

if __package__:
    from . import dev, attach
else:
    import dev, attach

ROOT = dev.ROOT
CHAINS = ("gcc", "keil")
VERSION = "0.1.0"
DESKTOP = f"widetemp-windows-x64-v{VERSION}.zip"


def run(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


def validate_x64_dll(dll):
    if not dll.is_file():
        raise RuntimeError(f"Missing ZLG x64 SDK {dll.name}")
    with dll.open("rb") as stream:
        dos = stream.read(64)
        if len(dos) != 64 or dos[:2] != b"MZ":
            raise RuntimeError(f"Invalid x64 {dll.name} DOS header")
        offset = struct.unpack_from("<I", dos, 60)[0]
        stream.seek(offset)
        header = stream.read(26)
        if offset < 64 or len(header) != 26 or header[:4] != b"PE\0\0":
            raise RuntimeError(f"Invalid x64 {dll.name} PE header")
        machine, sections, optional_size, flags, magic = struct.unpack_from("<HH12xHHH", header, 4)
        if (machine != 0x8664 or magic != 0x20B or not flags & 0x2000
                or not sections or optional_size < 112
                or offset + 24 + optional_size + sections * 40 > dll.stat().st_size):
            raise RuntimeError(f"Expected x64 PE32+ {dll.name}")


def validate_zlg_sdk(sdk):
    def check_path(path):
        if (path.is_symlink() or path.resolve() != path.absolute()
                or getattr(path, "is_junction", lambda: False)()):
            raise RuntimeError(f"Unexpected SDK link: {path}")

    check_path(sdk)
    check_path(sdk / "zlgcan.dll")
    validate_x64_dll(sdk / "zlgcan.dll")
    kernels = sdk / "kerneldlls"
    check_path(kernels)
    config = kernels / "dll_cfg.ini"
    check_path(config)
    if not config.is_file() or not config.stat().st_size:
        raise RuntimeError("Missing or empty ZLG x64 SDK kerneldlls/dll_cfg.ini")

    # The vendor INI also lists optional adapters absent from the x64
    # distribution. It also ships 32-bit CANDevCore/CANDevice helpers.
    # Validate the actual USB driver, not unrelated optional adapters.
    has_usb = False
    for root, directories, files in os.walk(kernels, onerror=raise_walk_error):
        for name in directories + files:
            path = Path(root) / name
            check_path(path)
            if (path.parent == kernels and name in files
                    and name.lower() in ("usbcan.dll", "usbcan_e_64.dll")):
                validate_x64_dll(path)
                has_usb = True
    if not has_usb:
        raise RuntimeError("Missing kerneldlls x64 USBCAN driver")


def raise_walk_error(error):
    raise error


def desktop(work, tools, env):
    print("Building Windows x64 Release...", flush=True)
    sdk_path = os.environ.get("ZLGCAN_SDK_ROOT", "").strip()
    allow_missing_zlg = os.environ.get("WIDETEMP_ALLOW_MISSING_ZLGCAN") == "1"
    if not sdk_path and not allow_missing_zlg:
        raise RuntimeError(
            "ZLGCAN_SDK_ROOT is required for a CAN-capable Windows release; "
            "set WIDETEMP_ALLOW_MISSING_ZLGCAN=1 only for an explicit CAN-less package")
    curl = ROOT / "build/curl"
    mingw = Path(tools["mingw"])
    dev.prepare_curl(curl, mingw / "gcc.exe", env)
    build = work / "qt"
    run(tools["cmake"], "-S", dev.DESK, "-B", build, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_CXX_COMPILER={mingw / 'g++.exe'}",
        f"-DCMAKE_PREFIX_PATH={tools['qt']}", f"-DCURL_DIR={curl / 'install/lib/cmake/CURL'}", env=env)
    run(tools["cmake"], "--build", build, "--parallel", "4", env=env)
    package = work / "windows"
    package.mkdir()
    for path in (build / "Widetemp.exe", ROOT / "README.md", ROOT / "LICENSE"):
        shutil.copyfile(path, package / path.name)
    shutil.copyfile(curl / "install/LICENSE-libcurl.txt", package / "LICENSE-libcurl.txt")
    run(Path(tools["qt"]) / "bin/windeployqt.exe", "--release", "--compiler-runtime",
        "--translations", "zh_CN", "--no-system-dxc-compiler", package / "Widetemp.exe", env=env)
    translation_dest = package / "translations"
    translation_dest.mkdir(exist_ok=True)
    for name in ("qtbase_zh_CN.qm", "qt_zh_CN.qm"):
        source = Path(tools["qt"]) / "translations" / name
        if not source.is_file() or not source.stat().st_size:
            raise RuntimeError(f"Missing Qt Chinese translation: {name}")
        shutil.copyfile(source, translation_dest / name)
    for name in ("Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll", "Qt6Network.dll", "Qt6SerialPort.dll",
                 "platforms/qwindows.dll",
                 "libstdc++-6.dll", "libgcc_s_seh-1.dll", "libwinpthread-1.dll",
                 "translations/qtbase_zh_CN.qm", "translations/qt_zh_CN.qm"):
        if not (package / name).is_file() or not (package / name).stat().st_size:
            raise RuntimeError(f"Missing Windows dependency: {name}")
    if sdk_path:
        sdk = Path(sdk_path)
        validate_zlg_sdk(sdk)
        shutil.copyfile(sdk / "zlgcan.dll", package / "zlgcan.dll", follow_symlinks=False)
        shutil.copytree(sdk / "kerneldlls", package / "kerneldlls")
    else:
        print("WARNING: building an explicit CAN-less package without zlgcan.dll/kerneldlls",
              file=sys.stderr, flush=True)
    shutil.make_archive(str(work / Path(DESKTOP).stem), "zip", package)


def firmware(work, tools, env):
    objcopy = Path(tools["armBin"]) / "arm-none-eabi-objcopy.exe"
    for target, suffix in (("application", ""), ("bootloader", "-bootloader")):
        base = work / target
        print(f"Preparing clean {target} sources...", flush=True)
        shutil.copytree(ROOT / (dev.APP + suffix), base, ignore=shutil.ignore_patterns(
            "build", "__pycache__", ".git", ".sconsign.dblite", "*.o", "rt-thread.elf",
            "rt-thread.axf", "rtthread.bin", "rt-thread.map"))
        print(f"GCC Release: {target}", flush=True)
        run(tools["scons"], "-j4", cwd=base, env=dict(os.environ, RTT_BUILD="release",
            RTT_CC="gcc", RTT_EXEC_PATH=tools["armBin"], RTT_ROOT=str(base / "rt-thread")))
        collect(work / "gcc", target, base, "elf", objcopy)

        print(f"Keil Rebuild: {target}", flush=True)
        log = base / "release.log"
        result = subprocess.run([tools["keil"], "-r", "project.uvprojx", "-t", "rt-thread",
                                 "-j0", "-sg", "-o", str(log)], cwd=base)
        report = log.read_text(errors="replace") if log.exists() else ""
        if result.returncode not in (0, 1) or " - 0 Error(s)," not in report:
            raise RuntimeError(f"Keil {target} failed ({result.returncode})\n{report}")
        print("\n".join(report.splitlines()[-4:]), flush=True)
        collect(work / "keil", target, base / "build/keil/Obj", "axf", objcopy)

    stamp = int(time.time())
    for chain in CHAINS:
        out = work / chain
        run(sys.executable, ROOT / ".github/scripts/package-ota.py", out / "application.bin",
            out / "application.rbl", VERSION, str(stamp), work / "bootloader/rtconfig.h",
            env=env)


def collect(out, target, source, ext, objcopy):
    binary = source / "rtthread.bin"
    symbols = source / ("rt-thread." + ext)
    if attach.image_digest(symbols.read_bytes(), target, keil=ext == "axf") != attach.digest(binary.read_bytes()):
        raise RuntimeError(f"{target} {ext} and BIN payloads differ")
    shutil.copyfile(symbols, out / f"{target}.{ext}")
    shutil.copyfile(binary, out / f"{target}.bin")
    # Keil AXF also contains RAM sections. Encode only the verified flash bytes.
    run(objcopy, "-I", "binary", "-O", "ihex", "--change-addresses",
        hex(attach.SLOTS[target][0]), binary, out / f"{target}.hex")


def finish(out, archive):
    symbol = {"gcc": "elf", "keil": "axf"}[out.name]
    expected = {f"{target}.{ext}" for target in attach.SLOTS for ext in ("bin", "hex", symbol)}
    expected.update(("application.rbl", DESKTOP))
    shutil.copyfile(archive, out / DESKTOP)
    actual = {path.name for path in out.iterdir()}
    if actual != expected:
        raise RuntimeError(f"{out.name} release: missing {sorted(expected - actual)}, "
                           f"unexpected {sorted(actual - expected)}")
    for path in out.iterdir():
        if path.is_symlink() or not path.is_file() or not path.stat().st_size:
            raise RuntimeError(f"Invalid or empty release file: {path}")
    for path in list(out.iterdir()):
        if path.name != DESKTOP:
            path.rename(out / f"widetemp-{path.stem}-v{VERSION}{path.suffix}")
    sums = []
    for path in sorted(out.iterdir()):
        sums.append(f"{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.name}\n")
    (out / "SHA256SUMS.txt").write_bytes("".join(sums).encode("ascii"))


def publish(work, dist):
    # Move only the two managed directories. Keep prior packages until both replacements succeed.
    for path in (dist, *(dist / chain for chain in CHAINS)):
        if path.is_symlink() or path.resolve() != path.absolute() or (path.exists() and not path.is_dir()):
            raise RuntimeError(f"Unexpected distribution path: {path}")
    dist.mkdir(exist_ok=True)
    previous = Path(tempfile.mkdtemp(dir=dist, prefix=".previous-"))
    installed = []
    try:
        for chain in CHAINS:
            dest = dist / chain
            if dest.exists():
                dest.rename(previous / chain)
            (work / chain).rename(dest)
            installed.append(chain)
    except BaseException:
        for chain in reversed(installed):
            (dist / chain).rename(work / chain)
        for old in previous.iterdir():
            old.rename(dist / old.name)
        previous.rmdir()
        raise
    shutil.rmtree(previous)


def main():
    tools = dev.find_tools()
    dev.need(tools, "qt", "mingw", "ninja", "cmake", "armBin", "scons", "keil")
    env = dict(os.environ, CC=str(Path(tools["mingw"]) / "gcc.exe"))
    env["PATH"] = os.pathsep.join(map(str, (Path(tools["qt"]) / "bin", tools["mingw"],
        Path(tools["ninja"]).parent, Path(tools["cmake"]).parent, env.get("PATH", ""))))
    build = ROOT / "build"
    if build.resolve() != build.absolute():
        raise RuntimeError("Refusing redirected build directory")
    build.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=build, prefix="rel-") as tmp:
        work = Path(tmp)
        for chain in CHAINS:
            (work / chain).mkdir()
        with ThreadPoolExecutor(max_workers=1) as executor:
            windows = executor.submit(desktop, work, tools, env)
            firmware(work, tools, env)
            windows.result()
        for chain in CHAINS:
            finish(work / chain, work / DESKTOP)
        publish(work, ROOT / "dist")
    print("Local release complete:", ROOT / "dist/gcc", ROOT / "dist/keil")


if __name__ == "__main__":
    main()
