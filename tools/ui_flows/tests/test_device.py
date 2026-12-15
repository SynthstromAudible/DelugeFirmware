"""Tests for the device backend: `python3 -m unittest ui_flows.tests.test_device` (from tools/)."""

import contextlib
import io
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from ui_flows.backends import device


class SettingsImage(unittest.TestCase):
    def test_the_sector_lands_at_the_settings_offset_in_an_erased_array(self):
        sector = bytes(range(256)) * 16
        image = device.settings_flash_image(sector, 0x3D0000)
        self.assertEqual(len(image), 0x3D0000 + len(sector))
        self.assertEqual(image[:0x3D0000], b"\xff" * 0x3D0000)
        self.assertEqual(image[0x3D0000:], sector)

    def test_the_offset_is_the_images_exported_symbol(self):
        found = {"deluge_settings_flash_offset": 0x3D0000, "main": 0x20000000}
        self.assertEqual(
            device.settings_offset(Path("x.elf"), symbols=lambda elf: found),
            0x3D0000,
        )

    def test_an_image_without_the_symbol_is_refused(self):
        with self.assertRaisesRegex(ValueError, "deluge_settings_flash_offset"):
            device.settings_offset(Path("x.elf"), symbols=lambda elf: {})

    def test_an_all_zero_read_is_refused(self):
        # The flash window reads zeros while the SPI controller is in manual mode.
        with self.assertRaisesRegex(ValueError, "zero"):
            device.settings_flash_image(bytes(device.SETTINGS_BYTES), 0x3D0000)

    def test_a_short_read_is_refused(self):
        with self.assertRaisesRegex(ValueError, "bytes"):
            device.settings_flash_image(b"\xff" * 100, 0x3D0000)


class Retry(unittest.TestCase):
    def test_a_link_failure_is_retried_once(self):
        calls = []

        def run():
            calls.append(1)
            if len(calls) == 1:
                raise ConnectionError("probe server did not restart")
            return "ok"

        self.assertEqual(device.retried(run, tries=2), "ok")
        self.assertEqual(len(calls), 2)

    def test_a_second_failure_and_other_errors_propagate(self):
        def dead():
            raise TimeoutError("device clock stuck")

        with self.assertRaises(TimeoutError):
            device.retried(dead, tries=2)

        def refused():
            raise RuntimeError("the device refused 'P 3'")

        calls = []
        with self.assertRaises(RuntimeError):
            device.retried(lambda: calls.append(1) or refused(), tries=2)
        self.assertEqual(len(calls), 1)


class LinkFailures(unittest.TestCase):
    def test_a_target_that_never_came_up_is_a_link_failure(self):
        import deluge_jlink

        self.assertTrue(issubclass(deluge_jlink.TargetError, ConnectionError))

    def test_the_rig_is_parked_and_stopped_whatever_happens(self):
        calls = []

        def boom():
            raise ValueError("bad midi hex")

        with self.assertRaises(ValueError):
            device.parked_after(
                "host",
                boom,
                park=lambda h: calls.append(("park", h)),
                stop=lambda h: calls.append(("stop", h)),
            )
        self.assertEqual(calls, [("park", "host"), ("stop", "host")])


class HeaderCard(unittest.TestCase):
    def _script(self, d, name, *cards):
        path = Path(d) / name
        path.write_text(
            "".join(f"# card: {c}\n" for c in cards) + "100 snapshot boot\n"
        )
        return path

    def test_scripts_sharing_a_first_card_run_on_it(self):
        with (
            tempfile.TemporaryDirectory() as d,
            mock.patch.dict(os.environ, {"DELUGE_CONTENT_CARDS": "/cards"}),
        ):
            scripts = [
                self._script(d, "d01-a.txt", "content/card.img"),
                self._script(d, "d02-b.txt", "content/card.img"),
            ]
            self.assertEqual(device.header_card(scripts), Path("/cards/card.img"))

    def test_scripts_on_different_cards_or_none_are_refused(self):
        with tempfile.TemporaryDirectory() as d:
            a = self._script(d, "d01-a.txt", "content/card.img")
            for other in (
                self._script(d, "d02-b.txt", "content/bare.img"),
                self._script(d, "d03-c.txt"),
            ):
                with (
                    self.subTest(other.name),
                    self.assertRaisesRegex(ValueError, "one card"),
                ):
                    device.header_card([a, other])


class Run(unittest.TestCase):
    """run(): every flow on the rig with no DIN output, its snapshots in the run's directory, the rig parked after."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.d = Path(tmp.name)
        self.script = self.d / "d01-a.txt"
        self.script.write_text("# card: tests/fixtures/card\n100 snapshot boot\n")
        self.out = self.d / "out"
        self.parked = []
        self.hold = mock.Mock(return_value=contextlib.nullcontext())
        for target, name, value in (
            (device.rig, "park", lambda host, how: self.parked.append(host)),
            (device.rig, "stop", lambda host: None),
            (device.rig_lock, "hold", self.hold),
        ):
            patcher = mock.patch.object(target, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def run_quietly(self, **kw):
        with contextlib.redirect_stdout(io.StringIO()) as printed:
            return device.run(
                self.d / "x.elf", [self.script], self.out, host="probe", **kw
            ), printed.getvalue()

    def test_a_flow_runs_without_din_midi_and_writes_its_snapshots(self):
        boot = device.snapshot.Snapshot(
            (device.snapshot.Panel((((0,) * 128,) * 48,), (), (), ()),)
        )
        with mock.patch.object(
            device.emu, "run_flow", return_value={"boot": boot}
        ) as run_flow:
            failed, printed = self.run_quietly()
        self.assertEqual(failed, 0, printed)
        self.assertIs(run_flow.call_args.kwargs.get("din_out"), False)
        self.assertEqual(device.snapshot.read(self.out / "d01-a@card", "boot"), boot)
        self.assertEqual(self.parked, ["probe"])
        self.assertEqual(self.hold.call_args.args[0], "probe")
        results = device.json.loads((self.out / "results.json").read_text())
        self.assertEqual(results["backend"], "device")

    def test_the_rig_is_parked_when_a_run_is_interrupted(self):
        with (
            mock.patch.object(device.emu, "run_flow", side_effect=KeyboardInterrupt),
            self.assertRaises(KeyboardInterrupt),
        ):
            self.run_quietly()
        self.assertEqual(self.parked, ["probe"])

    def test_an_earlier_runs_legs_and_flash_go(self):
        (self.out / "d09-old@card").mkdir(parents=True)
        (self.out / ".work").mkdir()
        (self.out / ".work" / "flash.bin").write_bytes(b"old")
        with mock.patch.object(device.emu, "run_flow", return_value={}):
            self.run_quietly()
        self.assertFalse((self.out / "d09-old@card").exists())
        self.assertFalse((self.out / ".work" / "flash.bin").exists())

    def test_unreadable_settings_fail_every_leg_in_the_results(self):
        with (
            mock.patch.object(device, "settings_offset", return_value=0x10),
            mock.patch.object(
                device, "read_device_settings", side_effect=RuntimeError("all zero")
            ),
        ):
            failed, _ = self.run_quietly(settings=True)
        self.assertEqual(failed, 1)
        results = device.json.loads((self.out / "results.json").read_text())
        self.assertEqual(list(results["legs"]), ["d01-a@rig"])

    def test_the_rigs_settings_are_kept_for_the_emulator(self):
        sector = bytes(range(256)) * 16
        with (
            mock.patch.object(device, "settings_offset", return_value=0x10),
            mock.patch.object(device, "read_device_settings", return_value=sector),
            mock.patch.object(device.emu, "run_flow", return_value={}),
        ):
            failed, _ = self.run_quietly(settings=True)
        self.assertEqual(failed, 0)
        self.assertEqual(
            (self.out / ".work" / "flash.bin").read_bytes(), b"\xff" * 0x10 + sector
        )

    def test_a_flow_the_device_fails_is_a_failed_leg(self):
        with mock.patch.object(
            device.emu, "run_flow", side_effect=RuntimeError("the device refused 'P 3'")
        ):
            failed, printed = self.run_quietly()
        self.assertEqual(failed, 1)
        self.assertIn("d01-a@card error: RuntimeError", printed)


if __name__ == "__main__":
    unittest.main()
