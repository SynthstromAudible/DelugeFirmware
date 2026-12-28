# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for device_image_gate.py: `python3 -m unittest test_device_image_gate` (from scripts/tasks/).

The gate builds the shipping image and reports its SRAM heap against the floor the link holds it to.
"""

import tempfile
import unittest
from pathlib import Path

import device_image_gate

NM = """\
202d3480 T __sram_heap_base
202eb000 A __sram_heap_end
20020000 T _start
"""


class FloorTests(unittest.TestCase):
    def test_the_floor_is_the_linker_scripts(self):
        script = "    __sram_heap_floor = DEFINED(__sram_heap_floor_test) ? __sram_heap_floor_test : 100 * 1024;\n"
        self.assertEqual(device_image_gate.floor_bytes(script), 102_400)

    def test_a_script_without_the_floor_is_an_error(self):
        with self.assertRaises(LookupError):
            device_image_gate.floor_bytes("SECTIONS {}")

    def test_the_tree_has_one(self):
        self.assertEqual(device_image_gate.FLOOR, 102_400)


class HeapTests(unittest.TestCase):
    def test_the_heap_runs_from_its_base_to_its_end(self):
        self.assertEqual(device_image_gate.heap(NM), 0x202EB000 - 0x202D3480)

    def test_an_image_without_the_heap_symbols_is_an_error(self):
        with self.assertRaisesRegex(LookupError, "__sram_heap_end"):
            device_image_gate.heap("202d3480 T __sram_heap_base\n")

    def test_the_report_gives_the_margin_over_the_floor(self):
        self.assertEqual(
            device_image_gate.report(106_720),
            "device image: SRAM heap 106720 B (floor 102400 B, margin 4320 B)",
        )
        self.assertIn("margin -1216 B", device_image_gate.report(101_184))


class VerdictTests(unittest.TestCase):
    def test_a_build_that_failed_fails(self):
        self.assertEqual(device_image_gate.verdict(2, None), 2)

    def test_a_heap_under_the_floor_fails_though_the_link_passed(self):
        self.assertEqual(device_image_gate.verdict(0, 102_399), 1)

    def test_a_heap_at_the_floor_passes(self):
        self.assertEqual(device_image_gate.verdict(0, 102_400), 0)

    def test_a_build_that_passed_without_a_heap_fails(self):
        self.assertEqual(device_image_gate.verdict(0, None), 1)


class MeasurementTreeTests(unittest.TestCase):
    def tree(self, *entries: str) -> Path:
        build = Path(tempfile.mkdtemp())
        (build / "CMakeCache.txt").write_text("".join(f"{e}\n" for e in entries))
        return build

    def test_a_shipping_tree_is_not_one(self):
        self.assertIsNone(
            device_image_gate.measurement_tree(self.tree("DELUGE_LOG_FLOOR:STRING="))
        )

    def test_a_bench_tree_is_one(self):
        self.assertIn(
            "DELUGE_DSP_BENCH",
            device_image_gate.measurement_tree(self.tree("DELUGE_DSP_BENCH:BOOL=ON")),
        )

    def test_a_trace_floor_tree_is_one(self):
        self.assertIn(
            "trace",
            device_image_gate.measurement_tree(
                self.tree("DELUGE_LOG_FLOOR:STRING=trace")
            ),
        )


class EnvTests(unittest.TestCase):
    ROOT = Path("/repo")

    def test_the_harness_target_dir_is_dropped(self):
        env = {"CARGO_TARGET_DIR": "/repo/build/cargo-harness", "PATH": "/bin"}
        self.assertEqual(device_image_gate.build_env(env, self.ROOT), {"PATH": "/bin"})

    def test_a_target_dir_of_ones_own_is_kept(self):
        env = {"CARGO_TARGET_DIR": "/home/someone/cargo-target"}
        self.assertEqual(device_image_gate.build_env(env, self.ROOT), env)


if __name__ == "__main__":
    unittest.main()
