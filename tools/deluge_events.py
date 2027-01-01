# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The device's event stream for the tools: the `deluge-events` decoder (deluge-sdk's `deluge-events-tool`, built
through tools/deluge-events on first use), and a socket-like link that turns an RTT event stream into lines: the
decoder's text, or with `json` its JSON events, one object per line. A tool finds an event by its name (`event_name`): a site's or a Rust log message's first word, the
decoder's `event` key. Captures of events are JSONL (`read_events`, `write_events`).

The decoder is $DELUGE_EVENTS when set; otherwise cargo builds it into build/cargo-harness (a no-op when fresh).
"""

from __future__ import annotations

import contextlib
import json
import os
import queue
import subprocess
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TARGET_DIR = ROOT / "build" / "cargo-harness"
# How long recv waits for the decoder's output after feeding it bytes.
DECODE_WAIT_S = 0.05
# How long finish() waits for the decoder to say the rest and end, once its input is closed.
FINISH_WAIT_S = 5.0


def binary() -> Path:
    """The deluge-events executable."""
    override = os.environ.get("DELUGE_EVENTS")
    if override:
        return Path(override)
    subprocess.run(
        [
            "cargo",
            "build",
            "--quiet",
            "--release",
            "-p",
            "deluge-events-cli",
            "--target-dir",
            str(TARGET_DIR),
        ],
        cwd=ROOT,
        check=True,
    )
    return TARGET_DIR / "release" / "deluge-events"


def channel_hash(name: str) -> int:
    """FNV-1a (32-bit) of a channel's name, as the device's channel records carry it."""
    h = 0x811C9DC5
    for b in name.encode():
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


# The runtime levels, by the code a level command carries.
LEVELS = ("trace", "debug", "info", "warn", "error", "off")


def level_line(name: str, level: str) -> bytes:
    """The RTT down line that sets channel @p name to @p level on the device: `L <hash, hex> <level code>`."""
    if level not in LEVELS:
        raise ValueError(f"no level {level!r}: one of {', '.join(LEVELS)}")
    return b"L %08x %d\n" % (channel_hash(name), LEVELS.index(level))


def level_answer(event: dict) -> tuple[int, int] | None:
    """The hash and the record count of a CHANNEL-LEVEL answer; None for any other event."""
    if event_name(event) != "CHANNEL-LEVEL":
        return None
    words = dict(w.split("=", 1) for w in event.get("text", "").split()[1:] if "=" in w)
    try:
        return int(words["hash"], 16), int(words["records"])
    except (KeyError, ValueError):
        return None


def event_name(event: dict) -> str | None:
    """The name a tool finds @p event by: a site's or a Rust message's first word (the decoder's `event`), or
    `panic` for a panic."""
    if event.get("kind") == "panic":
        return "panic"
    return event.get("event")


def read_events(path) -> list[dict]:
    """The events a JSONL capture holds, one object per line; ValueError, naming the line, for any other line (a text
    capture from an image without the event stream, a capture cut off mid-line)."""
    events = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for number, line in enumerate(f, start=1):
            if not line.strip():
                continue
            try:
                event = json.loads(line)
            except ValueError:
                event = None
            if isinstance(event, dict):
                events.append(event)
                continue
            raise ValueError(f"{path}, line {number}: not a JSON event")
    return events


def lost(events) -> list[str]:
    """What the stream lost, one line per drop or resync: the device's ring was full, or the decoder skipped bytes it
    could not frame. A capture that lost any can be missing any event."""
    found = []
    for event in events:
        if event.get("kind") == "drop":
            found.append(
                f"the device dropped {event.get('count')} event(s) at {event.get('t')} s"
            )
        elif event.get("kind") == "resync":
            found.append(
                f"the decoder skipped {event.get('bytes')} unframed byte(s) at {event.get('t')} s"
            )
    return found


def write_events(path, events) -> None:
    """@p events as JSONL, one object per line."""
    with open(path, "w", encoding="utf-8") as f:
        f.writelines(json.dumps(e, separators=(",", ":")) + "\n" for e in events)


def streams_events(elf, nm: str = "llvm-nm") -> bool:
    """Whether @p elf writes an event stream: it carries the build-id note the heartbeat sends."""
    # An nm that cannot read the file lists nothing, and the image is read as text.
    out = subprocess.run(
        [nm, str(elf)], capture_output=True, text=True, check=False
    ).stdout
    return any(
        line.split()[-1:] == ["__deluge_build_id_note"] for line in out.splitlines()
    )


# J-Link's GDB server opens each connection to its RTT port with lines of its own: itself, the probe, its process.
BANNER_LINES = (b"SEGGER J-", b"Process: ")


class StripBanner:
    """A J-Link RTT socket without the banner lines its server sends before the channel's bytes on each connection."""

    def __init__(self, sock):
        self.sock = sock
        # The bytes held while they may still be a banner line; None once the channel's bytes have begun.
        self.head: bytes | None = b""

    def _maybe_banner(self) -> bool:
        return any(p.startswith(self.head[: len(p)]) for p in BANNER_LINES)

    def recv(self, n: int) -> bytes:
        if self.head is None:
            return self.sock.recv(n)
        while True:
            data = self.sock.recv(n)
            if not data:
                # Closed: a partial banner line is the server's, not the channel's.
                head = b"" if self._maybe_banner() else self.head
                self.head = None
                return head
            self.head += data
            # A head with a newline that may be a banner line starts with a whole one.
            while self.head and self._maybe_banner() and b"\n" in self.head:
                self.head = self.head[self.head.index(b"\n") + 1 :]
            if self.head and not self._maybe_banner():
                head, self.head = self.head, None
                return head

    def __getattr__(self, name):
        return getattr(self.sock, name)


class DecodingLink:
    """A socket-like link whose recv gives the decoded event stream the socket carries: text lines, or with `json`
    one JSON event per line."""

    def __init__(
        self, sock, elf, argv: list[str] | None = None, save=None, json: bool = False
    ):
        """@p save, a binary file, receives the stream as the decoder reads it: the channel's bytes, no banner."""
        self.sock = StripBanner(sock)
        self.save = save
        self.json = json
        self.proc = subprocess.Popen(
            argv or [str(binary()), "--elf", str(elf), *(["--json"] if json else [])],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
        )
        self.out: queue.Queue[bytes] = queue.Queue()
        self.pump = threading.Thread(target=self._pump, daemon=True)
        self.pump.start()

    def _pump(self) -> None:
        # read1: whatever the decoder has written, without waiting for a full buffer.
        while chunk := self.proc.stdout.read1(65536):
            self.out.put(chunk)

    def _take(self, wait: float = 0.0) -> bytes:
        parts = []
        try:
            parts.append(self.out.get(timeout=wait) if wait else self.out.get_nowait())
            while True:
                parts.append(self.out.get_nowait())
        except queue.Empty:
            pass
        return b"".join(parts)

    def recv(self, n: int) -> bytes:
        """Decoded text; b"" when the socket closed; TimeoutError when no whole event has arrived yet."""
        decoded = self._take()
        if decoded:
            return decoded
        raw = self.sock.recv(n)
        if not raw:
            # The socket's end: what the decoder still had to say comes first.
            return self._take(DECODE_WAIT_S)
        if self.save:
            self.save.write(raw)
            self.save.flush()
        try:
            self.proc.stdin.write(raw)
            self.proc.stdin.flush()
        except BrokenPipeError as exc:
            raise ConnectionError(
                f"deluge-events exited ({self.proc.poll()}): the stream is not decoded"
            ) from exc
        decoded = self._take(DECODE_WAIT_S)
        if decoded:
            return decoded
        raise TimeoutError("no whole event yet")

    def sendall(self, data: bytes) -> None:
        self.sock.sendall(data)

    def reattach(self, sock) -> None:
        """Read from @p sock from now on: the stream, and the decoder's state, carry on."""
        try:
            self.sock.close()
        except OSError:
            pass
        self.sock = StripBanner(sock)

    def finish(self) -> bytes:
        """All the decoder still had to say, however long it takes to say it: closes the decoder's input, so nothing
        sent after is decoded. For a capture that stops for good; a socket's end leaves the decoder be, so a
        reattach carries its state on."""
        # A decoder that has exited leaves its stdin unflushable.
        with contextlib.suppress(OSError):
            self.proc.stdin.close()
        # The pump ends at the decoder's end of output.
        self.pump.join(timeout=FINISH_WAIT_S)
        return self._take()

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass
        # A decoder that has exited leaves its stdin unflushable.
        with contextlib.suppress(OSError):
            self.proc.stdin.close()
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
        # The pump ends at the decoder's end of output.
        self.pump.join(timeout=5)
        self.proc.stdout.close()

    def __getattr__(self, name):
        return getattr(self.sock, name)


def open_link(sock, elf, nm: str = "llvm-nm", save=None, json: bool = False):
    """@p sock decoded when @p elf writes an event stream, else as it is; @p save and @p json as DecodingLink's."""
    return (
        DecodingLink(sock, elf, save=save, json=json)
        if streams_events(elf, nm)
        else sock
    )
