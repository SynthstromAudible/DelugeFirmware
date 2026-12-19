# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""deluge_events: the decoding link and the ELF check: `python3 -m unittest test_deluge_events` (from tools/).

Gate deluge-events-link:
    an image whose ELF carries the build-id note is read through its decoder and any other as raw text; the link gives
    back the decoder's output, times out as a quiet socket does, forwards sends to the socket, and keeps its decoder
    when a dropped connection is reattached
"""

import subprocess
import sys
import time
import unittest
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


class FakeSocket:
    def __init__(self, chunks):
        self.chunks = list(chunks)
        self.sent = []
        self.closed = False

    def recv(self, _n):
        if not self.chunks:
            raise TimeoutError
        return self.chunks.pop(0)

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
        link = self.link([])
        link.sendall(b"S\n")
        link.settimeout(1.0)
        self.assertEqual(link.sock.sent, [b"S\n"])

    def test_reattach_keeps_the_decoder(self):
        link = self.link([])
        link.reattach(FakeSocket([b"more\n"]))
        self.assertEqual(recv_within(link), b"MORE\n")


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


if __name__ == "__main__":
    unittest.main()
