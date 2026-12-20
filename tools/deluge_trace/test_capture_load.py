"""capture.load_elf follows probe_load's sequence through the J-Link DLL wrapper; the trace pins are cleared last."""

import contextlib
import io
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

# A Rust log record's frame as the device writes it: length, site and time, then the message, with no newline.
PARKED_FRAME = b"\x2a\x01\x80\x01\x01BENCH-PARKED pads, LEDs and OLED off"

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import capture
import coresight
import deluge_trace
import jlink
import probe_load

BOX = probe_load.MAILBOX + probe_load.MIRROR
WDT_START = probe_load.WDT_RESET[-1]
VECTOR = 0xEA000000


class FakeLink:
    """The DLL wrapper over a modelled loader: it holds after the watchdog reset, then takes or refuses a launch."""

    def __init__(self, hold=True, refuse=None, stuck_request=False, late_refusal=None):
        self.ops = []
        self.mem = {coresight.ICEREG_JTTRCSEL: 0, probe_load.XIP_BASE: VECTOR}
        self.hold, self.refuse, self.stuck = hold, refuse, stuck_request
        self.late_refusal = late_refusal  # (code, goes before the answer) the loader gives a few polls late
        self.reset_pending = False
        self.mux_sticks = False
        self.since_request = None
        self.rtt_chunks = []

    def halt(self):
        self.ops.append(("halt",))

    def go(self):
        self.ops.append(("go",))
        if self.reset_pending:
            self.reset_pending = False
            if self.hold:
                self.mem[BOX] = probe_load.HELD
        elif self.mem.get(BOX) == probe_load.LAUNCH_REQUEST and not self.stuck:
            if self.refuse is not None:
                self.mem[BOX] = probe_load.HELD
                self.mem[BOX + probe_load.REFUSAL_CODE] = self.refuse
            else:
                self.mem[BOX] = 0
                self.since_request = 0
        elif self.since_request is not None and self.late_refusal is not None:
            self.since_request += 1
            if self.since_request == 2:
                self.mem[BOX] = probe_load.HELD
                self.mem[BOX + probe_load.REFUSAL_CODE] = self.late_refusal

    def write_u8(self, a, v):
        self.ops.append(("w8", a, v))

    def write_u16(self, a, v):
        self.ops.append(("w16", a, v))
        if (a, v) == WDT_START:
            self.reset_pending = True

    def write_u32(self, a, v):
        self.ops.append(("w32", a, v))
        if a == coresight.ICEREG_JTTRCSEL and self.mux_sticks:
            return
        self.mem[a] = v

    def read_u32(self, a):
        self.ops.append(("r32", a))
        return self.mem.get(a, 0)

    # the RTT and trace calls run() makes
    def rtt_start(self, addr):
        self.ops.append(("rtt_start", addr))

    def rtt_stop(self):
        self.ops.append(("rtt_stop",))

    def rtt_read(self):
        if not self.rtt_chunks:
            return b""
        chunk = self.rtt_chunks.pop(0)
        if isinstance(chunk, BaseException):
            raise chunk
        return chunk

    def rawtrace(self, cmd, value=None):
        return (0, 0)

    def rawtrace_read(self):
        return b""

    def exec_command(self, cmd):
        return ""

    def read_reg(self, name):
        return {"R15": 0xFFFF0004, "CPSR": 0x1DB}[name]

    def write_mem(self, a, data):
        self.ops.append(("mem", a, len(data)))


class Seg:
    def __init__(self, paddr, data):
        self.paddr, self.vaddr, self.flags, self.data = paddr, paddr, 5, data


class Image:
    entry = 0x20092060

    def segments(self):
        return [Seg(0x20092060, b"\0" * 16)]


def load(link, **kw):
    log = {}
    capture.load_elf(link, Image(), log, sleep=lambda s: None, **kw)
    return log


class LoadElfTests(unittest.TestCase):
    def test_preflight_hold_reset_wait_write_launch_then_run(self):
        link = FakeLink()
        log = load(link)
        ops = link.ops
        first = lambda op: ops.index(op)
        pre = first(("r32", coresight.ICEREG_JTTRCSEL))
        syscr = first(("w8", probe_load.SYSCR3, 0x0F))
        hold = first(("w32", BOX, probe_load.HOLD_REQUEST))
        wdt = first(("w16",) + probe_load.WDT_RESET[0])
        mem = [i for i, op in enumerate(ops) if op[0] == "mem"]
        plch = first(("w32", BOX, probe_load.LAUNCH_REQUEST))
        self.assertLess(pre, syscr)
        self.assertLess(syscr, hold)
        self.assertLess(hold, wdt)
        self.assertLess(wdt, mem[0])
        self.assertEqual(ops[mem[0]], ("mem", 0x4FD92060, 16))
        self.assertEqual(ops[mem[1]], ("mem", BOX + 4, 28))
        self.assertLess(mem[1], plch)
        self.assertEqual(ops[-1], ("go",))
        self.assertEqual(log["segments"], [["0x0FD92060", 16]])
        self.assertIn("load_seconds", log)
        self.assertIn("held_after_s", log)

    def test_a_set_trace_mux_is_cleared_before_the_reset(self):
        link = FakeLink()
        link.mem[coresight.ICEREG_JTTRCSEL] = coresight.TRCMUX_SEL
        load(link)
        self.assertEqual(link.mem[coresight.ICEREG_JTTRCSEL], 0)
        clear = link.ops.index(("w32", coresight.ICEREG_LOCKACCESS, coresight.LAR_KEY))
        self.assertLess(clear, link.ops.index(("w16",) + probe_load.WDT_RESET[0]))

    def test_pins_that_stay_set_refuse_before_any_reset(self):
        link = FakeLink()
        link.mem[coresight.ICEREG_JTTRCSEL] = coresight.TRCMUX_SEL
        link.mux_sticks = True
        with self.assertRaisesRegex(jlink.JLinkError, "power-cycle"):
            load(link)
        self.assertNotIn(("w32", BOX, probe_load.HOLD_REQUEST), link.ops)
        self.assertNotIn(("w16",) + probe_load.WDT_RESET[0], link.ops)

    def test_a_blank_flash_refuses_before_any_reset(self):
        link = FakeLink()
        link.mem[probe_load.XIP_BASE] = 0xFFFFFFFF
        with self.assertRaisesRegex(jlink.JLinkError, "blank or unreadable"):
            load(link)
        self.assertNotIn(("w8", probe_load.SYSCR3, 0x0F), link.ops)

    def test_a_loader_that_never_holds_is_diagnosed(self):
        link = FakeLink(hold=False)
        with self.assertRaisesRegex(
            jlink.JLinkError, r"did not hold.*core at 0xffff0004 in UND mode"
        ):
            load(link)
        self.assertFalse([op for op in link.ops if op[0] == "mem"])

    def test_a_refusal_names_its_code(self):
        link = FakeLink(refuse=31)
        with self.assertRaisesRegex(jlink.JLinkError, "CODE 31, the request's CRC"):
            load(link)

    def test_a_refusal_after_an_empty_word_is_still_a_refusal(self):
        link = FakeLink(late_refusal=34)
        with self.assertRaisesRegex(jlink.JLinkError, "CODE 34"):
            load(link)

    def test_a_request_the_loader_never_takes_is_said_so_after_the_whole_window(self):
        link = FakeLink(stuck_request=True)
        with self.assertRaisesRegex(jlink.JLinkError, "never took the launch request"):
            load(link)
        i = link.ops.index(("w32", BOX, probe_load.LAUNCH_REQUEST))
        self.assertEqual(link.ops[i:].count(("go",)), probe_load.LAUNCH_POLLS)

    def test_a_taken_request_ends_the_watch_after_the_settle_polls(self):
        link = FakeLink()
        load(link)
        i = link.ops.index(("w32", BOX, probe_load.LAUNCH_REQUEST))
        # the watch's polls, then the final go that leaves the app running
        self.assertEqual(link.ops[i:].count(("go",)), probe_load.LAUNCH_EMPTY_POLLS + 1)

    def test_a_failed_read_is_an_error_never_zero(self):
        link = FakeLink()

        def fail(a):
            raise jlink.JLinkError(f"ReadMemU32(0x{a:08X}): rc=-1")

        link.read_u32 = fail
        with self.assertRaisesRegex(jlink.JLinkError, "ReadMemU32"):
            load(link)

    def test_an_sdram_rtt_block_is_erased_before_the_launch_request(self):
        link = FakeLink()
        load(link, rtt_addr=0x0C100000)
        erase = link.ops.index(("mem", 0x4C100000, capture.RTT_CONTROL_BLOCK_BYTES))
        self.assertLess(erase, link.ops.index(("w32", BOX, probe_load.LAUNCH_REQUEST)))


class RunTests(unittest.TestCase):
    """run() around a stubbed load and trace path: what matters is when the pins are set and that they are cleared."""

    def run_capture(self, link, chunks, program=None):
        link.rtt_chunks = list(chunks)
        out = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, out)
        args = SimpleNamespace(
            until=[], fail_on=[], timeout=5.0, trace_id=0x10, exec=[],
            no_cycle_accurate=False, timestamps=False, branch_broadcast=False,
            funnel_ports=1,
        )  # fmt: skip
        meta, finished = {}, []
        path = coresight.TracePath(1, 2, 3, 4)
        with (
            mock.patch.object(capture, "load_elf"),
            mock.patch.object(coresight, "walk_rom", return_value=[]),
            mock.patch.object(
                coresight.TracePath, "from_components", return_value=path
            ),
            mock.patch.object(coresight, "program", program or (lambda *a, **k: {})),
            mock.patch.object(coresight, "stop"),
            mock.patch.object(capture, "dump_path", return_value={}),
            mock.patch.object(capture.time, "sleep"),
            contextlib.redirect_stderr(io.StringIO()),
        ):
            try:
                capture.run(
                    link, args, None, [(0, 4)], 0x0C100000, out, meta, {},
                    lambda *a: finished.append(a) or a[0],
                )  # fmt: skip
            finally:
                self.meta, self.finished = meta, finished
        return meta

    def pins_set(self, link):
        return [
            op for op in link.ops
            if op[0] == "w32" and op[1] == coresight.ICEREG_JTTRCSEL and op[2] & coresight.TRCMUX_SEL
        ]  # fmt: skip

    def assert_released_then_running(self, link):
        self.assertEqual(link.mem[coresight.ICEREG_JTTRCSEL] & coresight.TRCMUX_SEL, 0)
        self.assertEqual(link.ops[-1], ("go",))
        last_clear = max(
            i for i, op in enumerate(link.ops)
            if op[0] == "w32" and op[1] == coresight.ICEREG_JTTRCSEL
        )  # fmt: skip
        self.assertLess(last_clear, len(link.ops) - 1)

    def test_pins_are_set_after_the_first_line_and_cleared_at_the_end(self):
        link = FakeLink()
        self.run_capture(link, [b"hello\n", PARKED_FRAME])
        self.assertEqual(len(self.pins_set(link)), 1)
        self.assertLess(
            link.ops.index(("rtt_start", 0x0C100000)),
            link.ops.index(self.pins_set(link)[0]),
        )
        self.assertEqual(self.finished[0][:2], (0, "pattern"))
        self.assertTrue(self.meta["trace_started"])
        self.assert_released_then_running(link)

    def test_an_error_after_the_pins_are_set_still_clears_them(self):
        link = FakeLink()

        def boom(*a, **k):
            raise jlink.JLinkError("program failed")

        with self.assertRaises(jlink.JLinkError):
            self.run_capture(link, [b"hello\n"], program=boom)
        self.assert_released_then_running(link)

    def test_an_interrupt_in_the_rtt_loop_still_clears_them(self):
        link = FakeLink()
        with self.assertRaises(KeyboardInterrupt):
            self.run_capture(link, [b"hello\n", KeyboardInterrupt()])
        self.assertEqual(len(self.pins_set(link)), 1)
        self.assert_released_then_running(link)

    def test_an_until_line_first_never_sets_the_pins_and_is_not_a_capture(self):
        link = FakeLink()
        self.run_capture(link, [PARKED_FRAME])
        self.assertEqual(self.pins_set(link), [])
        self.assertEqual(self.finished[0][:2], (3, "no-trace"))
        self.assertIn("before the trace started", self.finished[0][2])
        self.assertFalse(self.meta["trace_started"])
        self.assertEqual(link.ops[-1], ("go",))

    def test_a_fail_on_line_first_keeps_its_exit_code(self):
        link = FakeLink()
        self.run_capture(link, [b"panicked at x\n"])
        self.assertEqual(self.pins_set(link), [])
        self.assertEqual(self.finished[0][:2], (1, "fail"))
        self.assertFalse(self.meta["trace_started"])


class RemoteCopyTests(unittest.TestCase):
    def test_the_probe_side_files_run_on_their_own(self):
        with tempfile.TemporaryDirectory() as tmp:
            for f in deluge_trace.probe_side_files():
                shutil.copy(f, tmp)
            done = subprocess.run(
                [sys.executable, str(Path(tmp) / "capture.py"), "--help"],
                cwd=tmp, capture_output=True, text=True, check=False,
            )  # fmt: skip
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertIn("usage", done.stdout)


class RemoteServerTests(unittest.TestCase):
    """The rig's JLinkRemoteServer keeps the probe's RTT from the DLL the capture opens on the Pi."""

    def run_remote(self, stopped):
        calls = []

        def fake_run(cmd, **kw):
            calls.append(" ".join(map(str, cmd)))
            return subprocess.CompletedProcess(cmd, 0, b"", b"")

        def fake_stop(host):
            calls.append(f"stop {host}")
            return stopped

        def fake_restart(host):
            calls.append(f"restart {host}")
            return True

        args = SimpleNamespace(
            host="pi@probe", elf=__file__, script=__file__, timeout=1.0, until=[], exec=[], speed=None,
            keep_remote=False, function=[], text=False,
        )  # fmt: skip
        with (
            mock.patch.object(deluge_trace.subprocess, "run", fake_run),
            mock.patch.object(deluge_trace.rig, "stop", fake_stop),
            mock.patch.object(deluge_trace.rig, "restart", fake_restart),
            mock.patch.object(deluge_trace, "strip_debug", lambda a, b: Path(b).write_bytes(b"")),
            contextlib.redirect_stderr(io.StringIO()) as err,
        ):  # fmt: skip
            codes = deluge_trace.run_remote(args, [], Path(tempfile.mkdtemp()))
        return codes, calls, err.getvalue()

    def test_the_server_is_stopped_before_the_capture(self):
        _, calls, _ = self.run_remote(stopped=True)
        capture_at = next(i for i, c in enumerate(calls) if "capture.py" in c)
        self.assertIn("stop pi@probe", calls[:capture_at])

    def test_the_server_is_started_again_after_the_capture(self):
        _, calls, _ = self.run_remote(stopped=True)
        capture_at = next(i for i, c in enumerate(calls) if "capture.py" in c)
        self.assertEqual(calls[-1], "restart pi@probe")
        self.assertGreater(len(calls) - 1, capture_at)

    def test_a_server_that_will_not_stop_is_a_probe_error_with_no_capture(self):
        codes, calls, err = self.run_remote(stopped=False)
        self.assertEqual(codes, (3, 3))
        self.assertFalse(any("capture.py" in c for c in calls))
        self.assertIn("JLinkRemoteServer", err)


class ReleaseTraceMuxTests(unittest.TestCase):
    def release(self, link):
        err = io.StringIO()
        capture.release_trace_pins(capture.MemBus(link), err)
        return err.getvalue()

    def test_clears_the_mux_and_says_nothing_when_the_flash_is_back(self):
        link = FakeLink()
        link.mem[coresight.ICEREG_JTTRCSEL] = coresight.TRCMUX_SEL
        self.assertEqual(self.release(link), "")
        self.assertEqual(link.mem[coresight.ICEREG_JTTRCSEL], 0)

    def test_warns_when_the_flash_still_reads_ff(self):
        link = FakeLink()
        link.mem[probe_load.XIP_BASE] = 0xFFFFFFFF
        self.assertIn(
            "power-cycle the Deluge before the next probe load", self.release(link)
        )

    def test_warns_when_the_pins_read_back_set(self):
        link = FakeLink()
        link.mux_sticks = True
        link.mem[coresight.ICEREG_JTTRCSEL] = coresight.TRCMUX_SEL
        self.assertIn("power-cycle", self.release(link))

    def test_an_error_while_clearing_is_reported_not_raised(self):
        link = FakeLink()

        def fail(a, v):
            raise jlink.JLinkError("WriteU32 failed")

        link.write_u32 = fail
        said = self.release(link)
        self.assertIn("WriteU32 failed", said)
        self.assertIn("power-cycle", said)

    def test_warns_when_the_flash_cannot_be_read(self):
        link = FakeLink()
        orig = link.read_u32

        def read(a):
            if a == probe_load.XIP_BASE:
                raise jlink.JLinkError("no")
            return orig(a)

        link.read_u32 = read
        said = self.release(link)
        self.assertIn("trace pins cleared, but the flash could not be read (no)", said)
        self.assertIn("power-cycle", said)
        self.assertNotIn("could not clear", said)


if __name__ == "__main__":
    unittest.main()
