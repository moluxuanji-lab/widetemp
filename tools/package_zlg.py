"""Copy only the pinned ZLG runtime from the v0.1.0 desktop release."""
import argparse
import hashlib
from pathlib import Path
import zipfile

if __package__:
    from .release import validate_zlg_sdk
else:
    from release import validate_zlg_sdk

# Digest of sorted SDK paths and file hashes, independent of ZIP metadata.
SDK_SHA256 = "ac14c0f17f1b99e52505f14fa2db6febf8f8926cc066e36db7179236ec103d91"


def package_zlg(archive, destination=None):
    with zipfile.ZipFile(archive) as desktop:
        files = {}
        for entry in desktop.infolist():
            name = entry.filename.replace("\\", "/")
            if entry.is_dir() or not (name == "zlgcan.dll" or name.startswith("kerneldlls/")):
                continue
            if name in files or ".." in name.split("/") or ":" in name:
                raise RuntimeError(f"Invalid ZLG runtime path: {name}")
            files[name] = entry
        digest = hashlib.sha256()
        for name in sorted(files):
            digest.update(name.encode("utf-8") + b"\0")
            digest.update(hashlib.sha256(desktop.read(files[name])).digest())
        if digest.hexdigest() != SDK_SHA256:
            raise RuntimeError(f"Missing or modified ZLG runtime files ({len(files)} found)")
        if destination is not None:
            for name, entry in files.items():
                target = destination / name
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(desktop.read(entry))
            validate_zlg_sdk(destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--install-to", type=Path)
    args = parser.parse_args()
    package_zlg(args.archive, args.install_to)
