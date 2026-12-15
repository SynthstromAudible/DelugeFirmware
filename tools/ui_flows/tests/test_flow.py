"""Tests for ui_flows.flow: `python3 -m unittest ui_flows.tests.test_flow` (from tools/).

Gate ui-flows-tool:
    a flow is read and checked as every backend reads it, its `# card:` header lines resolve to a repository
    directory, a repository card manifest or a content card under DELUGE_CONTENT_CARDS; the host backend turns it into
    the host app's UI script and keys its card cache by the image's mtime; the emulator backend drives whatever session
    it is given (delugemu or the rig) through the same steps and timings and leaves no card image behind; the device
    backend builds delugemu's starting flash from the rig's settings sector, refusing a short or all-zero read; every
    backend's window is one snapshot form, and two runs compare snapshot by snapshot, same or differs
"""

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


class MidiSteps(unittest.TestCase):
    def test_each_step_is_its_channel_message(self):
        cases = {
            ("note", "1 60 100"): "90 3c 64",
            ("noteoff", "16 60"): "8f 3c 00",
            ("cc", "3 74 127"): "b2 4a 7f",
            ("pc", "10 5"): "c9 05",
            ("bend", "1 8192"): "e0 00 40",
            ("bend", "1 16383"): "e0 7f 7f",
            ("midi", "f8"): "f8",
        }
        for (cmd, args), want in cases.items():
            self.assertEqual(flow.midi_bytes(cmd, args.split()).hex(" "), want, cmd)

    def test_a_data_byte_outside_0_to_127_is_an_error(self):
        for cmd, args in (
            ("note", "1 128 100"),
            ("cc", "1 7 200"),
            ("pc", "1 -1"),
            ("bend", "1 16384"),
        ):
            with self.assertRaises(ValueError, msg=cmd):
                flow.midi_bytes(cmd, args.split())

    def test_a_channel_outside_1_to_16_is_an_error(self):
        for channel in ("0", "17"):
            with self.assertRaises(ValueError):
                flow.midi_bytes("note", [channel, "60", "100"])


if __name__ == "__main__":
    unittest.main()
