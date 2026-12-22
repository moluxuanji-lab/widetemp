"""Check the actual linked STM32F407 PVD vector in both application builds."""
from pathlib import Path
import argparse
import struct
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--disabled", action="store_true", help="expect the weak startup handler")
disabled = parser.parse_args().disabled
kind = "W" if disabled else "T"
symbols = subprocess.check_output(["arm-none-eabi-nm", "rt-thread.elf"], text=True)
handlers = [int(line.split()[0], 16) for line in symbols.splitlines()
            if line.split()[1:] == [kind, "PVD_IRQHandler"]]
# PVD_IRQn == 1, after the 16 Cortex-M core vectors. Thumb bit must be set.
vector, = struct.unpack_from("<I", Path("rtthread.bin").read_bytes(), 17 * 4)
if len(handlers) != 1 or vector != (handlers[0] | 1):
    raise SystemExit(f"Wrong PVD vector {vector:#x}, {kind} handlers {handlers}")
print(f"PVD_IRQHandler {kind}, vector {vector:#010x}")
source = Path("board/ports/drv_sram.c").read_text(encoding="utf-8")
init = source[source.index("static int rt_hw_sram_init("):]
if init.index("sram_arm_voltage_reset();") > init.index("rt_memheap_init("):
    raise SystemExit("External heap registered before voltage protection")
