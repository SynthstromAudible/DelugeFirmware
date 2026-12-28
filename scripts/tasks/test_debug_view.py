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

    def test_a_probe_the_view_cannot_select_is_refused(self):
        for bad in ("pi-top", "ip=rig", "usb", "IP=", "USB="):
            with self.subTest(bad), self.assertRaisesRegex(ValueError, "USB=<serial>"):
                debug_view.source_args(False, bad, "pi@rig")

    def test_a_probe_by_serial_or_address_is_taken(self):
        self.assertEqual(
            debug_view.source_args(False, "USB=93", None), ["--jlink", "USB=93"]
        )
        self.assertEqual(
            debug_view.source_args(False, "IP=rig", None), ["--jlink", "IP=rig"]
        )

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


class ExtraTests(unittest.TestCase):
    def test_the_views_page_options_pass(self):
        debug_view.check_extra(
            ["--no-open", "--http-port", "8080", "--host", "0.0.0.0"]
        )

    def test_an_option_that_changes_the_source_elf_or_captures_is_refused(self):
        for opt in (
            "--jlink",
            "--usb",
            "--gdb",
            "--rtt",
            "--open",
            "--elf",
            "--no-upload",
            "--capture-dir",
            "--port",
            "--midi",
        ):
            with self.subTest(opt), self.assertRaisesRegex(ValueError, opt):
                debug_view.check_extra([opt, "x"])

    def test_an_option_given_as_name_equals_value_is_refused_too(self):
        with self.assertRaisesRegex(ValueError, "--elf"):
            debug_view.check_extra(["--elf=x.elf"])


class BuildTests(unittest.TestCase):
    def test_attaching_decodes_with_the_image_built_before(self):
        self.assertFalse(debug_view.builds(None, True))

    def test_a_named_elf_builds_nothing(self):
        self.assertFalse(debug_view.builds("a.elf", False))

    def test_otherwise_the_image_is_built(self):
        self.assertTrue(debug_view.builds(None, False))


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
