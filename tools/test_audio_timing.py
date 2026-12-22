#!/usr/bin/env python3
"""Tests for audio_timing.py: run with `python3 -m unittest test_audio_timing`."""

import unittest

import audio_timing
from testdata.device_events_fixtures import sb, stat_event


def render(renders, frames, us, max_us=1000, min_queued=900, t=12.0):
    """One report of the render's stats: `renders` renders of `frames` frames in all, `us` µs in all."""
    return [
        stat_event("render us", renders, 100, max_us, us, t=t),
        stat_event("render frames", renders, 128, 128, frames, t=t),
        stat_event("render queued", renders, min_queued, 1200, renders * 1000, t=t),
    ]


def steady_extras(t):
    return [
        stat_event("render late frames", 2, 0, 40, 40, t=t),
        stat_event("render overruns", 1, 1, 1, 1, t=t),
        stat_event("wake late us", 690, 0, 60, 6900, t=t),
        stat_event("drive overruns", 1, 2, 2, 2, t=t),
    ]


def capture():
    return [
        *render(10, 1280, 900, min_queued=100),  # boot, before the song loads
        sb("STREAM-BENCH-LOADED", t=13.0, song="Cordae", ok=True),
        *render(
            5, 640, 1000
        ),  # between the load and the first phase: flushed by its start
        sb("STREAM-BENCH-PHASE-START", t=13.5, phase="idle"),
        *render(700, 88200, 200000, t=18.0),
        sb("STREAM-BENCH-PHASE", t=18.0, phase="idle", ms=5005, underrun_wait=0),
        *render(
            3, 384, 300, max_us=9000, t=18.2
        ),  # the report's own renders, before the next start
        sb("STREAM-BENCH-PHASE-START", t=18.5, phase="steady"),
        *render(690, 88320, 700000, max_us=2200, min_queued=880, t=33.0),
        *render(690, 88320, 800000, max_us=1900, min_queued=870, t=48.0),
        *steady_extras(48.0),
        sb("STREAM-BENCH-PHASE", t=48.0, phase="steady", ms=30000, underrun_wait=0),
    ]


class ParseTest(unittest.TestCase):
    def test_stats_belong_to_the_phase_they_are_reported_in(self):
        phases = audio_timing.parse(capture())
        self.assertEqual(list(phases), ["idle", "steady"])
        self.assertEqual(phases["idle"].renders, 700)
        self.assertEqual(phases["steady"].renders, 1380)

    def test_a_phase_keeps_sums_and_extremes(self):
        steady = audio_timing.parse(capture())["steady"]
        self.assertEqual(steady.frames, 176640)
        self.assertEqual(steady.us, 1500000)
        self.assertEqual(steady.max_us, 2200)
        self.assertEqual(steady.min_queued, 870)
        self.assertEqual(steady.max_late_frames, 40)
        self.assertEqual(steady.overruns, 1)
        self.assertEqual(steady.max_wake_late_us, 60)
        self.assertEqual(steady.drive_overruns, 2)

    def test_a_stat_with_no_samples_in_a_phase_reads_as_none_of_it(self):
        idle = audio_timing.parse(capture())["idle"]
        self.assertEqual(
            (
                idle.max_late_frames,
                idle.overruns,
                idle.max_wake_late_us,
                idle.drive_overruns,
            ),
            (0, 0, 0, 0),
        )

    def test_load_is_render_time_over_real_time(self):
        steady = audio_timing.parse(capture())["steady"]
        self.assertAlmostEqual(steady.load, 1.5 / (176640 / 44100), places=6)

    def test_another_channels_stat_is_not_the_renders(self):
        events = capture()
        events.insert(-1, stat_event("render us", 50, 1, 1, 50, channel="audio"))
        self.assertEqual(audio_timing.parse(events)["steady"].renders, 1380)


def usb(packets, frames, stops, ahead, out_frames, interrupt_us, t=48.0):
    """One report of the USB streams' stats."""
    return [
        stat_event("usb in packets", 690, 0, 30, packets, t=t),
        stat_event("usb in frames", 690, 0, 200, frames, t=t),
        stat_event("usb in stops", 690, 0, 1, stops, t=t),
        stat_event("usb in ahead", 2, ahead[0], ahead[1], ahead[0] + ahead[1], t=t),
        stat_event("usb out frames", 690, 0, 200, out_frames, t=t),
        stat_event("usb interrupt us", 690, 0, 500, interrupt_us, t=t),
    ]


def usb_capture():
    events = capture()
    end = events.pop()
    return [
        *events,
        *usb(16000, 88200, 1, (39, 62), 88150, 100_000),
        *usb(15900, 88100, 2, (30, 70), 88000, 60_000),
        end,
    ]


class UsbTest(unittest.TestCase):
    def test_a_phase_sums_the_streams_and_keeps_the_queues_range(self):
        steady = audio_timing.parse(usb_capture())["steady"]
        self.assertEqual(
            (steady.usb_in.packets, steady.usb_in.frames, steady.usb_in.stops),
            (31900, 176300, 3),
        )
        self.assertEqual(steady.usb_in.ahead, (30, 70))
        self.assertEqual(steady.usb_out.frames, 176150)
        self.assertEqual(steady.usb_lost_frames, 150)
        self.assertEqual(steady.usb_interrupt_us, 160_000)

    def test_a_phase_with_no_usb_stats_has_no_streams(self):
        idle = audio_timing.parse(usb_capture())["idle"]
        self.assertIsNone(idle.usb_in)
        self.assertIsNone(idle.usb_lost_frames)
        self.assertIsNone(idle.usb_interrupt_share)

    def test_the_interrupts_share_is_its_time_over_the_rendered_time(self):
        steady = audio_timing.parse(usb_capture())["steady"]
        self.assertAlmostEqual(
            steady.usb_interrupt_share, 0.16 / (176640 / 44100), places=6
        )

    def test_the_report_gives_the_usb_columns(self):
        row = audio_timing.row(
            "run", "steady", audio_timing.parse(usb_capture())["steady"]
        )
        self.assertTrue(
            row.endswith("| 176300 | 176150 | 150 | 4.0% | 3 | 30..70 |"), row
        )

    def test_the_report_dashes_the_usb_columns_of_a_phase_with_no_usb_stats(self):
        row = audio_timing.row("run", "idle", audio_timing.parse(usb_capture())["idle"])
        self.assertTrue(row.endswith("| - | - | - | - | - | - |"), row)

    def test_the_report_has_a_header_per_column(self):
        row = audio_timing.row(
            "run", "steady", audio_timing.parse(usb_capture())["steady"]
        )
        self.assertEqual(row.count("|") - 1, len(audio_timing.HEADERS))


class OverheadTest(unittest.TestCase):
    def test_two_sizes_give_the_fixed_and_per_frame_cost(self):
        small = audio_timing.Phase(renders=100, frames=6400, us=100 * (200 + 64 * 5))
        large = audio_timing.Phase(renders=100, frames=12800, us=100 * (200 + 128 * 5))
        fixed, per_frame = audio_timing.overhead(small, large)
        self.assertAlmostEqual(fixed, 200.0)
        self.assertAlmostEqual(per_frame, 5.0)


if __name__ == "__main__":
    unittest.main()
