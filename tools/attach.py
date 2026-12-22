"""Select local symbols matching the firmware BIN. No probe I/O."""
import argparse
import hashlib
import os
from pathlib import Path
import struct
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
_OTA_SCRIPT_DIR = str(ROOT / ".github" / "scripts")
if _OTA_SCRIPT_DIR not in sys.path:
    sys.path.insert(0, _OTA_SCRIPT_DIR)

from ota_image import SLOTS  # noqa: E402
ELF32 = struct.Struct("<16sHHIIIIIHHHHHH")
PROGRAM = struct.Struct("<8I")
SECTION = struct.Struct("<10I")


def digest(data):
    return hashlib.sha256(data).hexdigest()


def image_digest(elf, target, *, keil=False):
    """Reconstruct the flash image by load address; ignore zero-fill RAM and debug data."""
    lo, hi = SLOTS[target]
    ident, kind, cpu, ver, entry, phoff, shoff, _, size, ps, pn, ss, sn, _ = ELF32.unpack_from(elf)
    if (not ident.startswith(b"\x7fELF\x01\x01\x01") or (kind, cpu, ver) != (2, 40, 1)
            or (size, ps, ss) != (ELF32.size, PROGRAM.size, SECTION.size)
            or phoff + pn * ps > len(elf) or shoff + sn * ss > len(elf)):
        raise ValueError("Expected an intact ARM ELF32 little-endian executable")
    # A stripped file can still produce an identical BIN. Require a real symbol table.
    sections = (SECTION.unpack_from(elf, shoff + i * ss) for i in range(sn))
    if not any(s[1] == 2 and s[9] == 16 and s[5] > 16 and s[4] + s[5] <= len(elf)
               for s in sections):
        raise ValueError("Missing ELF symbols; select the original unstripped ELF")
    segments = []
    executable = []
    for i in range(pn):
        ptype, offset, _, address, length, memsz, flags, _ = PROGRAM.unpack_from(elf, phoff + i * ps)
        if ptype != 1 or not length:  # PT_LOAD with file-backed bytes
            continue
        if (address < lo or address + length > hi or length > memsz
                or offset + length > len(elf)):
            raise ValueError(f"Invalid {target} load range; check application vs bootloader")
        segments.append((address, offset, length))
        if flags & 1:
            executable.append(range(address, address + length))
    segments.sort()
    if not segments or segments[0][0] != lo or segments[0][2] < 8:
        raise ValueError(f"Missing {target} vectors at 0x{lo:08X}")
    image = bytearray()
    for addr, offset, length in segments:
        gap = addr - lo - len(image)
        if gap < 0:
            raise ValueError("Overlapping ELF load segments")
        image.extend(bytes(gap))
        image.extend(elf[offset:offset + length])
    # Compare code addresses without the Thumb bit. This checks image identity, not the initial stack.
    reset, = struct.unpack_from("<I", image, 4)
    # Arm linker may use __main as the entry while the vectors point to Reset_Handler.
    if not (reset & 1 and lo <= reset < lo + len(image)):
        raise ValueError("Unexpected reset vector")
    if keil:
        if not all(any((pc & ~1) in region for region in executable) for pc in (reset, entry)):
            raise ValueError("AXF entry or reset vector outside executable image")
    elif (reset & ~1) != (entry & ~1):
        raise ValueError("Unexpected reset vector or entry point")
    return digest(image)


def replace_file(path, data):
    with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
        staged = Path(tmp) / "new"
        staged.write_bytes(data)
        os.replace(staged, path)


def matching_symbols(base, target):
    image = (base / "rtthread.bin").read_bytes()
    expected = digest(image)
    matches = []
    errors = []
    for ext in ("elf", "axf"):
        path = base / ("rt-thread." + ext)
        try:
            raw = path.read_bytes()
            if image_digest(raw, target, keil=ext == "axf") != expected:
                raise ValueError("BIN payload differs")
            matches.append((path, raw))
        except (FileNotFoundError, ValueError, struct.error) as exc:
            errors.append(f"{path.name}: {exc}")
    if not matches:
        raise ValueError("No symbols match rtthread.bin. " + " / ".join(errors))
    if len(matches) != 1:
        raise ValueError("Both ELF and AXF match rtthread.bin. Keep only the intended symbol file.")
    path, raw = matches[0]
    print(f"{target}: {'Keil' if path.suffix == '.axf' else 'GCC'} symbols {path} match BIN SHA-256 {expected}")
    return path, raw, image


def select_symbols(base, target):
    # Cortex-Debug needs a fixed executable path. Stage only the verified bytes.
    output = base / "build/attach/rt-thread.elf"
    if output.is_symlink() or output.resolve() != output.absolute():
        raise ValueError("Refusing redirected Attach output")
    output.parent.mkdir(parents=True, exist_ok=True)
    output.unlink(missing_ok=True)
    path, raw, _ = matching_symbols(base, target)
    replace_file(output, raw)
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    auto = commands.add_parser("select", help="Select the unique ELF or AXF matching the project BIN")
    auto.add_argument("target", choices=SLOTS)
    pair = commands.add_parser("pair", help="Compare build artifacts offline without connecting to a probe")
    pair.add_argument("target", choices=SLOTS)
    pair.add_argument("elf", type=Path)
    pair.add_argument("binary", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "select":
            folder = "lince_FireExitingGuisherController" + ("-bootloader" if args.target == "bootloader" else "")
            select_symbols(ROOT / folder, args.target)
            return
        if args.command == "pair":
            raw = args.elf.read_bytes()
            expected = digest(args.binary.read_bytes())
            if image_digest(raw, args.target, keil=args.elf.suffix.lower() == ".axf") != expected:
                raise ValueError("ELF and BIN payloads differ")
            print(f"{args.target} artifacts OK; ELF SHA-256: {digest(raw)}; BIN SHA-256: {expected}")
            return
    except (OSError, ValueError, struct.error, RuntimeError) as exc:
        parser.exit(1, f"Artifact comparison failed: {exc}\n")


if __name__ == "__main__":
    main()
