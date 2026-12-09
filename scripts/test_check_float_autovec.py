# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""check_float_autovec.py: which units it compiles, how it rewrites their commands, which remarks it counts, and
(with a clang for armv7a on the path) that the remark it looks for is the one Clang gives a plain float loop and
withholds from a marked one.

Gate float-autovec-selftest:
    the check takes a multi-config tree's Release C and C++ units only; it drops a unit's output, dependency files
    and -flto=thin and asks for the vectorizer's analysis remarks; it counts each site of either float refusal ("unsafe
    FP support", or a reduction it may not reorder) once and no other remark; and, with clang for armv7a, a plain
    float loop and a float sum each draw the refusal while a loop marked vectorize(enable) or
    vectorize(disable) interleave(disable) draws none
"""

from __future__ import annotations

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from typing import ClassVar

import check_float_autovec as check


class Units(unittest.TestCase):
    def test_takes_the_release_c_and_cpp_units_only(self):
        commands = [
            {
                "file": "/a.cpp",
                "command": 'clang -DCMAKE_INTDIR=\\"Release\\" -c a.cpp',
            },
            {"file": "/a.cpp", "command": 'clang -DCMAKE_INTDIR=\\"Debug\\" -c a.cpp'},
            {"file": "/b.c", "command": 'clang -DCMAKE_INTDIR=\\"Release\\" -c b.c'},
            {"file": "/c.S", "command": 'clang -DCMAKE_INTDIR=\\"Release\\" -c c.S'},
        ]
        self.assertEqual(
            [e["file"] for e in check.release_units(commands)], ["/a.cpp", "/b.c"]
        )


class Command(unittest.TestCase):
    def test_drops_output_dependencies_and_thinlto_and_asks_for_the_remarks(self):
        got = check.remark_command(
            "clang -O2 -flto=thin -MD -MT x.o -MF x.d -o x.o -c a.cpp"
        )
        self.assertEqual(
            got,
            [
                "clang",
                "-O2",
                "-c",
                "a.cpp",
                "-o",
                "/dev/null",
                "-w",
                "-Rpass-analysis=loop-vectorize",
            ],
        )


class Remarks(unittest.TestCase):
    def test_counts_the_two_float_refusals_once_a_site(self):
        root = Path("/repo")
        output = (
            "/repo/src/a.h:10:3: remark: loop not vectorized: loop not vectorized due to unsafe FP support. [x]\n"
            "/repo/src/a.h:10:3: remark: loop not vectorized: loop not vectorized due to unsafe FP support. [x]\n"
            "/repo/src/b.h:4:5: remark: loop not vectorized: could not determine number of loop iterations [x]\n"
            "/repo/src/c.h:7:2: remark: loop not vectorized: cannot prove it is safe to reorder floating-point "
            "operations; allow reordering by specifying ... [x]\n"
        )
        self.assertEqual(check.remarks(output, root), {"src/a.h:10:3", "src/c.h:7:2"})


@unittest.skipUnless(shutil.which("clang"), "needs clang")
class Clang(unittest.TestCase):
    FLAGS: ClassVar[list[str]] = [
        "--target=armv7a-none-eabihf",
        "-mcpu=cortex-a9",
        "-mfpu=neon",
        "-mfloat-abi=hard",
        "-O2",
    ]

    def remarks_for(self, source: str) -> set[str]:
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "loop.c"
            path.write_text(source)
            command = " ".join(["clang", *self.FLAGS, "-c", str(path)])
            run = subprocess.run(
                check.remark_command(command),
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(run.returncode, 0, run.stderr)
            return check.remarks(run.stderr, Path(d))

    def test_a_plain_float_loop_draws_the_remark(self):
        source = "void f(float* restrict o, const float* restrict a, int n) { for (int i = 0; i < n; ++i) o[i] = a[i] * 2.f; }\n"
        self.assertEqual(len(self.remarks_for(source)), 1)

    def test_a_float_sum_draws_the_remark(self):
        source = "float f(const float* a, int n) { float s = 0; for (int i = 0; i < n; ++i) s += a[i]; return s; }\n"
        self.assertEqual(len(self.remarks_for(source)), 1)

    def test_a_marked_float_loop_does_not(self):
        for mark in ("vectorize(enable)", "vectorize(disable) interleave(disable)"):
            source = (
                "void f(float* restrict o, const float* restrict a, int n) {\n"
                f"#pragma clang loop {mark}\n"
                "  for (int i = 0; i < n; ++i) o[i] = a[i] * 2.f; }\n"
            )
            self.assertEqual(self.remarks_for(source), set(), mark)


if __name__ == "__main__":
    unittest.main()
