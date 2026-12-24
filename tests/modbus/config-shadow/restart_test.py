# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay a single FC16 in fresh processes, without clean database shutdown."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile


def replay_running_cut(exe, root):
    work = root / "running-cut"
    work.mkdir()
    result = subprocess.run([exe, "running-cut", "0", "0"], cwd=work, timeout=15)
    if result.returncode != 88:
        raise RuntimeError(f"running update did not stop after key write: {result.returncode}")
    sector = work / "restart.fdb.0"
    header = bytes.fromhex("ff ff ff 4b 56 30 30 3f 00 00 00 43 a4 1f 79 0f ff ff ff 18 00 00 00")
    record = header + b"kv_blob_running" + b"\xff" * 24
    if b"\x7f" + record not in sector.read_bytes():
        raise RuntimeError("missing pre-write running record")
    for _ in range(2):
        subprocess.run([exe, "running-check", "0", "0"], cwd=work, check=True, timeout=15)
        if b"\x07" + record not in sector.read_bytes():
            raise RuntimeError("recovery differs from the 63-byte board record")
    print("PASS interrupted running update: previous counters recovered, board record reproduced")


def replay(exe, root, count, full):
    def run(directory, action, arg=0, expected=0):
        cmd = [exe, action, str(count), str(arg)]
        if full:
            cmd.append("--full")
        result = subprocess.run(cmd, cwd=directory, stdout=subprocess.PIPE,
                                timeout=120 if full else 15, text=True)
        if result.returncode != expected:
            raise RuntimeError(f"{directory.name}: {action} expected exit {expected}, "
                               f"got {result.returncode}")
        return result.stdout

    # Every crash starts with exactly the same sector files as the clean run.
    seed = root / f"seed-{count}"
    seed.mkdir()
    run(seed, "seed")
    reference = shutil.copytree(seed, root / f"reference-{count}")
    steps, commit, erases, size = map(int, run(reference, "write").split())
    if not 1 < commit <= steps:
        raise RuntimeError(f"missing commit boundary for {count}")
    if count in (186, 197, 262) and not erases:
        raise RuntimeError(f"seed {count} no longer exercises garbage collection")
    run(reference, "check", 1)
    print(f"seed={count} slot={count % 2} operations={steps} commit={commit} "
          f"erases={erases} torn_prefixes={size - 1}", flush=True)
    for action, limit, code in (("write", steps, 86), ("tear", size - 1, 87)):
        for point in range(1, limit + 1):
            with tempfile.TemporaryDirectory(dir=root) as tmp:
                work = shutil.copytree(seed, Path(tmp) / f"{count}-{action}-{point}")
                run(work, action, point, expected=code)
                committed = action == "write" and point >= commit
                run(work, "check", int(committed))
            if full:
                print(f"PASS {action} {point}/{limit}", flush=True)
    print(f"PASS {steps + size - 1} interrupted saves", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("--full", action="store_true", help="exercise a 1 MiB database")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        if not args.full:
            replay_running_cut(args.exe.resolve(), Path(tmp))
        # Zero saves, both replacement slots, then both slots with GC.
        for n in ((186,) if args.full else (0, 2, 3, 197, 262)):
            replay(args.exe.resolve(), Path(tmp), n, args.full)
