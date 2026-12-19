"""Explicit J-Link download and readback checks for VS Code."""
import argparse
from pathlib import Path
import subprocess
import tempfile

if __package__:
    from . import attach, dev
else:
    import attach, dev


def prepare_debug(base, target):
    folder = base / "build/verify"
    if folder.resolve() != folder.absolute():
        raise ValueError("Redirected verification directory")
    folder.mkdir(parents=True, exist_ok=True)
    for name in ("verified.elf", "flash.bin", "read.gdb"):
        (folder / name).unlink(missing_ok=True)
    _, raw, image = attach.matching_symbols(base, target)
    attach.replace_file(folder / "input.elf", raw)
    start = attach.SLOTS[target][0]
    # Read through the same GDB connection used for debugging, before breakpoints.
    script = (f"dump binary memory build/verify/flash.bin {start:#x} {start+len(image):#x}\n"
              f"shell py -3 ../tools/probe.py check {target}\n")
    attach.replace_file(base / "build/verify/read.gdb", script.encode("ascii"))


def check(base, target):
    folder = base / "build/verify"
    if folder.resolve() != folder.absolute():
        raise ValueError("Redirected verification directory")
    verified = folder / "verified.elf"
    verified.unlink(missing_ok=True)
    flash = folder / "flash.bin"
    try:
        actual = attach.digest(flash.read_bytes())
    finally:
        flash.unlink(missing_ok=True)
    _, symbols, image = attach.matching_symbols(base, target)
    if actual != attach.digest(image) or symbols != (folder / "input.elf").read_bytes():
        raise ValueError(f"{target}: chip Flash differs from local firmware. Debug refused.")
    # GDB 10 does not propagate shell exit codes. Its subsequent symbol-file
    # command must fail unless this session produced verified symbol bytes.
    attach.replace_file(verified, symbols)
    print(f"{target} Flash verified: {actual}")


def download(base, target):
    _, _, image = attach.matching_symbols(base, target)
    tools = dev.find_tools()
    dev.need(tools, "jlink")
    commander = Path(tools["jlink"]).with_name("JLink.exe")
    address = hex(attach.SLOTS[target][0])
    print(f"Programming {target} at {address}, {len(image)} bytes", flush=True)
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        (folder / "image.bin").write_bytes(image)
        (folder / "download.jlink").write_text(
            f"LoadFile image.bin {address}\nVerifyBin image.bin {address}\nr\ng\nexit\n", encoding="ascii")
        subprocess.run([str(commander), "-Device", "STM32F407ZE", "-If", "SWD", "-Speed", "4000",
                        "-NoGui", "1", "-ExitOnError", "1", "-AutoConnect", "1",
                        "-CommandFile", "download.jlink"], cwd=folder, check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    actions = {"debug": prepare_debug, "check": check, "download": download}
    parser.add_argument("action", choices=actions)
    parser.add_argument("target", choices=attach.SLOTS)
    args = parser.parse_args()
    base = dev.ROOT / (dev.APP + ("-bootloader" if args.target == "bootloader" else ""))
    try:
        actions[args.action](base, args.target)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"J-Link {args.action} failed: {error}\n")
