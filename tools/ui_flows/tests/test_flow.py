"""Tests for ui_flows.flow: `python3 -m unittest ui_flows.tests.test_flow` (from tools/)."""

import tempfile
import unittest
from pathlib import Path

from ui_flows import flow


class ParseAndCheck(unittest.TestCase):
    def write(self, text: str) -> Path:
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        p = Path(d.name) / "x01-sample.txt"
        p.write_text(text)
        return p

    def test_parses_time_command_and_args(self):
        p = self.write(
            "# card: content/bare\n100 snapshot boot\n200 button Back down  # press\n"
        )
        self.assertEqual(
            flow.parse_script(p),
            [(100, "snapshot", ["boot"]), (200, "button", ["Back", "down"])],
        )

    def test_refuses_a_snapshot_named_twice(self):
        p = self.write("100 snapshot a\n200 snapshot a\n")
        with self.assertRaises(ValueError):
            flow.check_steps(p, flow.parse_script(p))

    def test_refuses_an_unknown_command(self):
        p = self.write("100 wiggle Back\n")
        with self.assertRaises(ValueError):
            flow.check_steps(p, flow.parse_script(p))

    def test_midi_bytes_for_a_note_on_channel_one(self):
        self.assertEqual(
            flow.midi_bytes("note", ["1", "60", "100"]), bytes([0x90, 60, 100])
        )

    def test_midi_bytes_for_a_centred_bend(self):
        self.assertEqual(flow.midi_bytes("bend", ["2", "8192"]), bytes([0xE1, 0, 64]))

    def test_button_table_names_the_clip_button(self):
        self.assertIn("Clip", flow.button_table())


if __name__ == "__main__":
    unittest.main()
