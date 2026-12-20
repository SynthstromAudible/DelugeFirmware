"""Tests for dsp_bench.py, run against canned captures of the device's events (JSONL, as the decoder prints them).

Gate dsp-bench-parser:
    the DSP bench host script's parsing of device captures: partial, mismatched and malformed runs are rejected, a run
    failing the calibration_loop or DBGAUTHSTATUS sanity check is written marked and exits 4, and the table text and
    probe arguments are exact
"""

import io
import json
import os
import subprocess
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

import deluge_events
import dsp_bench
import rig_lock
from testdata.device_events_fixtures import log_event, rust_event

DATA = Path(__file__).parent / "testdata"
COMPLETE = DATA / "bench_capture_complete.jsonl"
TRUNCATED = DATA / "bench_capture_truncated.jsonl"
MISMATCH = DATA / "bench_capture_count_mismatch.jsonl"
EXTREMES = DATA / "bench_capture_extremes.jsonl"
SANITY_INST = DATA / "bench_capture_sanity_inst.jsonl"
SANITY_CPS = DATA / "bench_capture_sanity_cps.jsonl"
SANITY_SNE = DATA / "bench_capture_sanity_sne.jsonl"
PARKED = rust_event("BENCH-PARKED pads, LEDs and OLED off", target="bench")

GAIN_32 = dsp_bench.Record(
    case="gain",
    n=32,
    k=64,
    cycles=9876,
    cps="4.82",
    l1d_refill=3,
    inst=14336,
    dc_stall=40,
    issue_empty=2100,
    neon=4096,
)

HEADER = (
    "| case | n | cps | cycles | l1d_refill/sample | inst/sample | dc_stall/sample "
    "| issue_empty/sample | neon/sample |\n"
    "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n"
)


def events(path):
    return deluge_events.read_events(path)


def bench(case, **fields):
    """A BENCH event: n 32, k 64 and every count 0 unless given."""
    defaults = {"n": 32, "k": 64, "cycles": 0}
    counts = {e: 0 for e in dsp_bench.EVENTS}
    return log_event("BENCH", case=case, **(defaults | counts | fields))


def unparked_events():
    """The complete capture without its parked event: a run whose device did not go dark."""
    return [e for e in events(COMPLETE) if e.get("event") != "BENCH-PARKED"]


def index_of(capture, case, n):
    """The position of @p case's BENCH event at block size @p n."""
    return next(
        i
        for i, e in enumerate(capture)
        if e.get("event") == "BENCH"
        and (e["fields"]["case"], e["fields"]["n"]) == (case, n)
    )


def run_main(*args):
    out, err = io.StringIO(), io.StringIO()
    with redirect_stdout(out), redirect_stderr(err):
        code = dsp_bench.main(list(args))
    return code, out.getvalue(), err.getvalue()


class ParseTests(unittest.TestCase):
    def parse(self, path):
        return dsp_bench.parse_capture(events(path))

    def test_complete_capture_records_are_exact(self):
        cap = self.parse(COMPLETE)
        self.assertEqual(cap.errors, [])
        self.assertEqual(cap.done_count, 12)
        self.assertEqual(len(cap.records), 12)
        self.assertEqual(cap.records[0].case, "calibration")
        self.assertEqual(cap.records[1], GAIN_32)
        self.assertEqual(
            [(r.case, r.n) for r in cap.records[-4:]],
            [
                ("calibration", 128),
                ("gain", 128),
                ("duck", 128),
                ("calibration_loop", 128),
            ],
        )

    def test_other_events_are_ignored(self):
        cap = self.parse(COMPLETE)
        self.assertEqual(
            {r.case for r in cap.records},
            {"calibration", "gain", "duck", "calibration_loop"},
        )
        self.assertEqual(cap.errors, [])

    def test_parked_line_after_done_is_seen(self):
        self.assertTrue(self.parse(COMPLETE).parked)

    def test_no_parked_line_is_not_parked(self):
        self.assertFalse(self.parse(TRUNCATED).parked)
        self.assertFalse(dsp_bench.parse_capture(unparked_events()).parked)

    def test_parked_event_before_done_does_not_count(self):
        cap = dsp_bench.parse_capture([PARKED, log_event("BENCH-DONE", cases=0)])
        self.assertFalse(cap.parked)

    def test_events_after_done_are_not_measurements(self):
        error = log_event("BENCH-ERROR", level="error", direction="fwd", size=64)
        cap = dsp_bench.parse_capture([*events(COMPLETE), error, bench("late")])
        self.assertEqual(cap.errors, [])
        self.assertEqual(len(cap.records), 12)

    def test_truncated_has_no_done(self):
        cap = self.parse(TRUNCATED)
        self.assertIsNone(cap.done_count)
        self.assertEqual(len(cap.records), 7)

    def test_info_events_are_recorded_as_hex_and_not_counted(self):
        cap = self.parse(COMPLETE)
        self.assertEqual(cap.info, {"dbgauthstatus": "0x000000ff"})
        self.assertEqual(cap.done_count, len(cap.records))

    def test_malformed_info_event_is_an_error(self):
        cap = dsp_bench.parse_capture(
            [
                log_event("BENCH-INFO", key="dbgauthstatus"),
                log_event("BENCH-DONE", cases=0),
            ]
        )
        self.assertEqual(len(cap.errors), 1)
        self.assertIn("event 1", cap.errors[0])
        self.assertEqual(cap.info, {})

    def test_malformed_event_reports_its_position(self):
        capture = events(COMPLETE)
        gain = index_of(capture, "gain", 32)
        del capture[gain]["fields"]["neon"]
        cap = dsp_bench.parse_capture(capture)
        self.assertEqual(len(cap.errors), 1)
        self.assertIn(f"event {gain + 1}", cap.errors[0])
        self.assertIn("neon", cap.errors[0])

    def test_a_count_that_is_no_integer_is_malformed(self):
        cap = dsp_bench.parse_capture([bench("x", cycles="many")])
        self.assertIn("cycles", cap.errors[0])

    def test_bench_error_events_are_errors(self):
        error = log_event("BENCH-ERROR", level="error", direction="inv", size=256)
        cap = dsp_bench.parse_capture([error, log_event("BENCH-DONE", cases=0)])
        self.assertEqual(len(cap.errors), 1)
        self.assertIn("event 1", cap.errors[0])
        self.assertIn("direction=inv size=256", cap.errors[0])


class TableTests(unittest.TestCase):
    def test_table_text_is_exact(self):
        cap = dsp_bench.parse_capture(events(COMPLETE))
        table = dsp_bench.render_table(cap.records)
        lines = table.splitlines(keepends=True)
        self.assertEqual("".join(lines[:2]), HEADER)
        self.assertEqual(len(lines), 2 + 12)
        self.assertEqual(
            lines[3],
            "| gain | 32 | 4.82 | 9876 | 0.00 | 7.00 | 0.02 | 1.03 | 2.00 |\n",
        )
        self.assertEqual(
            lines[2],
            "| calibration | 32 | 0.59 | 1210 | 0.00 | 0.50 | 0.00 | 0.15 | 0.00 |\n",
        )
        self.assertEqual(
            lines[-2],
            "| duck | 128 | 15.24 | 124873 | 0.01 | 20.00 | 0.15 | 4.36 | 0.00 |\n",
        )

    def test_per_sample_rounds_half_up(self):
        self.assertEqual(dsp_bench.per_sample(1, 64, 32), "0.00")
        self.assertEqual(dsp_bench.per_sample(1024, 64, 32), "0.50")
        self.assertEqual(dsp_bench.per_sample(10, 4, 5), "0.50")
        self.assertEqual(dsp_bench.per_sample(1, 8, 2), "0.06")

    def test_a_lanes_case_is_tabulated_per_channel_sample(self):
        event = bench("pole_x4", lanes=4, cycles=49152, inst=65536, dc_stall=8192)
        record = dsp_bench.record(event)
        self.assertEqual(record.lanes, 4)
        self.assertEqual(record.cps, "6.00")
        self.assertEqual(
            dsp_bench.render_table([record]).splitlines()[2],
            "| pole_x4 | 32x4 | 6.00 | 49152 | 0.00 | 8.00 | 1.00 | 0.00 | 0.00 |",
        )

    def test_a_mono_event_has_one_lane(self):
        self.assertEqual(dsp_bench.record(bench("x")).lanes, 1)
        self.assertEqual(GAIN_32.lanes, 1)

    def test_a_lanes_field_below_one_is_malformed(self):
        with self.assertRaises(ValueError):
            dsp_bench.record(bench("x", lanes=0))

    def test_cps_is_the_cycles_per_channel_sample_rounded_half_up(self):
        self.assertEqual(dsp_bench.record(bench("c", cycles=640)).cps, "0.31")
        self.assertEqual(dsp_bench.record(bench("c", cycles=256)).cps, "0.13")
        self.assertEqual(dsp_bench.record(bench("c", cycles=2047)).cps, "1.00")
        self.assertEqual(dsp_bench.record(bench("c", cycles=8274, lanes=8)).cps, "0.51")

    def test_per_sample_divides_by_the_lanes(self):
        self.assertEqual(dsp_bench.per_sample(1024, 64, 32, 2), "0.25")

    def test_per_sample_of_no_samples_is_zero(self):
        self.assertEqual(dsp_bench.per_sample(5, 0, 32), "0.00")
        self.assertEqual(dsp_bench.per_sample(5, 64, 0), "0.00")


class SanityTests(unittest.TestCase):
    def sanity(self, capture):
        return dsp_bench.sanity(dsp_bench.parse_capture(capture))

    def test_complete_capture_is_sane(self):
        self.assertEqual(self.sanity(events(COMPLETE)), [])

    def test_inst_outside_the_band_fails(self):
        found = self.sanity(events(SANITY_INST))
        self.assertEqual(len(found), 1)
        self.assertIn("calibration_loop n=64", found[0])
        self.assertIn("inst=0", found[0])
        self.assertIn("[65536, 67584]", found[0])

    def test_inst_above_the_band_fails_and_its_edges_pass(self):
        capture = events(COMPLETE)
        loop = capture[index_of(capture, "calibration_loop", 32)]
        for inst, sane in (
            (32768, True),
            (34816, True),
            (32767, False),
            (34817, False),
        ):
            loop["fields"]["inst"] = inst
            self.assertEqual(self.sanity(capture) == [], sane, inst)

    def test_low_cps_fails(self):
        found = self.sanity(events(SANITY_CPS))
        self.assertEqual(len(found), 1)
        self.assertIn("calibration_loop n=128", found[0])
        self.assertIn("cps=31.99", found[0])

    def test_sne_clear_fails(self):
        found = self.sanity(events(SANITY_SNE))
        self.assertEqual(len(found), 1)
        self.assertIn("0x000000bf", found[0])
        self.assertIn("SNE", found[0])

    def test_a_missing_calibration_loop_fails(self):
        capture = events(COMPLETE)
        del capture[index_of(capture, "calibration_loop", 64)]
        found = self.sanity(capture)
        self.assertEqual(found, ["no calibration_loop result at n=64"])

    def test_a_missing_dbgauthstatus_fails(self):
        capture = [e for e in events(COMPLETE) if e.get("event") != "BENCH-INFO"]
        found = self.sanity(capture)
        self.assertEqual(len(found), 1)
        self.assertIn("dbgauthstatus", found[0])


class ExtremeValueTests(unittest.TestCase):
    def test_small_cps_and_large_cycles_parse_and_tabulate(self):
        cap = dsp_bench.parse_capture(events(EXTREMES))
        self.assertEqual(cap.errors, [])
        self.assertEqual(cap.done_count, 2)
        calibration, slow = cap.records
        self.assertEqual((calibration.cps, calibration.cycles), ("0.05", 410))
        self.assertEqual((slow.cps, slow.cycles), ("488281.25", 4_000_000_000))
        self.assertEqual(slow.inst, 2**32 - 1)
        lines = dsp_bench.render_table(cap.records).splitlines()
        self.assertEqual(
            lines[2],
            "| calibration | 128 | 0.05 | 410 | 0.00 | 0.13 | 0.00 | 0.00 | 0.00 |",
        )
        self.assertEqual(
            lines[3],
            "| slow | 128 | 488281.25 | 4000000000 | 488281.25 | 524288.00 | 0.00 | 0.00 | 0.00 |",
        )


class CaptureCliTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.out = Path(tmp.name) / "bench"
        for name, value in (("git_sha", "abc1234"), ("today", "2026-10-08")):
            patcher = mock.patch.object(dsp_bench, name, return_value=value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_complete_capture_writes_md_and_json(self):
        code, _, _ = run_main("--from-capture", str(COMPLETE), "--out", str(self.out))
        self.assertEqual(code, 0)
        md = self.out / "2026-10-08-abc1234.md"
        js = self.out / "2026-10-08-abc1234.json"
        self.assertTrue(md.read_text().startswith(HEADER))
        doc = json.loads(js.read_text())
        self.assertEqual(doc["meta"]["sha"], "abc1234")
        self.assertEqual(doc["meta"]["date"], "2026-10-08")
        self.assertEqual(doc["meta"]["probe"], "capture")
        self.assertEqual(doc["meta"]["info"], {"dbgauthstatus": "0x000000ff"})
        self.assertTrue(doc["meta"]["parked"])
        self.assertEqual(doc["meta"]["sanity"], {"passed": True, "failures": []})
        self.assertEqual(len(doc["records"]), 12)
        self.assertEqual(doc["records"][1]["case"], "gain")
        self.assertEqual(doc["records"][1]["cycles"], 9876)

    def test_complete_capture_does_not_warn(self):
        _, _, err = run_main("--from-capture", str(COMPLETE), "--out", str(self.out))
        self.assertNotIn("warning", err)

    def write(self, name, capture):
        path = Path(self.out.parent) / name
        deluge_events.write_events(path, capture)
        return path

    def test_unparked_capture_is_written_with_a_warning(self):
        capture = self.write("unparked.jsonl", unparked_events())
        code, _, err = run_main("--from-capture", str(capture), "--out", str(self.out))
        self.assertEqual(code, 0)
        self.assertIn("warning: no BENCH-PARKED event", err)
        self.assertIn("may still be lit", err)
        self.assertTrue(
            (self.out / "2026-10-08-abc1234.md").read_text().startswith(HEADER)
        )
        doc = json.loads((self.out / "2026-10-08-abc1234.json").read_text())
        self.assertFalse(doc["meta"]["parked"])
        self.assertEqual(len(doc["records"]), 12)

    def test_unparked_capture_names_the_devices_last_line(self):
        ready = rust_event("ready", target="deluge_bsp::trigger_clock")
        capture = self.write("stalled.jsonl", [*unparked_events(), ready])
        _, _, err = run_main("--from-capture", str(capture), "--out", str(self.out))
        self.assertIn(
            "the device's last line: 'INFO  [deluge_bsp::trigger_clock] ready'", err
        )

    def test_last_line_skips_events_without_text(self):
        done = log_event("BENCH-DONE", cases=0)
        heartbeat = {
            "t": 1.0,
            "kind": "heartbeat",
            "build_id": "ab",
            "tick_hz": 1,
            "drops": 0,
        }
        self.assertEqual(dsp_bench.last_line([done, heartbeat]), done["display"])
        self.assertIsNone(dsp_bench.last_line([]))

    def test_rerun_same_sha_overwrites(self):
        run_main("--from-capture", str(COMPLETE), "--out", str(self.out))
        md = self.out / "2026-10-08-abc1234.md"
        md.write_text("stale")
        code, _, _ = run_main("--from-capture", str(COMPLETE), "--out", str(self.out))
        self.assertEqual(code, 0)
        self.assertTrue(md.read_text().startswith(HEADER))
        self.assertEqual(len(list(self.out.iterdir())), 2)

    def test_a_capture_that_is_no_event_stream_exits_2(self):
        old = self.out.parent / "old.txt"
        old.write_text("BENCH case=gain n=16 k=1 cycles=1\n")
        code, _, err = run_main("--from-capture", str(old), "--out", str(self.out))
        self.assertEqual(code, 2)
        self.assertIn("line 1: not a JSON event", err)
        self.assertFalse(self.out.exists())

    def test_a_capture_that_lost_events_exits_2(self):
        capture = self.out.parent / "lost.events.jsonl"
        lost = events(COMPLETE)
        lost.insert(2, {"t": 1.0, "kind": "drop", "count": 1})
        deluge_events.write_events(capture, lost)
        code, _, err = run_main("--from-capture", str(capture), "--out", str(self.out))
        self.assertEqual(code, 2)
        self.assertIn("the device dropped 1 event(s)", err)

    def test_truncated_exits_2_and_writes_nothing(self):
        code, _, err = run_main(
            "--from-capture", str(TRUNCATED), "--out", str(self.out)
        )
        self.assertEqual(code, 2)
        self.assertIn("BENCH-DONE", err)
        self.assertFalse(self.out.exists())

    def test_count_mismatch_exits_2_and_writes_nothing(self):
        code, _, err = run_main("--from-capture", str(MISMATCH), "--out", str(self.out))
        self.assertEqual(code, 2)
        self.assertIn("BENCH-DONE counts 12 results but 9 BENCH events were read", err)
        self.assertFalse(self.out.exists())

    def assert_insane_run(self, capture, failure):
        code, out, err = run_main(
            "--from-capture", str(capture), "--out", str(self.out)
        )
        self.assertEqual(code, 4)
        self.assertIn(failure, err)
        md = (self.out / "2026-10-08-abc1234.md").read_text()
        banner, rest = md.split("\n", 1)
        self.assertTrue(banner.startswith("**SANITY CHECK FAILED**"), banner)
        self.assertIn(failure, banner)
        self.assertTrue(rest.lstrip("\n").startswith(HEADER))
        doc = json.loads((self.out / "2026-10-08-abc1234.json").read_text())
        self.assertFalse(doc["meta"]["sanity"]["passed"])
        self.assertEqual(len(doc["meta"]["sanity"]["failures"]), 1)
        self.assertIn(failure, doc["meta"]["sanity"]["failures"][0])
        self.assertEqual(len(doc["records"]), 12)
        self.assertIn("SANITY CHECK FAILED", out)

    def test_inst_out_of_band_writes_a_marked_table_and_exits_4(self):
        self.assert_insane_run(SANITY_INST, "inst=0")

    def test_low_cps_writes_a_marked_table_and_exits_4(self):
        self.assert_insane_run(SANITY_CPS, "cps=31.99")

    def test_sne_clear_writes_a_marked_table_and_exits_4(self):
        self.assert_insane_run(SANITY_SNE, "SNE")

    def test_malformed_event_exits_2_naming_it(self):
        capture = events(COMPLETE)
        gain = index_of(capture, "gain", 32)
        del capture[gain]["fields"]["neon"]
        bad = self.write("bad.jsonl", capture)
        code, _, err = run_main("--from-capture", str(bad), "--out", str(self.out))
        self.assertEqual(code, 2)
        self.assertIn(f"event {gain + 1}", err)
        self.assertFalse(self.out.exists())

    def test_an_error_event_makes_the_run_incomplete(self):
        capture = events(COMPLETE)
        error = log_event("BENCH-ERROR", level="error", direction="fwd", size=64)
        capture.insert(index_of(capture, "gain", 32), error)
        bad = self.write("error.jsonl", capture)
        code, _, err = run_main("--from-capture", str(bad), "--out", str(self.out))
        self.assertEqual(code, 2)
        self.assertIn("direction=fwd size=64", err)
        self.assertFalse(self.out.exists())


class RunPathTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.out = Path(tmp.name) / "bench"
        for name, value in (("git_sha", "abc1234"), ("today", "2026-10-08")):
            patcher = mock.patch.object(dsp_bench, name, return_value=value)
            patcher.start()
            self.addCleanup(patcher.stop)
        # As if run by a tool that holds the rig: these runs reach no Pi
        held = mock.patch.dict(os.environ, {rig_lock.HELD_ENV: "probe-host"})
        held.start()
        self.addCleanup(held.stop)

    def completed(self, capture, code=0):
        return subprocess.CompletedProcess(
            args=[],
            returncode=code,
            stdout=json.dumps({"events": capture, "exit": "event"}),
            stderr="",
        )

    def test_select_reaches_the_jlink_script(self):
        rtt = events(COMPLETE)
        with mock.patch.object(
            dsp_bench.subprocess, "run", return_value=self.completed(rtt)
        ) as run:
            code, _, _ = run_main("--select", "IP=probe-host", "--out", str(self.out))
        self.assertEqual(code, 0)
        self.assertEqual(run.call_args.args[0][-2:], ["--select", "IP=probe-host"])

    def test_jlink_arguments_are_exact(self):
        rtt = events(COMPLETE)
        with mock.patch.object(
            dsp_bench.subprocess, "run", return_value=self.completed(rtt)
        ) as run:
            code, _, _ = run_main(
                "--elf", "x/deluge.elf", "--timeout", "90", "--out", str(self.out)
            )
        self.assertEqual(code, 0)
        script = str(Path(dsp_bench.__file__).resolve().parent / "deluge_jlink.py")
        run.assert_called_once()
        self.assertEqual(
            run.call_args.args[0],
            [
                dsp_bench.sys.executable,
                script,
                "x/deluge.elf",
                "--until-event",
                "BENCH-PARKED",
                "--fail-on-event",
                "panic",
                "--fail-on-event",
                "BENCH-ERROR",
                "--json",
                "--quiet",
                "--timeout",
                "90",
            ],
        )
        doc = json.loads((self.out / "2026-10-08-abc1234.json").read_text())
        self.assertEqual(doc["meta"]["probe"], "jlink")
        self.assertEqual(len(doc["records"]), 12)
        saved = self.out / "2026-10-08-abc1234.events.jsonl"
        self.assertEqual(deluge_events.read_events(saved), events(COMPLETE))

    def test_probe_error_code_is_passed_through(self):
        proc = subprocess.CompletedProcess(
            args=[], returncode=3, stdout="", stderr="no probe"
        )
        with mock.patch.object(dsp_bench.subprocess, "run", return_value=proc):
            code, _, err = run_main("--out", str(self.out))
        self.assertEqual(code, 3)
        self.assertIn("no probe", err)
        self.assertFalse(self.out.exists())

    def test_a_failed_probe_s_events_are_kept(self):
        with mock.patch.object(
            dsp_bench.subprocess,
            "run",
            return_value=self.completed(events(TRUNCATED), 5),
        ):
            code, _, _ = run_main("--out", str(self.out))
        self.assertEqual(code, 3)
        saved = self.out / "2026-10-08-abc1234.events.jsonl"
        self.assertEqual(deluge_events.read_events(saved), events(TRUNCATED))

    def test_no_json_result_names_the_exit_code(self):
        proc = subprocess.CompletedProcess(
            args=[], returncode=2, stdout="", stderr="gdb went away"
        )
        with mock.patch.object(dsp_bench.subprocess, "run", return_value=proc):
            code, _, err = run_main("--out", str(self.out))
        self.assertEqual(code, 3)
        self.assertIn("exited 2", err)
        self.assertIn("gdb went away", err)

    def test_probe_usage_error_exits_3_not_the_sanity_code(self):
        proc = subprocess.CompletedProcess(
            args=[], returncode=4, stdout="", stderr="no such file"
        )
        with mock.patch.object(dsp_bench.subprocess, "run", return_value=proc):
            code, _, err = run_main("--out", str(self.out))
        self.assertEqual(code, 3)
        self.assertIn("(4)", err)
        self.assertIn("no such file", err)
        self.assertFalse(self.out.exists())

    def test_timeout_with_partial_rtt_exits_2(self):
        with mock.patch.object(
            dsp_bench.subprocess,
            "run",
            return_value=self.completed(events(TRUNCATED), 2),
        ):
            code, _, err = run_main("--out", str(self.out))
        self.assertEqual(code, 2)
        self.assertIn("BENCH-DONE", err)
        # The events are kept, so a failed run can be read again.
        self.assertEqual(
            [p.name for p in self.out.iterdir()], ["2026-10-08-abc1234.events.jsonl"]
        )

    def test_timeout_after_done_without_parking_is_written_with_a_warning(self):
        with mock.patch.object(
            dsp_bench.subprocess,
            "run",
            return_value=self.completed(unparked_events(), 2),
        ):
            code, _, err = run_main("--out", str(self.out))
        self.assertEqual(code, 0)
        self.assertIn("may still be lit", err)
        doc = json.loads((self.out / "2026-10-08-abc1234.json").read_text())
        self.assertFalse(doc["meta"]["parked"])

    def test_fail_on_bench_error_exits_2(self):
        error = log_event("BENCH-ERROR", level="error", direction="inv", size=128)
        capture = [*events(TRUNCATED)[:4], error]
        with mock.patch.object(
            dsp_bench.subprocess, "run", return_value=self.completed(capture, 1)
        ):
            code, _, err = run_main("--out", str(self.out))
        self.assertEqual(code, 2)
        self.assertIn("direction=inv size=128", err)
        self.assertFalse((self.out / "2026-10-08-abc1234.md").exists())


if __name__ == "__main__":
    unittest.main()
