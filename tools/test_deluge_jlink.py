#!/usr/bin/env python3
"""Tests for deluge_jlink.py: `python3 -m unittest test_deluge_jlink` (from tools/).

Gate deluge-jlink:
    deluge_jlink loads through the app-loader's menu (probe_load's sequence) and nothing else: no gdb `load`, no
    write to SDRAM or SRAM except through the mirror after the loader holds, and a paint is a staged write; the
    core is resumed after the launch request; trace pins that hold the flash are cleared or refused before the
    reset in the same gdb session, a missing read is an error and never a go, a loader that never holds is diagnosed
    from gdb's transcript, and a refused launch names the loader's code; the default gdb is a path that exists
    whenever one is on PATH
"""

import contextlib
import io
import json
import os
import shutil
import socket
import subprocess
import tempfile
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import deluge_events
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


class DefaultGdbTests(unittest.TestCase):
    @unittest.skipUnless(
        any(shutil.which(g) for g in ("arm-none-eabi-gdb", "gdb-multiarch", "gdb")),
        "no gdb on PATH",
    )
    def test_the_default_gdb_is_a_path_that_exists(self):
        # The session refuses a gdb whose file does not exist, so a bare name found on PATH would be refused.
        self.assertTrue(os.path.isabs(deluge_jlink.DEFAULT_GDB))
        self.assertTrue(os.path.exists(deluge_jlink.DEFAULT_GDB))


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

    def test_a_load_gives_gdb_no_symbols(self):
        # The loader runs from SRAM the image also links to: the image's debug info would unwind the loader's
        # frames wrongly, and gdb re-unwinds after every write.
        argv = deluge_jlink.gdb_argv("gdb", "load.gdb", "x.elf", load=True)
        self.assertEqual(argv, ["gdb", "-q", "-x", "load.gdb"])

    def test_an_attach_without_a_load_gives_gdb_the_running_image_s_symbols(self):
        argv = deluge_jlink.gdb_argv("gdb", "load.gdb", "x.elf", load=False)
        self.assertEqual(argv, ["gdb", "-q", "-x", "load.gdb", "x.elf"])


class LoadErrorTests(unittest.TestCase):
    """A session that never printed the launching line ends in a probe-error that says why, from its transcript."""

    PREFLIGHT_OK = read_lines(0, 0xE59FF018)

    def error(self, lines):
        err = deluge_jlink.load_error(lines)
        self.assertEqual((err.code, err.kind), (3, "probe-error"))
        return str(err)

    def test_the_preflight_runs_in_the_load_s_own_session(self):
        files = Path(tempfile.mkdtemp())
        script = deluge_jlink.gdb_script(
            FakeElf(0x20092060, [SRAM_CODE]), [], "0x20200000", files
        )
        pre = probe_load.preflight_jlink()
        self.assertEqual(script[: len(pre)], pre)
        self.assertFalse(hasattr(deluge_jlink, "run_gdb_batch"))

    def test_preflight_reads_that_failed_are_an_error_not_a_go(self):
        text = self.error(
            [
                f"deluge-probe-load: {ICEREG_JTTRCSEL:#x} = 0x0",
                "Cannot access memory at address 0x18000000",
            ]
        )
        self.assertIn("preflight reads failed", text)
        self.assertIn("Cannot access memory", text)

    def test_pins_that_stay_set_are_refused_with_the_reason(self):
        lines = (
            read_lines(TRCMUX_SEL, 0xFFFFFFFF)
            + [probe_load.PINS_CLEARED_MARKER]
            + read_lines(TRCMUX_SEL, 0xFFFFFFFF)
            + [probe_load.PREFLIGHT_REFUSED_MARKER]
        )
        self.assertIn("power-cycle", self.error(lines))

    def test_a_blank_flash_is_refused(self):
        lines = read_lines(0, 0xFFFFFFFF) + [probe_load.PREFLIGHT_REFUSED_MARKER]
        self.assertIn("blank or unreadable", self.error(lines))

    def test_a_refused_launch_names_the_loader_s_code(self):
        lines = self.PREFLIGHT_OK + [
            probe_load.LAUNCH_REQUESTED_MARKER,
            "deluge-probe-load: refused = 33",
        ]
        text = self.error(lines)
        self.assertIn("CODE 33", text)
        self.assertIn("descriptor", text)


class HoldTimeoutTests(unittest.TestCase):
    TRANSCRIPT = (
        read_lines(0, 0xE59FF018)
        + ["deluge-probe-load: the loader never held"]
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
        text = str(deluge_jlink.load_error(self.TRANSCRIPT))
        self.assertIn("UND mode", text)
        self.assertIn("reads all 0xFF", text)
        self.assertIn("TRCMUX_SEL set", text)
        self.assertIn("PHLD", text)
        self.assertIn("power-cycle", text)

    def test_a_diagnosis_whose_reads_failed_says_not_read(self):
        text = str(
            deluge_jlink.load_error(
                read_lines(0, 0xE59FF018) + ["deluge-probe-load: the loader never held"]
            )
        )
        self.assertIn("core state not read", text)
        self.assertIn("TRCMUX_SEL not read", text)


class JLinkScriptDefaultTests(unittest.TestCase):
    def test_deluge_jlinkscript_wins(self):
        self.assertEqual(
            deluge_jlink.default_jlinkscript(
                {"DELUGE_JLINKSCRIPT": "/x/a.JLinkScript"}
            ),
            "/x/a.JLinkScript",
        )

    def test_else_a_deluge_sdk_clone_beside_this_checkout(self):
        repo = Path(deluge_jlink.REPO)
        self.assertEqual(
            Path(deluge_jlink.default_jlinkscript({})),
            repo.parent / "deluge-sdk" / "rza1_debug.JLinkScript",
        )


class RttPortTests(unittest.TestCase):
    def test_deluge_rtt_port_sets_the_default(self):
        self.assertEqual(
            deluge_jlink.default_rtt_port({"DELUGE_RTT_PORT": "19121"}), 19121
        )

    def test_else_the_segger_default(self):
        self.assertEqual(deluge_jlink.default_rtt_port({}), 19021)

    def test_rtt_port_parses_from_the_command_line(self):
        args = deluge_jlink.build_parser().parse_args(["x.elf", "--rtt-port", "19121"])
        self.assertEqual(args.rtt_port, 19121)

    def test_without_it_the_variable_or_the_default_is_used(self):
        args = deluge_jlink.build_parser().parse_args(["x.elf"])
        self.assertIsNone(args.rtt_port)
        self.assertEqual(
            deluge_jlink.resolve_rtt_port(args.rtt_port, {"DELUGE_RTT_PORT": "19500"}),
            19500,
        )
        self.assertEqual(deluge_jlink.resolve_rtt_port(args.rtt_port, {}), 19021)

    def test_the_flag_wins_over_the_variable(self):
        self.assertEqual(
            deluge_jlink.resolve_rtt_port(19121, {"DELUGE_RTT_PORT": "19500"}), 19121
        )

    def test_a_deluge_rtt_port_that_is_no_number_is_refused_with_its_name(self):
        with self.assertRaises(SystemExit) as caught:
            deluge_jlink.default_rtt_port({"DELUGE_RTT_PORT": "nineteen"})
        self.assertIn("DELUGE_RTT_PORT", str(caught.exception.code))
        self.assertIn("nineteen", str(caught.exception.code))

    def test_a_gdb_port_another_program_listens_on_is_refused(self):
        with socket.socket() as other:
            other.bind(("127.0.0.1", 0))
            other.listen(1)
            port = other.getsockname()[1]
            with self.assertRaises(deluge_jlink.TargetError) as caught:
                deluge_jlink.require_free_gdb_port(port)
        self.assertEqual(caught.exception.kind, "probe-error")
        self.assertIn(str(port), str(caught.exception))
        self.assertIn("GDB", str(caught.exception))

    def test_a_port_another_program_listens_on_is_refused_with_the_way_out(self):
        with socket.socket() as other:
            other.bind(("127.0.0.1", 0))
            other.listen(1)
            port = other.getsockname()[1]
            with self.assertRaises(deluge_jlink.TargetError) as caught:
                deluge_jlink.require_free_rtt_port(port)
        self.assertEqual(caught.exception.kind, "probe-error")
        self.assertIn(str(port), str(caught.exception))
        self.assertIn("--rtt-port", str(caught.exception))
        self.assertIn("DELUGE_RTT_PORT", str(caught.exception))

    def test_a_free_port_passes(self):
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        deluge_jlink.require_free_rtt_port(port)


class FakeSocket:
    """A socket that gives its chunks in turn, then b"" (a dropped connection)."""

    def __init__(self, chunks):
        self.chunks = list(chunks)
        self.closed = False
        self.sent = []

    def recv(self, _n):
        return self.chunks.pop(0) if self.chunks else b""

    def sendall(self, data):
        self.sent.append(data)

    def close(self):
        self.closed = True


class FakeDecodingLink(deluge_events.DecodingLink):
    """A DecodingLink without the decoder, in JSON mode: JSON lines (an object or an array) pass through, and any other
    line comes back upper-cased as a text event. It saves the bytes raw and records reattaches."""

    def __init__(self, sock, elf, save, json=True):
        self.sock, self.elf, self.save, self.json, self.reattached, self.closed = (
            sock,
            elf,
            save,
            json,
            [],
            False,
        )

    def recv(self, n):
        raw = self.sock.recv(n)
        if self.save:
            self.save.write(raw)
        if raw[:1] in (b"{", b"["):
            return raw
        lines = raw.decode().upper().splitlines()
        return "".join(
            json.dumps({"t": 0.0, "kind": "text", "text": t, "display": t}) + "\n"
            for t in lines
        ).encode()

    def reattach(self, sock):
        self.reattached.append(sock)
        self.sock = sock

    # What the decoder still had to say when the capture stopped: given once, by finish()
    tail = b""

    def finish(self):
        tail, self.tail = self.tail, b""
        return tail

    def close(self):
        self.closed = True


class RunDecodesTests(unittest.TestCase):
    def run_with(self, sockets, *extra, decoding=True):
        """deluge_jlink.run over `sockets`; with `decoding` False the image writes text, read as it comes."""
        target = SimpleNamespace(
            rtt_port=1, deadline=time.time() + 10, close=lambda: None
        )
        made = []

        def open_link(sock, elf, nm, save=None, json=False):
            if not decoding:
                return sock
            made.append(FakeDecodingLink(sock, elf, save, json))
            return made[-1]

        def connect():
            if not sockets:
                raise ConnectionRefusedError("no more connections")
            return sockets.pop(0)

        until = [] if "--until-event" in extra else ["--until", "^PARKED"]
        args = deluge_jlink.build_parser().parse_args(
            ["x.elf", *until, "--json", "--quiet", *extra]
        )
        out = io.StringIO()
        with (
            mock.patch.object(deluge_jlink, "start_target", lambda *a: target),
            mock.patch.object(
                deluge_jlink.socket, "create_connection", lambda *a, **k: connect()
            ),
            mock.patch.object(deluge_events, "open_link", open_link),
            mock.patch.object(deluge_jlink.time, "sleep", lambda s: None),
            contextlib.redirect_stdout(out),
        ):
            code = deluge_jlink.run(args)
        return code, json.loads(out.getvalue()), made

    def test_a_decoder_that_fails_to_build_never_touches_the_probe(self):
        args = deluge_jlink.build_parser().parse_args(["x.elf", "--json", "--quiet"])
        failed = subprocess.CalledProcessError(101, ["cargo", "build"])
        with (
            mock.patch.object(deluge_events, "streams_events", lambda *a: True),
            mock.patch.object(deluge_events, "binary", mock.Mock(side_effect=failed)),
            mock.patch.object(deluge_jlink, "start_target") as start,
            contextlib.redirect_stdout(io.StringIO()) as out,
        ):
            code = deluge_jlink.run(args)
        self.assertEqual(code, 4)
        start.assert_not_called()
        self.assertIn("event decoder", json.loads(out.getvalue())["error"])

    def test_a_decoder_that_fails_after_the_load_still_closes_the_target(self):
        closed = []
        target = SimpleNamespace(
            rtt_port=1, deadline=time.time() + 10, close=lambda: closed.append(True)
        )
        args = deluge_jlink.build_parser().parse_args(["x.elf", "--json", "--quiet"])
        broken = mock.Mock(
            side_effect=subprocess.CalledProcessError(1, ["deluge-events"])
        )
        with (
            mock.patch.object(deluge_jlink, "start_target", lambda *a: target),
            mock.patch.object(
                deluge_jlink.socket, "create_connection", lambda *a, **k: FakeSocket([])
            ),
            mock.patch.object(deluge_events, "open_link", broken),
            contextlib.redirect_stdout(io.StringIO()),
        ):
            code = deluge_jlink.run(args)
        self.assertEqual(code, 3)
        self.assertEqual(closed, [True])

    def test_the_lines_come_through_the_decoder(self):
        code, res, made = self.run_with([FakeSocket([b"boot\nparked\n"])])
        self.assertEqual(code, 0)
        self.assertEqual(res["rtt"], ["BOOT", "PARKED"])
        self.assertTrue(made[0].closed)

    def test_a_capture_that_stops_takes_the_decoders_last_output(self):
        FakeDecodingLink.tail = (
            json.dumps(
                {"t": 0.0, "kind": "text", "text": "PARKED", "display": "PARKED"}
            )
            + "\n"
        ).encode()
        self.addCleanup(setattr, FakeDecodingLink, "tail", b"")
        code, res, _made = self.run_with([FakeSocket([b"boot\n", b""])])
        self.assertEqual((code, res["rtt"]), (0, ["BOOT", "PARKED"]))

    def test_a_dropped_connection_reattaches_the_same_decoder(self):
        second = FakeSocket([b"parked\n"])
        code, res, made = self.run_with([FakeSocket([b"boot\n"]), second])
        self.assertEqual(code, 0)
        self.assertEqual(len(made), 1)
        self.assertEqual(made[0].reattached, [second])
        self.assertEqual(res["rtt"], ["BOOT", "PARKED"])

    def test_save_stream_keeps_the_raw_bytes_across_a_reconnect(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "stream.bin"
            self.run_with(
                [FakeSocket([b"boot\n"]), FakeSocket([b"parked\n"])],
                "--save-stream",
                str(path),
            )
            self.assertEqual(path.read_bytes(), b"boot\nparked\n")

    @staticmethod
    def events(*objs):
        return FakeSocket(["".join(json.dumps(o) + "\n" for o in objs).encode()])

    def test_a_drain_announcement_is_warned_about(self):
        drain = {
            "t": 0.1,
            "kind": "log",
            "event": "EVENTS-DRAIN",
            "fields": {"on": True},
            "display": "EVENTS-DRAIN on=true",
        }
        _, res, _ = self.run_with([self.events(drain)])
        self.assertTrue(
            any("MIDI debug cable" in line for line in res["probe_log"]),
            res["probe_log"],
        )

    def test_the_link_is_opened_for_json_events(self):
        _, _, made = self.run_with([FakeSocket([b"parked\n"])])
        self.assertTrue(made[0].json)

    def test_an_event_ends_the_run_and_the_result_keeps_every_event(self):
        done = {
            "t": 1.0,
            "kind": "log",
            "event": "BENCH-DONE",
            "fields": {"cases": 3},
            "display": "BENCH-DONE cases=3",
        }
        boot = {"t": 0.5, "kind": "text", "text": "boot", "display": "boot"}
        code, res, _ = self.run_with(
            [self.events(boot, done)], "--until-event", "BENCH-DONE"
        )
        self.assertEqual((code, res["exit"]), (0, "event"))
        self.assertEqual(res["matched"], "BENCH-DONE")
        self.assertEqual(res["matched_line"], "BENCH-DONE cases=3")
        self.assertEqual(res["events"], [boot, done])
        self.assertEqual(res["rtt"], ["boot", "BENCH-DONE cases=3"])

    def test_a_panic_event_fails_the_run(self):
        panic = {"t": 1.0, "kind": "panic", "text": "boom", "display": "PANIC: boom"}
        code, res, _ = self.run_with(
            [self.events(panic)],
            "--until-event",
            "BENCH-DONE",
            "--fail-on-event",
            "panic",
        )
        self.assertEqual((code, res["exit"], res["matched"]), (1, "fail", "panic"))

    def test_an_event_that_never_comes_is_a_timeout(self):
        other = {"t": 1.0, "kind": "log", "event": "MEM", "display": "MEM"}
        code, res, _ = self.run_with(
            [self.events(other)], "--until-event", "BENCH-DONE"
        )
        self.assertEqual((code, res["exit"]), (2, "timeout"))

    def test_a_line_that_is_json_but_no_object_is_a_text_event(self):
        _, res, _ = self.run_with([FakeSocket([b"[1, 2]\n"])])
        self.assertEqual(
            res["events"], [{"kind": "text", "text": "[1, 2]", "display": "[1, 2]"}]
        )

    def test_a_text_image_s_lines_are_text_events_and_a_split_character_comes_whole(
        self,
    ):
        code, res, _ = self.run_with(
            [FakeSocket([b"caf\xc3", b"\xa9\n"])],
            "--until-event",
            "BENCH-DONE",
            decoding=False,
        )
        self.assertEqual(
            res["events"], [{"kind": "text", "text": "café", "display": "café"}]
        )
        self.assertEqual((code, res["exit"]), (2, "timeout"))
        self.assertTrue(
            any("see no events" in line for line in res["probe_log"]), res["probe_log"]
        )

    def test_levels_are_sent_once_the_stream_runs_and_their_answers_kept(self):
        boot = {"t": 0.0, "kind": "text", "text": "boot", "display": "boot"}
        answer = {
            "t": 0.1,
            "kind": "rust-log",
            "event": "CHANNEL-LEVEL",
            "text": "CHANNEL-LEVEL hash=01ca9a66 level=3 records=2",
            "display": "CHANNEL-LEVEL hash=01ca9a66 level=3 records=2",
        }
        line = lambda o: (json.dumps(o) + "\n").encode()
        sock = FakeSocket([line(boot), line(answer)])
        _, res, _ = self.run_with(
            [sock], "--level", "storage=warn", "--level", "rust=info"
        )
        self.assertEqual(sock.sent[0], b"L 01ca9a66 3\n")
        self.assertEqual(res["levels"], {"storage": 2, "rust": None})

    def test_a_level_that_is_no_level_is_refused(self):
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            deluge_jlink.build_parser().parse_args(["x.elf", "--level", "storage=loud"])

    def test_the_events_are_saved_as_jsonl(self):
        mem = {"t": 1.0, "kind": "log", "event": "MEM", "display": "MEM"}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "run.events.jsonl"
            _, res, _ = self.run_with(
                [self.events(mem)], "--until-event", "MEM", "--save-events", str(path)
            )
            self.assertEqual(deluge_events.read_events(path), res["events"])
            self.assertEqual(res["events"], [mem])


if __name__ == "__main__":
    unittest.main()
