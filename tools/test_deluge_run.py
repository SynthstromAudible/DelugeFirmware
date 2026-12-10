#!/usr/bin/env python3
"""Tests for deluge_run.py's load through the app-loader's menu: `python3 -m unittest test_deluge_run` (from tools/)."""

import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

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
    """A fake `run`: records every command and answers reads from a table keyed by the address argument."""

    def __init__(self, answers):
        self.answers = answers
        self.calls = []

    def __call__(self, cmd):
        self.calls.append(cmd)
        if cmd[1] == "read":
            addr = int(cmd[cmd.index("b32") + 1], 0)
            queue = self.answers.get(addr, ["00000000\n"])
            return done(queue.pop(0) if len(queue) > 1 else queue[0])
        return done()

    def verbs(self):
        return [c[1] for c in self.calls]


GOOD = {
    probe_load.ICEREG_JTTRCSEL: ["00000000\n"],
    probe_load.XIP_BASE: ["ea000012\n"],
    probe_load.MAILBOX + probe_load.MIRROR: ["444c484c\n"],
}


class FakePlan:
    pass


class DelugeRunTests(unittest.TestCase):
    def setUp(self):
        self.files = Path(tempfile.mkdtemp())
        self._plan = probe_load.plan
        self._sleep = deluge_run.time.sleep
        probe_load.plan = lambda elf, paints=(): probe_load.Plan(0x0C001000, (), ())
        deluge_run.Elf = lambda path: None
        deluge_run.time.sleep = lambda s: None

    def tearDown(self):
        probe_load.plan = self._plan
        deluge_run.time.sleep = self._sleep

    def test_every_call_names_the_chip(self):
        base = deluge_run.base_args(args())
        self.assertEqual(base[1:3], ["--chip", "R7S721020"])

    def test_the_loader_holds_when_the_mailbox_reads_lhld(self):
        self.assertTrue(deluge_run.held("0x6000f000: 0x444c484c\n"))
        self.assertTrue(deluge_run.held("444c484c\n"))
        self.assertFalse(deluge_run.held("0x6000f000: 0x444c4850\n"))
        self.assertFalse(deluge_run.held(""))

    def test_rtt_comes_from_attach_not_run(self):
        cmd = deluge_run.attach_command(args())
        self.assertEqual(cmd[1], "attach")
        self.assertEqual(cmd[-1], "x.elf")
        self.assertNotIn("run", cmd)

    def test_a_good_board_loads_hold_first_launch_last(self):
        run = Script({k: list(v) for k, v in GOOD.items()})
        self.assertIsNone(deluge_run.load_through_loader(args(), self.files, run))
        writes = [c for c in run.calls if c[1] == "write"]
        self.assertEqual(run.calls[-1][1], "write")
        self.assertEqual(writes[-1][-1], f"{probe_load.LAUNCH_REQUEST:#x}")
        first_hold = next(
            i for i, c in enumerate(run.calls) if f"{probe_load.HOLD_REQUEST:#x}" in c
        )
        last_poll = max(i for i, c in enumerate(run.calls) if c[1] == "read")
        self.assertLess(first_hold, last_poll)

    def test_trace_pins_are_cleared_once_then_the_load_goes_ahead(self):
        answers = {k: list(v) for k, v in GOOD.items()}
        answers[probe_load.ICEREG_JTTRCSEL] = [
            f"{probe_load.TRCMUX_SEL:08x}\n",
            "00000000\n",
        ]
        run = Script(answers)
        self.assertIsNone(deluge_run.load_through_loader(args(), self.files, run))
        key = f"{probe_load.LAR_KEY:#x}"
        self.assertTrue(any(c[1] == "write" and key in c for c in run.calls))

    def test_trace_pins_that_stay_set_refuse_before_any_hold(self):
        answers = {k: list(v) for k, v in GOOD.items()}
        answers[probe_load.ICEREG_JTTRCSEL] = [f"{probe_load.TRCMUX_SEL:08x}\n"]
        run = Script(answers)
        err = deluge_run.load_through_loader(args(), self.files, run)
        self.assertIn("power-cycle", err)
        self.assertFalse(any(f"{probe_load.HOLD_REQUEST:#x}" in c for c in run.calls))

    def test_a_loader_that_never_holds_is_diagnosed(self):
        answers = {k: list(v) for k, v in GOOD.items()}
        answers[probe_load.MAILBOX + probe_load.MIRROR] = ["444c4850\n"]
        run = Script(answers)
        err = deluge_run.load_through_loader(args(), self.files, run)
        self.assertIn("did not hold", err)
        self.assertIn("PHLD", err)
        self.assertFalse(
            any(
                c[1] == "write" and f"{probe_load.LAUNCH_REQUEST:#x}" in c
                for c in run.calls
            )
        )


if __name__ == "__main__":
    unittest.main()
