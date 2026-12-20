# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for check_raw_neon.py: what it counts as raw NEON, what it exempts, and that its counts only shrink.

Gate raw-neon-selftest:
    the raw-NEON ratchet counts arm_neon.h and arm_neon_shim.h includes, NEON intrinsic calls, NEON vector types (not
    the 32-bit ACLE SIMD32 types), inline asm with a NEON register operand, GCC NEON builtin calls and GNU/Clang vector
    types, outside comments; exempts vector/fixed_point.cppm and the host's arm_neon.h shim; fails on raw NEON in an
    unlisted file, a grown count, or an entry with headroom left; and refuses to rewrite a count upward
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from check_raw_neon import EXEMPT, check, count, load_allowlist, scan, write_allowlist


class CountTest(unittest.TestCase):
    def test_counts_an_include_of_arm_neon(self):
        self.assertEqual(count("#include <arm_neon.h>\n"), 1)
        self.assertEqual(count('#include "arm_neon_shim.h"\n'), 1)

    def test_counts_an_intrinsic_call(self):
        self.assertEqual(count("x = vaddq_s32(a, b);\n"), 1)
        self.assertEqual(count("y = vld3_u8(p); z = vshll_n_u16(h, 16);\n"), 2)
        self.assertEqual(count("w = vcombine_f32 (a, b);\n"), 1)
        self.assertEqual(
            count(
                "vget_low_u16(h); vreinterpretq_u32_s32(x); vmlal_lane_s16(a, b, c, 1);\n"
            ),
            3,
        )

    def test_counts_a_vector_type(self):
        self.assertEqual(count("int32x4_t a;\n"), 1)
        self.assertEqual(count("const uint8x16x3_t v = q;\n"), 1)
        self.assertEqual(count("float32x2_t h; poly8x8_t p;\n"), 2)

    def test_counts_a_w_constraint_asm(self):
        self.assertEqual(count('asm("" : "+w"(v));\n'), 1)
        self.assertEqual(
            count('__asm__ volatile("vadd.i32 %q0, %q1" : "=w"(o) : "w"(a));\n'), 1
        )
        self.assertEqual(count('asm("" : "+r"(v));\n'), 0)
        self.assertEqual(count('asm volatile("" ::: "memory");\n'), 0)

    def test_counts_a_neon_builtin_call(self):
        self.assertEqual(count("x = __builtin_neon_vaddv4si(a, b);\n"), 1)

    def test_counts_a_gnu_vector_type(self):
        self.assertEqual(
            count("typedef int v4si __attribute__((vector_size(16)));\n"), 1
        )
        self.assertEqual(
            count("typedef float f4 __attribute__ ((__vector_size__ (16)));\n"), 1
        )
        self.assertEqual(
            count("typedef int n4 __attribute__((neon_vector_type(4)));\n"), 1
        )

    def test_ignores_acle_simd32_types(self):
        self.assertEqual(
            count(
                "static_cast<int16x2_t>(a); uint8x4_t b; int8x4_t c; uint16x2_t d;\n"
            ),
            0,
        )

    def test_ignores_comments(self):
        self.assertEqual(
            count("// vaddq_s32(a, b) and int32x4_t\n/* #include <arm_neon.h> */\n"), 0
        )

    def test_ignores_a_name_that_only_contains_an_intrinsic(self):
        self.assertEqual(
            count("my_vaddq_s32(a); obj.vaddq_s32(b); int32x4_type t;\n"), 0
        )


class ScanTest(unittest.TestCase):
    def test_exempts_the_listed_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for rel in EXEMPT:
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("int32x4_t a = vaddq_s32(b, c);\n")
            other = root / "src/dsp/k.h"
            other.parent.mkdir(parents=True, exist_ok=True)
            other.write_text("int32x4_t a = vaddq_s32(b, c);\n// no more\n")
            self.assertEqual(scan(root), {"src/dsp/k.h": 2})


class CheckTest(unittest.TestCase):
    def test_fails_a_new_file(self):
        errors, _ = check({"src/new.cpp": 1}, {})
        self.assertEqual(len(errors), 1)
        self.assertIn("not on the allowlist", errors[0])

    def test_fails_growth(self):
        errors, _ = check({"src/k.cpp": 3}, {"src/k.cpp": 2})
        self.assertEqual(len(errors), 1)
        self.assertIn("allowlist pins 2", errors[0])

    def test_fails_headroom(self):
        errors, stale = check({"src/k.cpp": 1}, {"src/k.cpp": 2})
        self.assertEqual(len(errors), 1)
        self.assertEqual(stale, ["src/k.cpp"])
        errors, stale = check({}, {"src/gone.cpp": 2})
        self.assertEqual(stale, ["src/gone.cpp"])

    def test_passes_the_pinned_counts(self):
        self.assertEqual(check({"src/k.cpp": 2}, {"src/k.cpp": 2}), ([], []))


class WriteTest(unittest.TestCase):
    def test_refuses_to_raise_a_count(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "list.txt"
            with self.assertRaises(ValueError):
                write_allowlist(
                    path, {"src/k.cpp": 3}, {"src/k.cpp": 2}, allow_growth=False
                )
            with self.assertRaises(ValueError):
                write_allowlist(path, {"src/new.cpp": 1}, {}, allow_growth=False)

    def test_writes_what_load_reads_back(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "list.txt"
            write_allowlist(
                path,
                {"src/k.cpp": 1, "src/a.h": 4},
                {"src/k.cpp": 2, "src/a.h": 4},
                allow_growth=False,
            )
            self.assertEqual(load_allowlist(path), {"src/k.cpp": 1, "src/a.h": 4})
            write_allowlist(path, {}, {"src/k.cpp": 1}, allow_growth=False)
            self.assertEqual(load_allowlist(path), {})


if __name__ == "__main__":
    unittest.main()
