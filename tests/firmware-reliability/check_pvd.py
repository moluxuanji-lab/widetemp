"""Check the actual linked STM32F407 PVD vector in an opt-in application build."""
from pathlib import Path
import struct
import subprocess

symbols = subprocess.check_output(["arm-none-eabi-nm", "rt-thread.elf"], text=True)
handlers = [int(line.split()[0], 16) for line in symbols.splitlines()
            if line.split()[1:] == ["T", "PVD_IRQHandler"]]
# PVD_IRQn == 1, after the 16 Cortex-M core vectors. Thumb bit must be set.
vector, = struct.unpack_from("<I", Path("rtthread.bin").read_bytes(), 17 * 4)
if len(handlers) != 1 or vector != (handlers[0] | 1):
    raise SystemExit(f"Wrong PVD vector {vector:#x}, strong handlers {handlers}")
source = Path("board/ports/drv_sram.c").read_text(encoding="utf-8")
init = source[source.index("static int rt_hw_sram_init("):]
if init.index("sram_arm_voltage_reset();") > init.index("rt_memheap_init("):
    raise SystemExit("External heap registered before voltage protection")
