"""Tests for ui_flows.compare: `python3 -m unittest ui_flows.tests.test_compare` (from tools/)."""

import contextlib
import io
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

    def test_cross_backend_ignores_extras(self):
        got = c.differences(
            snap(R0), snap(R0, extras=("pic refresh_time 8",)), cross_backend=True
        )
        self.assertEqual(got, [])

    def test_cross_backend_a_blink_is_on_and_off(self):
        blink = snap(R0, leds=(("Clip", "blink 500"),))
        window = s.Snapshot(
            (s.Panel((R0,), (), (("Clip", "on"),), ()), s.Panel((R0,), (), (), ()))
        )
        self.assertEqual(c.differences(blink, window, cross_backend=True), [])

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
            self.assertEqual(c.compare_runs(a, b, out), 2)
        self.assertIn("leg1/boot", (out / "diff.txt").read_text())
        self.assertIn("leg2/only: missing on b", (out / "diff.txt").read_text())
        self.assertEqual(
            printed.getvalue().splitlines()[-1], "UI-FLOWS legs=2 snapshots=3 differ=2"
        )


if __name__ == "__main__":
    unittest.main()
