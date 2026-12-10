#!/usr/bin/env python3
"""Tests for deluge_jlink.py: `python3 -m unittest test_deluge_jlink` (from tools/).

Gate deluge-jlink:
    deluge_jlink loads through the app-loader's menu (probe_load's sequence) and nothing else: no gdb `load`, no
    write to SDRAM or SRAM except through the mirror after the loader holds, and a paint is a staged write; the
    core is resumed after the launch request; trace pins that hold the flash are cleared or refused before the
    reset, and a loader that never holds is diagnosed from gdb's transcript
"""

import tempfile
import unittest
from pathlib import Path

import deluge_jlink
import probe_load
from deluge_trace.coresight import ICEREG_JTTRCSEL, TRCMUX_SEL
from test_probe_load import SRAM_CODE, FakeElf


def reads(**by_name):
    return [f"deluge-probe-load: {k} = {v:#x}" for k, v in by_name.items()]


def read_lines(jttrcsel, vector0):
    return [
        f"deluge-probe-load: {ICEREG_JTTRCSEL:#x} = {jttrcsel:#x}",
        f"deluge-probe-load: {probe_load.XIP_BASE:#x} = {vector0:#x}",
    ]


class LoadScriptTests(unittest.TestCase):
    def test_the_script_is_probe_load_s_then_rtt_and_continue(self):
        files = Path(tempfile.mkdtemp())
        elf = FakeElf(0x20092060, [SRAM_CODE])
        script = deluge_jlink.gdb_script(elf, [], "0x20200000", files)
        load = probe_load.jlink_commands(probe_load.plan(elf), files)
        self.assertEqual(script[: len(load)], load)
        self.assertEqual(
            script[-2:], ["monitor exec SetRTTAddr 0x20200000", "continue"]
        )
        self.assertNotIn("load", script)

    def test_a_paint_is_staged_and_listed(self):
        files = Path(tempfile.mkdtemp())
        elf = FakeElf(0x20092060, [SRAM_CODE])
        paint = probe_load.parse_paint("0x20200000:8:0x57ACC0DE")
        script = deluge_jlink.gdb_script(elf, [paint], "0x20200000", files)
        self.assertTrue(any(c.endswith("binary 0x4ff00000") for c in script))

    def test_paint_parses_from_the_command_line(self):
        args = deluge_jlink.build_parser().parse_args(
            ["x.elf", "--paint", "0x20200000:16:0x57ACC0DE"]
        )
        self.assertEqual(args.paint, [probe_load.Paint(0x20200000, 16, 0x57ACC0DE)])


class PreflightTests(unittest.TestCase):
    def run_preflight(self, *transcripts):
        sessions = []
        queue = list(transcripts)

        def run_gdb(cmds):
            sessions.append(cmds)
            return queue.pop(0)

        try:
            deluge_jlink.preflight_load(run_gdb)
            return sessions, None
        except deluge_jlink.TargetError as e:
            return sessions, e

    def test_clear_pins_and_readable_flash_go_without_a_write(self):
        sessions, err = self.run_preflight(read_lines(0, 0xE59FF018))
        self.assertIsNone(err)
        self.assertEqual(len(sessions), 1)
        self.assertFalse(
            any(c.startswith("set *") and "LOCK" in c for c in sessions[0])
        )

    def test_set_pins_are_cleared_and_the_reads_repeated(self):
        sessions, err = self.run_preflight(
            read_lines(TRCMUX_SEL, 0xFFFFFFFF), read_lines(0, 0xE59FF018)
        )
        self.assertIsNone(err)
        self.assertEqual(len(sessions), 2)
        for c in probe_load.clear_trcmux_jlink():
            self.assertIn(c, sessions[1])

    def test_pins_that_stay_set_are_refused_with_the_reason(self):
        _, err = self.run_preflight(
            read_lines(TRCMUX_SEL, 0xFFFFFFFF), read_lines(TRCMUX_SEL, 0xFFFFFFFF)
        )
        self.assertEqual((err.code, err.kind), (3, "probe-error"))
        self.assertIn("power-cycle", str(err))

    def test_a_blank_flash_is_refused(self):
        _, err = self.run_preflight(read_lines(0, 0xFFFFFFFF))
        self.assertIn("blank or unreadable", str(err))


class HoldTimeoutTests(unittest.TestCase):
    TRANSCRIPT = (
        ["deluge-probe-load: the loader never held"]
        + reads(pc=0xFFFF0004, cpsr=0x1DB)
        + [f"deluge-probe-load: {ICEREG_JTTRCSEL:#x} = {TRCMUX_SEL:#x}"]
        + [
            f"deluge-probe-load: {probe_load.XIP_BASE + 4 * i:#x} = 0xffffffff"
            for i in range(4)
        ]
        + [
            f"deluge-probe-load: {probe_load.MAILBOX + probe_load.MIRROR:#x} = 0x444c4850"
        ]
    )

    def test_the_transcript_is_diagnosed_not_reported_as_a_bare_timeout(self):
        text = deluge_jlink.diagnose_never_held(self.TRANSCRIPT)
        self.assertIn("UND mode", text)
        self.assertIn("reads all 0xFF", text)
        self.assertIn("TRCMUX_SEL set", text)
        self.assertIn("PHLD", text)
        self.assertIn("power-cycle", text)

    def test_a_transcript_without_the_marker_has_no_diagnosis(self):
        self.assertIsNone(
            deluge_jlink.diagnose_never_held(["deluge-probe-load: launch requested"])
        )


if __name__ == "__main__":
    unittest.main()
