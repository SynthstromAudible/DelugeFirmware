# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The device image's memory routines are the firmware's own (src/platform/mem).

Rust's compiler_builtins defines memcpy, memset, memmove and the run-time ABI's __aeabi_mem* weakly, and its routines
are 2-4x slower than ours. Which definition a link keeps can depend on the order of its inputs, so a staged image is
checked: every name is defined, the run-time ABI's names are ours (the copies and moves alias memcpy and memmove; the
fills fall through into memset and end where it ends), and no compiler_builtins memory routine is linked.
"""

from __future__ import annotations

import subprocess
from pathlib import Path

COPIES = ("__aeabi_memcpy", "__aeabi_memcpy4", "__aeabi_memcpy8")
MOVES = ("__aeabi_memmove", "__aeabi_memmove4", "__aeabi_memmove8")
FILLS = (
    "__aeabi_memset",
    "__aeabi_memset4",
    "__aeabi_memset8",
    "__aeabi_memclr",
    "__aeabi_memclr4",
    "__aeabi_memclr8",
)
# compiler_builtins' memory module, as its mangled names spell it (`…17compiler_builtins3mem6memcpy`).
BUILTINS_MEMORY = "17compiler_builtins3mem"


class MemoryRoutineError(RuntimeError):
    """The image's memory routines are not the firmware's own."""


def symbols(nm_output: str) -> dict[str, tuple[int, int]]:
    """Each defined symbol of `llvm-nm -S --defined-only` output: its address (the Thumb bit cleared) and size."""
    found = {}
    for line in nm_output.splitlines():
        fields = line.split()
        if len(fields) != 4:
            continue
        address, size, _, name = fields
        found[name] = (int(address, 16) & ~1, int(size, 16))
    return found


def problems(found: dict[str, tuple[int, int]]) -> list[str]:
    """Why the image's memory routines are not the firmware's own; empty when they are."""
    missing = [
        name
        for name in ("memcpy", "memset", "memmove", *COPIES, *MOVES, *FILLS)
        if name not in found
    ]
    if missing:
        return [f"not defined: {', '.join(missing)}"]
    out = []
    for names, target in ((COPIES, "memcpy"), (MOVES, "memmove")):
        for name in names:
            if found[name][0] != found[target][0]:
                out.append(f"{name} is not {target}")
    memset_end = sum(found["memset"])
    for name in FILLS:
        address, size = found[name]
        if address > found["memset"][0] or address + size != memset_end:
            out.append(f"{name} does not fall through into memset")
    builtins = sorted(name for name in found if BUILTINS_MEMORY in name)
    if builtins:
        out.append(
            f"compiler_builtins' memory routines are linked: {', '.join(builtins)}"
        )
    return out


def check(elf: Path, nm: Path) -> None:
    """Raises MemoryRoutineError when @p elf's memory routines are not the firmware's own."""
    output = subprocess.run(
        [str(nm), "-S", "--defined-only", str(elf)],
        check=True,
        capture_output=True,
        text=True,
    ).stdout
    found = problems(symbols(output))
    if found:
        raise MemoryRoutineError(f"{elf}: " + "; ".join(found))
