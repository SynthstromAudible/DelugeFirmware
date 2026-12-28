"""Tests for device_image_gate.py: `python3 -m unittest test_device_image_gate` (from scripts/tasks/).

The gate builds the shipping image and reports its SRAM heap against the floor the link holds it to.
"""

import unittest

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


if __name__ == "__main__":
    unittest.main()
