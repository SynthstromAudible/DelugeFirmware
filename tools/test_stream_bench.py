#!/usr/bin/env python3
"""Tests for stream_bench.py's parsing and tables, over the device's events: `python3 -m unittest test_stream_bench`.

Gate stream-bench-parser:
    the streaming benchmark host script's parsing of device captures: every phase's histograms, filesystem waits and
    slowest jobs are read; a run without STREAM-BENCH-DONE, or missing a phase, is rejected and writes no tables; a
    reported failure exits 4; percentiles are bucket upper edges bounded by the max
"""

import json
import tempfile
import unittest
from pathlib import Path

import deluge_events
import stream_bench
from testdata.device_events_fixtures import hist, rust_event, sb, text_event


def phase_events(phase: str) -> list[dict]:
    return [
        sb(
            "STREAM-BENCH-PHASE",
            phase=phase,
            ms=30000,
            underrun_wait=1,
            underrun_unassign=0,
            depth_mean_x100=120,
            depth_max=3,
        ),
        *hist(phase, "queue_wait", "frames", 4, 700, 1100, [0] * 10 + [2, 2]),
        *hist(phase, "fill", "frames", 4, 255, 500, [0] * 9 + [4]),
        *hist(phase, "wake", "us", 2, 40, 60, [0] * 6 + [2]),
        *hist(phase, "fs_wait", "us", 0, 0, 0, []),
        *hist(phase, "read_data", "us", 4, 2000, 2500, [0] * 11 + [4]),
        sb(
            "STREAM-BENCH-CARD",
            phase=phase,
            meta_sectors=6,
            data_calls=4,
            data_sectors=256,
        ),
        sb(
            "STREAM-BENCH-SCANS",
            phase=phase,
            resident_calls=10,
            resident_slots=12,
            ptr_calls=5,
            ptr_slots=5,
            free_calls=2,
            free_slots=11800,
            evict_calls=1,
            evict_slots=5900,
        ),
        sb(
            "STREAM-BENCH-FS",
            phase=phase,
            long_waits_interaction=3,
            long_waits_storage=0,
            long_waits_audio=0,
            max_us_interaction=40000,
            max_us_storage=0,
            max_us_audio=0,
        ),
        sb("STREAM-BENCH-JOB", phase=phase, name="song load", max_us=250000, runs=12),
    ]


def full_run() -> list[dict]:
    events = [
        rust_event("boot noise"),
        sb(
            "STREAM-BENCH-BEGIN",
            first="SONGS/A.XML",
            second="SONGS/Icoustic/Grunnmur 58.XML",
        ),
        sb("STREAM-BENCH-LOADED", song="A", ok=True),
    ]
    for phase in stream_bench.PHASES:
        events += phase_events(phase)
    events.append(sb("STREAM-BENCH-LOADED", song="B", ok=True))
    events.append(sb("STREAM-BENCH-DONE", failures=0))
    return events


class ParseTests(unittest.TestCase):
    def test_full_run_parses_every_phase(self) -> None:
        run = stream_bench.parse_capture(full_run())
        self.assertEqual(run["done"], 0)
        self.assertEqual(
            run["songs"], ["SONGS/A.XML", "SONGS/Icoustic/Grunnmur 58.XML"]
        )
        self.assertEqual([l["song"] for l in run["loaded"]], ["A", "B"])
        steady = run["phases"]["steady"]
        self.assertEqual(steady["underrun_wait"], 1)
        self.assertEqual(steady["depth_mean"], 1.2)
        self.assertEqual(steady["hist"]["queue_wait"]["buckets"][10:], [2, 2])
        self.assertEqual(steady["hist"]["fs_wait"]["buckets"], [])
        self.assertEqual(
            steady["fs"]["interaction"], {"long_waits": 3, "max_us": 40000}
        )
        self.assertEqual(
            steady["jobs"], [{"name": "song load", "max_us": 250000, "runs": 12}]
        )
        self.assertEqual(steady["scans"]["free"], {"calls": 2, "slots": 11800})
        self.assertEqual(
            steady["card"], {"meta_sectors": 6, "data_calls": 4, "data_sectors": 256}
        )
        self.assertEqual(stream_bench.problems(run), [])

    def test_a_run_without_done_is_incomplete(self) -> None:
        run = stream_bench.parse_capture(full_run()[:-1])
        self.assertIn("no STREAM-BENCH-DONE event", stream_bench.problems(run))

    def test_a_missing_phase_is_incomplete(self) -> None:
        events = [e for e in full_run() if e.get("fields", {}).get("phase") != "idle"]
        self.assertIn(
            "no idle phase", stream_bench.problems(stream_bench.parse_capture(events))
        )

    def test_a_run_that_lost_events_is_incomplete(self) -> None:
        events = full_run()
        events.insert(3, {"t": 2.0, "kind": "drop", "count": 4})
        self.assertIn(
            "the device dropped 4 event(s) at 2.0 s",
            stream_bench.problems(stream_bench.parse_capture(events)),
        )

    def test_a_failed_stage_needs_no_phases(self) -> None:
        events = [
            sb("STREAM-BENCH-FAIL the first song's load never finished", level="error"),
            sb("STREAM-BENCH-DONE", failures=1),
        ]
        events[0]["event"] = "STREAM-BENCH-FAIL"
        run = stream_bench.parse_capture(events)
        self.assertEqual(stream_bench.problems(run), [])
        self.assertEqual(run["failures"], ["the first song's load never finished"])


class GenericLineTests(unittest.TestCase):
    def test_tagged_load_and_log_events_are_kept(self) -> None:
        events = full_run()
        extra = [
            sb(
                "STREAM-BENCH-LOADER",
                phase="steady",
                requests=3,
                request_ms=40,
                path="a/b",
            ),
            sb(
                "STREAM-BENCH-LOADPHASE",
                phase="stage",
                steps=3,
                step_ms=500,
                span_ms=700,
            ),
            sb(
                "STREAM-BENCH-LOADPHASE",
                phase="begin",
                steps=1,
                step_ms=650,
                span_ms=650,
            ),
            sb("STREAM-BENCH-LOADED", song="B", ok=True),
            sb(
                "STREAM-BENCH-LOADPHASE",
                phase="stage",
                steps=2,
                step_ms=100,
                span_ms=120,
            ),
            sb("STREAM-BENCH-ARMED", ms=4046),
            rust_event(
                "SD-PHASE cmd_us=19 data_us=4390 drain_us=2", target="deluge_bsp::sd"
            ),
            rust_event(
                "SD-PHASE cmd_us=21 data_us=4410 drain_us=3", target="deluge_bsp::sd"
            ),
            text_event("LOADER-OPEN ms=70 card_reads=39 hit=true path=SONGS/x y/z.wav"),
            sb("LOAD-STAGE", parse_ms=12),
        ]
        run = stream_bench.parse_capture(events[:-1] + extra + events[-1:])
        self.assertEqual(
            run["phases"]["steady"]["lines"]["LOADER"],
            {"requests": 3, "request_ms": 40},
        )
        self.assertEqual(
            len(run["load_phases"]), 2, "a LOADED line ends one load's phases"
        )
        self.assertEqual(
            run["load_phases"][0]["begin"], {"steps": 1, "step_ms": 650, "span_ms": 650}
        )
        self.assertEqual(run["load_phases"][1]["stage"]["span_ms"], 120)
        # A Rust record or a heartbeat between one load's phases does not start another load.
        heartbeat = {
            "t": 1.0,
            "kind": "heartbeat",
            "build_id": "ab",
            "tick_hz": 1,
            "drops": 0,
        }
        split = extra[:2] + [heartbeat, rust_event("noise")] + extra[2:]
        run = stream_bench.parse_capture(events[:-1] + split + events[-1:])
        self.assertEqual(len(run["load_phases"]), 2)
        self.assertEqual(sorted(run["load_phases"][0]), ["begin", "stage"])
        self.assertEqual(run["armed_ms"], 4046)
        self.assertEqual([l["data_us"] for l in run["logs"]["SD-PHASE"]], [4390, 4410])
        self.assertEqual(run["logs"]["LOADER-OPEN"], [{"ms": 70, "card_reads": 39}])
        self.assertEqual(run["logs"]["LOAD-STAGE"], [{"parse_ms": 12}])
        md = stream_bench.render(run)
        self.assertIn("The second song armed after 4.05 s.", md)
        self.assertIn("| begin | 1 | 650 | 650 |", md)
        self.assertIn("- LOADER: requests=3 request_ms=40", md)


class PercentileTests(unittest.TestCase):
    def test_percentile_is_the_upper_edge_of_its_bucket(self) -> None:
        # Two samples in [512, 1024), two in [1024, 2048).
        buckets = [0] * 10 + [2, 2]
        self.assertEqual(stream_bench.percentile(buckets, 0.5), 1024)
        self.assertEqual(stream_bench.percentile(buckets, 0.9), 2048)
        self.assertIsNone(stream_bench.percentile([], 0.5))
        self.assertEqual(stream_bench.percentile([3], 0.5), 1)

    def test_frames_convert_at_44100(self) -> None:
        self.assertAlmostEqual(stream_bench.to_ms(44100, "frames"), 1000.0)
        self.assertAlmostEqual(stream_bench.to_ms(1500, "us"), 1.5)


class MainTests(unittest.TestCase):
    def run_capture(self, events: list[dict]) -> tuple[int, Path]:
        tmp = Path(tempfile.mkdtemp())
        capture = tmp / "capture.events.jsonl"
        deluge_events.write_events(capture, events)
        code = stream_bench.main(
            ["--from-capture", str(capture), "--out", str(tmp / "out")]
        )
        return code, tmp / "out"

    def test_a_complete_run_writes_the_tables(self) -> None:
        code, out = self.run_capture(full_run())
        self.assertEqual(code, 0)
        md = next(out.glob("*.md")).read_text()
        self.assertIn("## steady", md)
        self.assertIn("| queue_wait | 4 | 15.87 | 23.22 | 24.94 | 24.94 | 24.94 |", md)
        self.assertIn("interaction 3 (max 40.00 ms)", md)
        self.assertIn("| free | 2 | 11800 | 5900 |", md)
        # 256 sectors over 4 reads of 2 ms each: 131072 bytes in 8000 µs.
        self.assertIn(
            "6 single-sector lookups, 4 data reads moving 256 sectors, data at 16.4 MB/s",
            md,
        )
        doc = json.loads(next(out.glob("*.json")).read_text())
        self.assertEqual(sorted(doc["run"]["phases"]), sorted(stream_bench.PHASES))

    def test_a_reported_failure_exits_4(self) -> None:
        fail = sb("STREAM-BENCH-FAIL playback stopped", level="error")
        fail["event"] = "STREAM-BENCH-FAIL"
        code, _ = self.run_capture(
            [*full_run()[:-1], fail, sb("STREAM-BENCH-DONE", failures=1)]
        )
        self.assertEqual(code, stream_bench.EXIT_FAILED)

    def test_a_capture_that_is_no_event_stream_exits_2(self) -> None:
        tmp = Path(tempfile.mkdtemp())
        capture = tmp / "old.txt"
        capture.write_text("STREAM-BENCH-DONE failures=0\n")
        code = stream_bench.main(
            ["--from-capture", str(capture), "--out", str(tmp / "out")]
        )
        self.assertEqual(code, stream_bench.EXIT_INCOMPLETE)
        self.assertFalse((tmp / "out").exists())

    def test_an_incomplete_run_exits_2(self) -> None:
        code, out = self.run_capture(full_run()[:-1])
        self.assertEqual(code, stream_bench.EXIT_INCOMPLETE)
        self.assertEqual(list(out.glob("*.md")), [])


if __name__ == "__main__":
    unittest.main()
