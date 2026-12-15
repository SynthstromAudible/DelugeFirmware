"""Tests for ui_flows.compare: `python3 -m unittest ui_flows.tests.test_compare` (from tools/)."""

import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path

from ui_flows import compare as c
from ui_flows import snapshot as s

R0 = tuple(tuple(0 for _ in range(128)) for _ in range(48))
R1 = tuple(tuple(1 if x == 3 else 0 for x in range(128)) for _ in range(48))


def snap(*oleds, leds=(("Clip", "on"),), extras=(), midi=b""):
    return s.Snapshot(tuple(s.Panel((o,), (), leds, (), extras) for o in oleds), midi)


class Differences(unittest.TestCase):
    def test_the_same_window_in_another_order_is_same(self):
        self.assertEqual(c.differences(snap(R0, R1), snap(R1, R0)), [])

    def test_a_panel_only_one_side_showed_differs(self):
        self.assertTrue(c.differences(snap(R0), snap(R0, R1)))

    def test_midi_differs(self):
        self.assertTrue(c.differences(snap(R0, midi=b"\x90<d"), snap(R0)))

    def test_cross_backend_a_single_panel_inside_the_window_is_same(self):
        self.assertEqual(c.differences(snap(R1), snap(R0, R1), cross_backend=True), [])

    def test_cross_backend_a_panel_outside_the_window_differs(self):
        self.assertTrue(c.differences(snap(R1), snap(R0), cross_backend=True))

    def test_extras_are_compared_unless_left_out(self):
        pic = snap(R0, extras=("pic refresh_time 8",))
        self.assertTrue(c.differences(snap(R0), pic, cross_backend=True))
        self.assertEqual(
            c.differences(snap(R0), pic, cross_backend=True, extras=False), []
        )

    def test_cross_backend_a_blink_is_a_window_that_showed_it_lit(self):
        blink = snap(R0, leds=(("Clip", "blink 500"),))
        lit_then_dark = s.Snapshot(
            (s.Panel((R0,), (), (("Clip", "on"),), ()), s.Panel((R0,), (), (), ()))
        )
        dark = snap(R0, leds=())
        self.assertEqual(c.differences(blink, lit_then_dark, cross_backend=True), [])
        self.assertEqual(c.differences(lit_then_dark, blink, cross_backend=True), [])
        self.assertEqual(c.differences(blink, snap(R0), cross_backend=True), [])
        self.assertTrue(c.differences(blink, dark, cross_backend=True))
        self.assertTrue(c.differences(dark, blink, cross_backend=True))

    def test_an_led_difference_is_named(self):
        got = c.differences(snap(R0), snap(R0, leds=(("Clip", "blink 500"),)))
        self.assertTrue(any("Clip" in d for d in got))


class Runs(unittest.TestCase):
    def test_counts_differing_snapshots_and_writes_reports(self):
        a, b, out = (Path(tempfile.mkdtemp()) for _ in range(3))
        s.write(a / "leg1", "boot", snap(R0))
        s.write(b / "leg1", "boot", snap(R1))
        s.write(a / "leg1", "end", snap(R0))
        s.write(b / "leg1", "end", snap(R0))
        s.write(a / "leg2", "only", snap(R0))
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            self.assertEqual(c.compare_runs(a, b, out), (2, 0))
        self.assertIn("leg1/boot", (out / "diff.txt").read_text())
        self.assertIn("leg2/only: missing on b", (out / "diff.txt").read_text())
        self.assertEqual(
            printed.getvalue().splitlines()[-1],
            "UI-FLOWS legs=2 snapshots=3 differ=2 failed=0",
        )

    @staticmethod
    def results(run: Path, backend: str, **legs: str) -> None:
        run.mkdir(parents=True, exist_ok=True)
        (run / "results.json").write_text(
            json.dumps(
                {
                    "backend": backend,
                    "legs": {k: {"status": v} for k, v in legs.items()},
                }
            )
        )

    def test_a_leg_that_failed_on_either_side_is_reported(self):
        a, b, out = (Path(tempfile.mkdtemp()) for _ in range(3))
        s.write(a / "leg1", "boot", snap(R0))
        s.write(b / "leg1", "boot", snap(R0))
        self.results(a, "emu", leg1="ok")
        self.results(b, "emu", leg1="error: RuntimeError: no boot")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(c.compare_runs(a, b, out), (0, 1))
        self.assertIn("leg1: failed on b", (out / "diff.txt").read_text())

    def test_the_runs_backends_set_the_rules(self):
        a, b, out = (Path(tempfile.mkdtemp()) for _ in range(3))
        s.write(a / "leg1", "boot", snap(R0, extras=("pic refresh_time 8",)))
        s.write(b / "leg1", "boot", snap(R0, R1))
        quiet = contextlib.redirect_stdout(io.StringIO())
        # One backend: the windows must be equal.
        with quiet:
            self.assertEqual(c.compare_runs(a, b, out), (1, 0))
        # The host app against the emulator: a panel within the window, the host app's missing extras left out.
        self.results(a, "host")
        self.results(b, "emu")
        s.write(a / "leg1", "boot", snap(R0))
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(c.compare_runs(a, b, out), (0, 0))
        # The device against the emulator: extras compared.
        self.results(a, "device")
        s.write(a / "leg1", "boot", snap(R0, extras=("pic refresh_time 8",)))
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(c.compare_runs(a, b, out), (1, 0))


if __name__ == "__main__":
    unittest.main()
