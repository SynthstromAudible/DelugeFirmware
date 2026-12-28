"""Build the shipping image (RelWithDebInfo) as `dbt build` does, and report the SRAM heap it leaves.

Gate device-image:
    The build links the image against its SRAM heap floor (sdram_sections.x) and runs the staging and placement
    checks, so this fails when a change outgrows SRAM or puts code the render reaches in SDRAM. No other test links
    the device image, and CI builds only Release, whose image is smaller. Exit code: the build's. A cold build takes
    ~25 min; with the compile cache warm, mostly the link.
"""

from __future__ import annotations

import importlib
import os
import re
import subprocess
import sys
import time
from pathlib import Path

import util

ROOT = Path(__file__).resolve().parents[2]
LINKER_SCRIPT = ROOT / "src/platform/device/linker/sdram_sections.x"
CONFIG = "relwithdebinfo"


def floor_bytes(script: str) -> int:
    """A shipping image's SRAM heap floor, as @p script (sdram_sections.x) sets `__sram_heap_floor`."""
    match = re.search(r"__sram_heap_floor\s*=.*:\s*(\d+)\s*\*\s*1024\s*;", script)
    if match is None:
        raise LookupError("sdram_sections.x sets no __sram_heap_floor of N * 1024")
    return int(match.group(1)) * 1024


FLOOR = floor_bytes(LINKER_SCRIPT.read_text())


def heap(nm_output: str) -> int:
    """The SRAM heap's size, `__sram_heap_end - __sram_heap_base`, from `llvm-nm` output."""
    found = {}
    for line in nm_output.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] in ("__sram_heap_base", "__sram_heap_end"):
            found[parts[2]] = int(parts[0], 16)
    for name in ("__sram_heap_base", "__sram_heap_end"):
        if name not in found:
            raise LookupError(f"the image has no {name}")
    return found["__sram_heap_end"] - found["__sram_heap_base"]


def report(size: int, floor: int = FLOOR) -> str:
    return (
        f"device image: SRAM heap {size} B (floor {floor} B, margin {size - floor} B)"
    )


def main() -> int:
    # The image `dbt build` makes, built where it builds it: `dbt test` points its harnesses' cargo elsewhere.
    os.environ.pop("CARGO_TARGET_DIR", None)
    started = time.time()
    result = importlib.import_module("task-build").main([CONFIG])
    elf = ROOT / "build" / "RelWithDebInfo" / "deluge.elf"
    # Only an image this build staged: a failed link leaves the last one.
    if elf.is_file() and elf.stat().st_mtime >= started:
        nm = subprocess.run(
            [util.toolchain_llvm_tool("llvm-nm"), str(elf)],
            capture_output=True,
            text=True,
            check=True,
        ).stdout
        print(report(heap(nm)))
    return result


if __name__ == "__main__":
    sys.exit(main())
