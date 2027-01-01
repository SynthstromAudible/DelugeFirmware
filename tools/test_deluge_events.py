# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""deluge_events: the decoding link and the ELF check: `python3 -m unittest test_deluge_events` (from tools/).

Gate deluge-events-link:
    an image whose ELF carries the build-id note is read through its decoder and any other as raw text; the link gives
    back the decoder's output, times out as a quiet socket does, forwards sends to the socket, and keeps its decoder
    at a socket's end and when a dropped connection is reattached; finish() gives back all the decoder still had to
    say, however slow it is, and a capture's end and a rig session's close take it; a JSON link runs the decoder with --json, an event is named by its
    `event` key (a panic by its kind), and events round-trip through JSONL
"""

import contextlib
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

import deluge_events

# A stand-in decoder: upper-cases whatever arrives, at once.
UPPER = [
    sys.executable,
    "-u",
    "-c",
    (
        "import sys\nfor b in iter(lambda: sys.stdin.buffer.read1(4096), b''):\n"
        "    sys.stdout.buffer.write(b.upper()); sys.stdout.buffer.flush()"
    ),
]


# A stand-in decoder slower than the link's wait for it: it upper-cases each read 0.3 s after it arrives.
SLOW_UPPER = [
    sys.executable,
    "-u",
    "-c",
    (
        "import sys, time\nfor b in iter(lambda: sys.stdin.buffer.read1(4096), b''):\n"
        "    time.sleep(0.3); sys.stdout.buffer.write(b.upper()); sys.stdout.buffer.flush()"
    ),
]


# A stand-in decoder that answers between the link's two waits for it: 70 ms after each read, after the first wait
# (50 ms) and before the second ends.
LATE_UPPER = [
    sys.executable,
    "-u",
    "-c",
    (
        "import sys, time\nfor b in iter(lambda: sys.stdin.buffer.read1(4096), b''):\n"
        "    time.sleep(0.07); sys.stdout.buffer.write(b.upper()); sys.stdout.buffer.flush()"
    ),
]


class FakeSocket:
    """A socket that gives @p chunks, then times out as a quiet one does. A b"" chunk is its end, and as a real socket's
    it lasts: every recv after it reads b"" too."""

    def __init__(self, chunks):
        self.chunks = list(chunks)
        self.sent = []
        self.closed = False
        self.ended = False

    def recv(self, _n):
        if self.ended:
            return b""
        if not self.chunks:
            raise TimeoutError
        chunk = self.chunks.pop(0)
        self.ended = not chunk
        return chunk

    def sendall(self, data):
        self.sent.append(data)

    def settimeout(self, _t):
        pass

    def close(self):
        self.closed = True


def recv_within(link, seconds=10.0):
    """link.recv, retried on TimeoutError as the tools retry a quiet socket, until @p seconds pass."""
    deadline = time.monotonic() + seconds
    while True:
        try:
            return link.recv(4096)
        except TimeoutError:
            if time.monotonic() > deadline:
                raise


class DecodingLinkTest(unittest.TestCase):
    def link(self, chunks):
        link = deluge_events.DecodingLink(FakeSocket(chunks), "x.elf", argv=UPPER)
        self.addCleanup(link.close)
        return link

    def test_recv_gives_the_decoders_output(self):
        link = self.link([b"bench\n"])
        self.assertEqual(recv_within(link), b"BENCH\n")

    def test_a_quiet_socket_times_out(self):
        with self.assertRaises(TimeoutError):
            self.link([]).recv(4096)

    def test_a_closed_socket_reads_empty(self):
        self.assertEqual(self.link([b""]).recv(4096), b"")

    def test_sendall_and_other_calls_go_to_the_socket(self):
        sock = FakeSocket([])
        link = deluge_events.DecodingLink(sock, "x.elf", argv=UPPER)
        self.addCleanup(link.close)
        link.sendall(b"S\n")
        link.settimeout(1.0)
        self.assertEqual(sock.sent, [b"S\n"])

    def test_reattach_keeps_the_decoder(self):
        link = self.link([])
        link.reattach(FakeSocket([b"more\n"]))
        self.assertEqual(recv_within(link), b"MORE\n")

    def test_the_banner_of_each_connection_never_reaches_the_decoder(self):
        link = self.link([BANNER[:20], BANNER[20:] + b"one\n"])
        self.assertEqual(recv_within(link), b"ONE\n")
        link.reattach(FakeSocket([BANNER + b"two\n"]))
        self.assertEqual(recv_within(link), b"TWO\n")

    def test_a_decoder_that_exits_is_a_connection_error(self):
        link = deluge_events.DecodingLink(
            FakeSocket([b"x" * 65536] * 8), "x.elf", argv=[sys.executable, "-c", "pass"]
        )
        self.addCleanup(link.close)
        link.proc.wait()
        with self.assertRaises(ConnectionError):
            for _ in range(8):
                with contextlib.suppress(TimeoutError):
                    link.recv(65536)

    def test_finish_gives_a_slow_decoders_last_output(self):
        link = deluge_events.DecodingLink(
            FakeSocket([b"last\n", b""]), "x.elf", argv=SLOW_UPPER
        )
        self.addCleanup(link.close)
        got = b""
        while chunk := recv_within(link):
            got += chunk
        self.assertEqual(got + link.finish(), b"LAST\n")

    def test_the_sockets_end_keeps_the_decoder(self):
        # Order, not timing: a decoder slower than the link's wait for it gives its output after the socket's end is
        # reported, on a later recv. Either way nothing is lost and the reattached stream follows.
        for name, argv in (
            ("prompt", UPPER),
            ("late", LATE_UPPER),
            ("slow", SLOW_UPPER),
        ):
            with self.subTest(decoder=name):
                link = deluge_events.DecodingLink(
                    FakeSocket([b"one\n", b""]), "x.elf", argv=argv
                )
                self.addCleanup(link.close)
                got = b""
                while chunk := recv_within(link):  # up to the socket's end
                    got += chunk
                link.reattach(FakeSocket([b"two\n"]))
                while not got.endswith(b"TWO\n"):
                    got += recv_within(link)
                self.assertEqual(got, b"ONE\nTWO\n")

    def test_after_finish_there_is_nothing_more_and_close_still_closes(self):
        link = self.link([b"one\n"])
        self.assertEqual(recv_within(link), b"ONE\n")
        self.assertEqual(link.finish(), b"")
        self.assertEqual(link.finish(), b"")
        link.close()
        self.assertIsNotNone(link.proc.poll())

    def test_save_writes_the_stream_without_the_banners(self):
        with tempfile.TemporaryFile() as save:
            link = deluge_events.DecodingLink(
                FakeSocket([BANNER + b"one\n"]), "x.elf", argv=UPPER, save=save
            )
            self.addCleanup(link.close)
            recv_within(link)
            link.reattach(FakeSocket([BANNER, b"two\n"]))
            recv_within(link)
            save.seek(0)
            self.assertEqual(save.read(), b"one\ntwo\n")


# What J-Link's GDB server sends first on each connection to its RTT port.
BANNER = (
    b"SEGGER J-Link V10.10 - Real time terminal output\r\n"
    b"SEGGER J-Trace Pro V3.0, SN=933001354\r\n"
    b"Process: JLinkGDBServerCLExe\r\n"
)


class StripBannerTest(unittest.TestCase):
    def read(self, chunks):
        sock = deluge_events.StripBanner(FakeSocket(chunks))
        out = []
        while True:
            try:
                data = sock.recv(4096)
            except TimeoutError:
                return b"".join(out)
            if not data:
                return b"".join(out)
            out.append(data)

    def test_the_banner_is_dropped_however_it_is_split(self):
        stream = b"\x2c\x00\x93frame"
        whole = BANNER + stream
        for cut in range(1, len(whole)):
            with self.subTest(cut=cut):
                self.assertEqual(self.read([whole[:cut], whole[cut:]]), stream)

    def test_a_first_frame_whose_length_is_a_banner_letter_is_kept(self):
        for first in (b"S\x10\x00", b"P\x14\x01", b"SE\x00"):
            with self.subTest(first=first):
                self.assertEqual(self.read([first, b"rest"]), first + b"rest")

    def test_a_stream_with_no_banner_is_untouched(self):
        self.assertEqual(self.read([b"S", b"tream\n"]), b"Stream\n")

    def test_a_banner_line_after_the_stream_has_begun_is_data(self):
        self.assertEqual(self.read([b"\x05x", BANNER]), b"\x05x" + BANNER)

    def test_a_connection_closed_inside_the_banner_reads_empty(self):
        self.assertEqual(self.read([BANNER[:10], b""]), b"")


class StreamsEventsTest(unittest.TestCase):
    def nm(self, text):
        return mock.patch.object(
            deluge_events.subprocess,
            "run",
            return_value=subprocess.CompletedProcess([], 0, text, ""),
        )

    def test_an_image_with_the_build_id_note_streams_events(self):
        with self.nm("20030000 r __deluge_build_id_note\n20000000 T main\n"):
            self.assertTrue(deluge_events.streams_events("a.elf"))

    def test_an_image_without_it_writes_text(self):
        with self.nm("20000000 T main\n"):
            self.assertFalse(deluge_events.streams_events("a.elf"))

    def test_open_link_wraps_only_event_images(self):
        sock = FakeSocket([])
        with mock.patch.object(deluge_events, "streams_events", return_value=False):
            self.assertIs(deluge_events.open_link(sock, "a.elf", "nm"), sock)


class ChannelHashTest(unittest.TestCase):
    def test_the_hash_is_fnv1a_32_as_the_device_computes_it(self):
        for name, want in [
            ("", 0x811C9DC5),
            ("a", 0xE40C292C),
            ("rust", 0x1D3FBDE7),
            ("storage", 0x01CA9A66),
            ("memory", 0x84E9F1AE),
            ("stream_bench", 0xDE8A396C),
        ]:
            self.assertEqual(deluge_events.channel_hash(name), want, name)


class LevelLineTest(unittest.TestCase):
    def test_a_level_line_names_the_channel_by_hash(self):
        self.assertEqual(deluge_events.level_line("storage", "warn"), b"L 01ca9a66 3\n")
        self.assertEqual(deluge_events.level_line("rust", "off"), b"L 1d3fbde7 5\n")

    def test_an_unknown_level_is_refused(self):
        with self.assertRaises(ValueError):
            deluge_events.level_line("storage", "loud")

    def test_a_level_answer_gives_its_hash_and_records(self):
        answer = {
            "kind": "rust-log",
            "event": "CHANNEL-LEVEL",
            "text": "CHANNEL-LEVEL hash=01ca9a66 level=3 records=2",
        }
        self.assertEqual(deluge_events.level_answer(answer), (0x01CA9A66, 2))
        self.assertIsNone(deluge_events.level_answer({"kind": "log", "event": "MEM"}))


class EventsTest(unittest.TestCase):
    def test_a_log_event_is_named_by_its_event_key_and_a_panic_by_its_kind(self):
        self.assertEqual(
            deluge_events.event_name({"kind": "log", "event": "MEM"}), "MEM"
        )
        self.assertEqual(
            deluge_events.event_name({"kind": "panic", "text": "x"}), "panic"
        )
        self.assertIsNone(deluge_events.event_name({"kind": "text", "text": "@R 1"}))

    def test_events_round_trip_through_jsonl(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "run.events.jsonl"
            events = [
                {"kind": "log", "event": "MEM", "fields": {"sram": 1}},
                {"kind": "text", "text": "x"},
            ]
            deluge_events.write_events(path, events)
            self.assertEqual(deluge_events.read_events(path), events)

    def test_a_capture_line_that_is_no_json_event_is_refused_by_its_number(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "old.txt"
            path.write_text('{"kind": "text", "text": "x"}\nBENCH case=a n=1\n')
            with self.assertRaisesRegex(ValueError, "line 2: not a JSON event"):
                deluge_events.read_events(path)

    def test_drops_and_resyncs_are_what_the_stream_lost(self):
        events = [
            {"t": 1.5, "kind": "drop", "count": 3},
            {"t": 2.0, "kind": "log", "event": "MEM"},
            {"t": 2.5, "kind": "resync", "bytes": 7},
        ]
        self.assertEqual(
            deluge_events.lost(events),
            [
                "the device dropped 3 event(s) at 1.5 s",
                "the decoder skipped 7 unframed byte(s) at 2.5 s",
            ],
        )
        self.assertEqual(deluge_events.lost(events[1:2]), [])

    def test_a_json_link_runs_the_decoder_with_json(self):
        with (
            mock.patch.object(deluge_events.subprocess, "Popen") as popen,
            mock.patch.object(deluge_events, "binary", return_value=Path("/bin/de")),
        ):
            popen.return_value.stdout.read1.return_value = b""
            deluge_events.DecodingLink(FakeSocket([]), "x.elf", json=True)
            deluge_events.DecodingLink(FakeSocket([]), "x.elf")
        self.assertEqual(
            [c.args[0] for c in popen.call_args_list],
            [["/bin/de", "--elf", "x.elf", "--json"], ["/bin/de", "--elf", "x.elf"]],
        )


if __name__ == "__main__":
    unittest.main()
