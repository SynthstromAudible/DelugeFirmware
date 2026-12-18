# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for memory_routines: a staged image's memory routines are the firmware's own."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import memory_routines


def nm_line(address: int, size: int, name: str, kind: str = "T") -> str:
    return f"{address:08x} {size:08x} {kind} {name}"


def ours() -> list[str]:
    """An image's symbols laid out as src/platform/mem lays them: memclr falls into memset's argument swap, which
    falls into memset; the copies and moves alias memcpy and memmove."""
    lines = [
        nm_line(0x20001000, 0x5C, name, "t")
        for name in ("__aeabi_memclr", "__aeabi_memclr4", "__aeabi_memclr8")
    ]
    lines += [
        nm_line(0x20001003, 0x5A, name, "t")
        for name in ("__aeabi_memset", "__aeabi_memset4", "__aeabi_memset8")
    ]
    lines.append(nm_line(0x20001009, 0x54, "memset"))
    lines.append(nm_line(0x20001080, 0x4E0, "memcpy"))
    lines += [
        nm_line(0x20001080, 0x4E0, name, "t")
        for name in ("__aeabi_memcpy", "__aeabi_memcpy4", "__aeabi_memcpy8")
    ]
    lines.append(nm_line(0x20001561, 0x1A0, "memmove"))
    lines += [
        nm_line(0x20001561, 0x1A0, name, "t")
        for name in ("__aeabi_memmove", "__aeabi_memmove4", "__aeabi_memmove8")
    ]
    return lines


def check(lines: list[str]) -> list[str]:
    return memory_routines.problems(memory_routines.symbols("\n".join(lines)))


class MemoryRoutines(unittest.TestCase):
    def test_the_firmware_s_own_layout_passes(self):
        self.assertEqual(check(ours()), [])

    def test_a_missing_name_is_named(self):
        lines = [line for line in ours() if not line.endswith(" __aeabi_memclr8")]
        self.assertEqual(check(lines), ["not defined: __aeabi_memclr8"])

    def test_a_copy_elsewhere_than_memcpy_fails(self):
        lines = [
            nm_line(0x20009000, 0x18, "__aeabi_memcpy4", "t")
            if line.endswith(" __aeabi_memcpy4")
            else line
            for line in ours()
        ]
        self.assertEqual(check(lines), ["__aeabi_memcpy4 is not memcpy"])

    def test_a_fill_that_does_not_reach_memset_fails(self):
        lines = [
            nm_line(0x20009000, 0x22, "__aeabi_memset", "t")
            if line.endswith(" __aeabi_memset")
            else line
            for line in ours()
        ]
        self.assertEqual(
            check(lines), ["__aeabi_memset does not fall through into memset"]
        )

    def test_compiler_builtins_memory_routines_fail(self):
        name = "_RNvNtCs8FxzMnCe1Dh_17compiler_builtins3mem6memcpy"
        lines = [*ours(), nm_line(0x2000A000, 0x138, name, "t")]
        self.assertEqual(
            check(lines), [f"compiler_builtins' memory routines are linked: {name}"]
        )

    def test_lines_without_a_size_are_skipped(self):
        self.assertEqual(
            memory_routines.symbols("20001000 T start\n20001080 0000004e T memcpy"),
            {"memcpy": (0x20001080, 0x4E)},
        )


if __name__ == "__main__":
    unittest.main()
