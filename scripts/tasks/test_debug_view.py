"""Tests for debug_view.py: `python3 -m unittest test_debug_view` (from scripts/tasks/).

`dbt debug-view` runs deluge-sdk's view on the image it built: J-Link to the rig unless told otherwise, holding the
rig's lock while it runs there.
"""

import unittest
from pathlib import Path

import debug_view


class SourceTests(unittest.TestCase):
    def test_the_rig_is_the_default(self):
        self.assertEqual(
            debug_view.source_args(False, None, "pi@rig"), ["--jlink", "IP=rig"]
        )

    def test_a_named_probe_wins(self):
        self.assertEqual(
            debug_view.source_args(False, "USB", "pi@rig"), ["--jlink", "USB"]
        )

    def test_usb_needs_no_probe(self):
        self.assertEqual(debug_view.source_args(True, None, None), ["--usb"])

    def test_no_probe_and_no_rig_is_refused(self):
        with self.assertRaisesRegex(ValueError, "DELUGE_PROBE_HOST"):
            debug_view.source_args(False, None, None)


class ArgsTests(unittest.TestCase):
    def test_the_view_gets_the_source_captures_extras_and_the_elf_last(self):
        args = debug_view.view_args(
            ["--jlink", "IP=rig"],
            Path("b/deluge.elf"),
            False,
            Path("b/caps"),
            ["--no-open"],
        )
        self.assertEqual(
            args,
            [
                "view",
                "--jlink",
                "IP=rig",
                "--capture-dir",
                "b/caps",
                "--no-open",
                "b/deluge.elf",
            ],
        )

    def test_attaching_uploads_nothing(self):
        args = debug_view.view_args(["--usb"], Path("e.elf"), True, Path("c"), [])
        self.assertIn("--no-upload", args)
        self.assertEqual(args[-1], "e.elf")


class ExitTests(unittest.TestCase):
    def test_a_view_ended_by_a_signal_exits_as_a_shell_says(self):
        self.assertEqual(debug_view.exit_code(-2), 130)

    def test_the_views_own_exit_code_passes_through(self):
        self.assertEqual(debug_view.exit_code(0), 0)
        self.assertEqual(debug_view.exit_code(3), 3)


class RigTests(unittest.TestCase):
    def test_a_run_on_the_rig_holds_its_lock(self):
        self.assertEqual(debug_view.rig_host(["--jlink", "IP=rig"]), "pi@rig")

    def test_a_local_probe_or_usb_holds_nothing(self):
        self.assertIsNone(debug_view.rig_host(["--jlink", "USB"]))
        self.assertIsNone(debug_view.rig_host(["--usb"]))


if __name__ == "__main__":
    unittest.main()
