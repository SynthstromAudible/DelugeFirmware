#!/usr/bin/env python3
"""Tests for deluge_run.py's load through the app-loader's menu: `python3 -m unittest test_deluge_run` (from tools/)."""

import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import deluge_run
import probe_load


def args(**kw):
    a = deluge_run.build_parser().parse_args(["x.elf", "--chip", "R7S721020"])
    for k, v in kw.items():
        setattr(a, k, v)
    return a


def done(stdout="", returncode=0):
    return SimpleNamespace(stdout=stdout, returncode=returncode)


class Script:
    """A fake `run`: records every command and answers reads from a table keyed by the address argument. An answer
    is the read's stdout, or a `done(...)` for a whole result."""

    def __init__(self, answers):
        self.answers = answers
        self.calls = []

    def __call__(self, cmd):
        self.calls.append(cmd)
        if cmd[1] == "read":
            addr = int(cmd[cmd.index("b32") + 1], 0)
            queue = self.answers.get(addr, ["00000000\n"])
            # Each read takes the next answer; the last one repeats, as a word that stays put.
            answer = queue.pop(0) if len(queue) > 1 else queue[0]
            return answer if isinstance(answer, SimpleNamespace) else done(answer)
        return done()

    def verbs(self):
        return [c[1] for c in self.calls]


BOX = probe_load.MAILBOX + probe_load.MIRROR
# The mailbox reads LHLD for the hold poll, then empty once the loader has taken the launch request.
GOOD = {
    probe_load.ICEREG_JTTRCSEL: ["00000000\n"],
    probe_load.XIP_BASE: ["ea000012\n"],
    BOX: ["444c484c\n", "00000000\n"],
}


def answers():
    return {k: list(v) for k, v in GOOD.items()}


class DelugeRunTests(unittest.TestCase):
    def sleep(self, seconds):
        # A fake clock: a sleep passes its time.
        self.now += seconds

    def setUp(self):
        self.files = Path(tempfile.mkdtemp())
        self.now = 1000.0
        for target, value in (
            (
                "probe_load.plan",
                lambda elf, paints=(): probe_load.Plan(0x0C001000, (), ()),
            ),
            ("deluge_run.Elf", lambda path: None),
            ("deluge_run.time.sleep", self.sleep),
            ("deluge_run.time.monotonic", lambda: self.now),
        ):
            patcher = mock.patch(target, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_every_call_names_the_chip(self):
        base = deluge_run.base_args(args())
        self.assertEqual(base[1:3], ["--chip", "R7S721020"])

    def test_the_loader_holds_when_the_mailbox_reads_lhld(self):
        self.assertTrue(deluge_run.held("0x6000f000: 0x444c484c\n"))
        self.assertTrue(deluge_run.held("444c484c\n"))
        self.assertFalse(deluge_run.held("0x6000f000: 0x444c4850\n"))
        self.assertFalse(deluge_run.held(""))

    def test_a_good_board_loads_hold_first_launch_last(self):
        run = Script(answers())
        self.assertIsNone(deluge_run.load_through_loader(args(), self.files, run))
        writes = [c for c in run.calls if c[1] == "write"]
        self.assertEqual(writes[-1][-1], f"{probe_load.LAUNCH_REQUEST:#x}")
        first_hold = next(
            i for i, c in enumerate(run.calls) if f"{probe_load.HOLD_REQUEST:#x}" in c
        )
        launch = run.calls.index(writes[-1])
        self.assertLess(first_hold, launch)
        self.assertTrue(all(c[1] == "read" for c in run.calls[launch + 1 :]))

    def watch_reads(self, read_s):
        """How many reads a launch's watch makes when each probe-rs read takes `read_s` of the fake clock."""
        script = Script(answers())

        def run(cmd):
            self.now += read_s
            return script(cmd)

        self.assertIsNone(deluge_run.load_through_loader(args(), self.files, run))
        launch = max(i for i, c in enumerate(script.calls) if c[1] == "write")
        return len(script.calls[launch + 1 :])

    def test_an_empty_state_word_is_watched_for_the_whole_window_before_a_launch(self):
        reads = self.watch_reads(0.0)
        self.assertGreaterEqual(
            reads * probe_load.LAUNCH_POLL_S, probe_load.LAUNCH_WAIT_S - 1e-9
        )

    def test_the_watch_is_bounded_by_time_not_by_reads(self):
        # Each probe-rs read is its own process: slow reads mean fewer of them in the same window.
        self.assertLess(self.watch_reads(0.5), self.watch_reads(0.0))

    def test_the_watch_reads_at_least_twice_however_slow_a_read_is(self):
        self.assertEqual(self.watch_reads(10.0), 2)

    def test_a_refused_launch_names_the_loader_s_code(self):
        run = Script(
            {
                **answers(),
                BOX: ["444c484c\n", "48434c50\n", "00000000\n", "444c484c\n"],
                BOX + probe_load.REFUSAL_CODE: ["0000001f\n"],
            }
        )
        err = deluge_run.load_through_loader(args(), self.files, run)
        self.assertIn("CODE 31", err)
        self.assertIn("CRC", err)

    def test_a_launch_request_never_taken_says_the_core_may_be_halted(self):
        run = Script({**answers(), BOX: ["444c484c\n", "48434c50\n"]})
        err = deluge_run.load_through_loader(args(), self.files, run)
        self.assertIn("halted or the loader is not polling", err)

    def test_a_failed_read_is_an_error_not_a_zero(self):
        run = Script(
            {**answers(), probe_load.ICEREG_JTTRCSEL: [done("", returncode=1)]}
        )
        err = deluge_run.load_through_loader(args(), self.files, run)
        self.assertIn("read failed", err)
        self.assertFalse(any(f"{probe_load.HOLD_REQUEST:#x}" in c for c in run.calls))
        run = Script({**answers(), probe_load.XIP_BASE: [""]})
        self.assertIn(
            "read failed", deluge_run.load_through_loader(args(), self.files, run)
        )

    def test_trace_pins_are_cleared_once_then_the_load_goes_ahead(self):
        table = answers()
        table[probe_load.ICEREG_JTTRCSEL] = [
            f"{probe_load.TRCMUX_SEL:08x}\n",
            "00000000\n",
        ]
        run = Script(table)
        self.assertIsNone(deluge_run.load_through_loader(args(), self.files, run))
        key = f"{probe_load.LAR_KEY:#x}"
        self.assertTrue(any(c[1] == "write" and key in c for c in run.calls))

    def test_trace_pins_that_stay_set_refuse_before_any_hold(self):
        table = answers()
        table[probe_load.ICEREG_JTTRCSEL] = [f"{probe_load.TRCMUX_SEL:08x}\n"]
        run = Script(table)
        err = deluge_run.load_through_loader(args(), self.files, run)
        self.assertIn("power-cycle", err)
        self.assertFalse(any(f"{probe_load.HOLD_REQUEST:#x}" in c for c in run.calls))

    def test_a_loader_that_never_holds_is_diagnosed(self):
        run = Script({**answers(), BOX: ["444c4850\n"]})
        err = deluge_run.load_through_loader(args(), self.files, run)
        self.assertIn("did not hold", err)
        self.assertIn("PHLD", err)
        self.assertIn("core state not read", err)
        self.assertNotIn("0x00000000", err)
        self.assertFalse(
            any(
                c[1] == "write" and f"{probe_load.LAUNCH_REQUEST:#x}" in c
                for c in run.calls
            )
        )


class OutputTests(unittest.TestCase):
    def main_json(self, error):
        out = io.StringIO()
        with (
            mock.patch("sys.argv", ["deluge_run.py", "x.elf", "--json"]),
            mock.patch("deluge_run.os.path.isfile", lambda path: True),
            mock.patch("deluge_run.load_through_loader", lambda *a: error),
            contextlib.redirect_stdout(out),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            code = deluge_run.main()
        return code, json.loads(out.getvalue())

    def test_a_launch_is_the_result_with_no_rtt(self):
        code, res = self.main_json(None)
        self.assertEqual(code, 0)
        self.assertEqual(res["exit"], "launched")
        self.assertTrue(res["flashed"])
        self.assertEqual(res["rtt"], [])

    def test_a_refused_load_is_a_probe_error(self):
        code, res = self.main_json("CODE 31")
        self.assertEqual(code, 3)
        self.assertEqual((res["exit"], res["error"]), ("probe-error", "CODE 31"))

    def test_a_load_error_reaches_stderr_under_quiet(self):
        res = deluge_run.Result(exit="probe-error", error="CODE 31")
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            deluge_run.emit(res, args(quiet=True))
        self.assertIn("CODE 31", err.getvalue())


if __name__ == "__main__":
    unittest.main()
