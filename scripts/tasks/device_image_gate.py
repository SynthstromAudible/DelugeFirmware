# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Build the shipping image (RelWithDebInfo) as `dbt build` does, and report the SRAM heap it leaves.

Gate device-image:
    The build links the image against its SRAM heap floor (sdram_sections.x) and runs the staging and placement
    checks, so this fails when a change outgrows SRAM or puts code the render reaches in SDRAM. No other test links
    the device image, and CI builds only Release, whose image is smaller. The gate judges the heap against the floor
    itself, and refuses a build tree configured for a measurement image (a bench, the trace log floor), which links
    with a lower floor. A cold build takes ~25 min; with the compile cache warm, mostly the link.
"""

from __future__ import annotations

import importlib
import os
import re
import subprocess
import sys
from collections.abc import Mapping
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


# The cache entries that make the device crate link a measurement image, whose floor is lower (build/device.rs).
MEASUREMENT_BENCHES = ("DELUGE_DSP_BENCH", "DELUGE_STREAM_BENCH")
CMAKE_TRUE = {"1", "ON", "YES", "TRUE", "Y"}


def _cache(build: Path) -> dict[str, str]:
    """The entries of `build`'s CMakeCache.txt, by name without type."""
    cache = build / "CMakeCache.txt"
    entries = {}
    if cache.is_file():
        for line in cache.read_text().splitlines():
            name, sep, value = line.partition("=")
            if sep and not line.startswith(("#", "//")):
                entries[name.split(":", 1)[0]] = value.strip()
    return entries


def measurement_tree(build: Path) -> str | None:
    """Why the C++ tree at `build` makes a measurement image rather than the shipping one; None when it does not."""
    entries = _cache(build)
    for bench in MEASUREMENT_BENCHES:
        if entries.get(bench, "").upper() in CMAKE_TRUE:
            return f"{bench} is on"
    if entries.get("DELUGE_LOG_FLOOR") == "trace":
        return "DELUGE_LOG_FLOOR is trace"
    return None


def build_env(env: Mapping[str, str], root: Path) -> dict[str, str]:
    """`env` for the build, without the target directory `dbt test` gives its harnesses, so the image is built where
    `dbt build` builds it. A CARGO_TARGET_DIR of the developer's own is kept, as `dbt build` keeps it."""
    harness = root / importlib.import_module("test_builds").SHARED_TARGET_SUBDIR
    return {
        k: v
        for k, v in env.items()
        if not (k == "CARGO_TARGET_DIR" and root / v == harness)
    }


def verdict(build_result: int, size: int | None, floor: int = FLOOR) -> int:
    """The gate's exit code: the build's when it failed; else 1 when the heap is unknown or under the floor."""
    if build_result != 0:
        return build_result
    return 0 if size is not None and size >= floor else 1


def main() -> int:
    build = ROOT / "build"
    why = measurement_tree(build)
    if why is not None:
        print(
            f"device image: build/ is configured for a measurement image ({why}), whose floor is lower: "
            "reconfigure it for the shipping image (./dbt configure)"
        )
        return 2
    env = build_env(os.environ, ROOT)
    os.environ.pop("CARGO_TARGET_DIR", None)
    os.environ.update(env)
    elf = build / "RelWithDebInfo" / "deluge.elf"
    # Any ELF after the build is this build's: a failed link would otherwise leave the last one in place.
    elf.unlink(missing_ok=True)
    result = importlib.import_module("task-build").main([CONFIG])
    size = None
    if elf.is_file():
        try:
            nm = subprocess.run(
                [util.toolchain_llvm_tool("llvm-nm"), str(elf)],
                capture_output=True,
                text=True,
                check=True,
            ).stdout
            size = heap(nm)
            print(report(size))
        except (OSError, subprocess.CalledProcessError, LookupError) as e:
            print(f"device image: cannot read the heap from {elf}: {e}")
    return verdict(result, size)


if __name__ == "__main__":
    sys.exit(main())
