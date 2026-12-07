"""Reject an application image larger than the app linker partition."""
import pathlib
import re
import sys


image = pathlib.Path(sys.argv[1])
script = pathlib.Path(sys.argv[2]).read_text(encoding="ascii")
region = re.search(r"(?m)^\s*ROM\s*\([^\n]*?\)\s*:[^\n]*?\bLENGTH\s*=\s*(\d+)([Kk]?)\b", script)
if region is None:
    raise SystemExit("cannot determine application Flash partition from linker script")
limit = int(region[1]) * (1024 if region[2] else 1)
size = image.stat().st_size
if not 0 < size <= limit:
    raise SystemExit(f"{image}: application Flash image exceeds partition or is empty ({size}/{limit} B)")
print(f"{image}: {size}/{limit} B ({limit - size} B available)")
