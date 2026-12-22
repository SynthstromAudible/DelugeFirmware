#!/usr/bin/env python3
"""Reads the audio timing stats (channel `audio_timing`) from stream-bench captures.

`report CAPTURE...` prints, per stream-bench phase, the DSP load, the renders and their mean and worst time, the
fewest frames queued when a render began, how far the codec ran past the write cursor at worst, the renders it ran
past, the render task's worst wake lateness and the drive's overruns; then the USB audio streams' frames (`in` to the
host, `out` from it) and the frames lost: those sent to the host less those that came from it (loss only while a host
that follows our implicit feedback runs both streams); the USB interrupt's share of real time; how often the DMA to the
host ran dry and the fewest and most packets queued for it.
`overhead --small A --large B` fits each render's fixed cost and its cost per frame from two captures whose renders
are of two sizes (the drive renders 128 frames, so one of them comes from an image whose drive renders another size).

A capture is the JSONL events tools/stream_bench.py saves (`stream-*.events.jsonl`), from an image at the trace floor
with `audio_timing` at trace. The device's stats (src/platform/device/src/audio/device.rs) are reported and reset at
each phase's STREAM-BENCH-PHASE-START and at its end, before its STREAM-BENCH-PHASE: a phase's are the stat events
between the two. A stat keeps a count, min, max and sum, so what needs more went with the old per-interval line: the
render-time and render-size histograms, the time-against-size fit's sums and the worst render's size.
"""

from __future__ import annotations

import argparse
import sys
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import deluge_events

SAMPLE_RATE = 44_100
CHANNEL = "audio_timing"


@dataclass
class Stat:
    """A stat's samples over a phase: several reports' added together."""

    count: int = 0
    min: int | None = None
    max: int = 0
    sum: int = 0

    def add(self, f: dict) -> None:
        self.count += int(f["count"])
        self.min = int(f["min"]) if self.min is None else min(self.min, int(f["min"]))
        self.max = max(self.max, int(f["max"]))
        self.sum += int(f["sum"])


@dataclass
class UsbStream:
    packets: int = 0
    frames: int = 0
    stops: int = 0
    # The fewest and most packets queued ahead of the DMA when one was added; None when none was.
    ahead: tuple[int, int] | None = None


@dataclass
class Phase:
    renders: int = 0
    frames: int = 0
    us: int = 0
    max_us: int = 0
    min_queued: int | None = None
    # The most frames the codec played past what was queued when a render began.
    max_late_frames: int = 0
    overruns: int = 0
    max_wake_late_us: int = 0
    drive_overruns: int = 0
    # None when the phase reported no USB stats.
    usb_in: UsbStream | None = None
    usb_out: UsbStream | None = None
    usb_interrupt_us: int | None = None

    @classmethod
    def of(cls, stats: dict[str, Stat]) -> Phase:
        """The phase @p stats, by name, describe."""
        none = Stat()

        def get(name: str) -> Stat:
            return stats.get(name, none)

        p = cls(
            renders=get("render us").count,
            frames=get("render frames").sum,
            us=get("render us").sum,
            max_us=get("render us").max,
            min_queued=get("render queued").min,
            max_late_frames=get("render late frames").max,
            overruns=get("render overruns").sum,
            max_wake_late_us=get("wake late us").max,
            drive_overruns=get("drive overruns").sum,
        )
        if any(name.startswith("usb ") for name in stats):
            ahead = stats.get("usb in ahead")
            p.usb_in = UsbStream(
                packets=get("usb in packets").sum,
                frames=get("usb in frames").sum,
                stops=get("usb in stops").sum,
                ahead=None if ahead is None else (ahead.min, ahead.max),
            )
            p.usb_out = UsbStream(frames=get("usb out frames").sum)
            p.usb_interrupt_us = get("usb interrupt us").sum
        return p

    @property
    def usb_interrupt_share(self) -> float | None:
        """The USB interrupt's time over the real time the rendered frames last."""
        if self.usb_interrupt_us is None or not self.frames:
            return None
        return (self.usb_interrupt_us / 1e6) / (self.frames / SAMPLE_RATE)

    @property
    def usb_lost_frames(self) -> int | None:
        """Frames sent to the host less those that came from it (see the module docstring)."""
        if self.usb_in is None or self.usb_out is None:
            return None
        return self.usb_in.frames - self.usb_out.frames

    @property
    def load(self) -> float:
        """Render time over the real time the rendered frames last."""
        return (self.us / 1e6) / (self.frames / SAMPLE_RATE) if self.frames else 0.0

    @property
    def us_per_render(self) -> float:
        return self.us / self.renders if self.renders else 0.0

    @property
    def frames_per_render(self) -> float:
        return self.frames / self.renders if self.renders else 0.0


def parse(events) -> dict[str, Phase]:
    """Each phase's figures: the `audio_timing` stats between its STREAM-BENCH-PHASE-START and its STREAM-BENCH-PHASE."""
    phases: dict[str, Phase] = {}
    stats: dict[str, Stat] | None = None
    for event in events:
        name = deluge_events.event_name(event)
        if name == "STREAM-BENCH-PHASE-START":
            stats = {}
        elif name == "STREAM-BENCH-PHASE" and stats is not None:
            phases[event["fields"]["phase"]] = Phase.of(stats)
            stats = None
        elif (
            stats is not None
            and event.get("kind") == "stat"
            and event.get("channel") == CHANNEL
        ):
            stats.setdefault(event["text"], Stat()).add(event["fields"])
    return phases


def overhead(small: Phase, large: Phase) -> tuple[float, float]:
    """(fixed µs per render, µs per frame) from the mean render at two sizes."""
    per_frame = (large.us_per_render - small.us_per_render) / (
        large.frames_per_render - small.frames_per_render
    )
    return small.us_per_render - per_frame * small.frames_per_render, per_frame


def read(path: str) -> dict[str, Phase]:
    return parse(deluge_events.read_events(path))


def cell(v: int | None) -> str:
    return "-" if v is None else str(v)


def row(capture: str, name: str, p: Phase) -> str:
    """One phase's row of the report."""
    usb_in, usb_out = p.usb_in, p.usb_out
    cells = [
        capture,
        name,
        f"{p.load:.0%}",
        str(p.renders),
        f"{p.frames_per_render:.1f}",
        f"{p.us_per_render:.0f}",
        str(p.max_us),
        cell(p.min_queued),
        str(p.max_late_frames),
        str(p.overruns),
        str(p.max_wake_late_us),
        str(p.drive_overruns),
        "-" if usb_in is None else str(usb_in.frames),
        "-" if usb_out is None else str(usb_out.frames),
        cell(p.usb_lost_frames),
        "-" if p.usb_interrupt_share is None else f"{p.usb_interrupt_share:.1%}",
        "-" if usb_in is None else str(usb_in.stops),
        "-"
        if usb_in is None or usb_in.ahead is None
        else f"{usb_in.ahead[0]}..{usb_in.ahead[1]}",
    ]
    return f"| {' | '.join(cells)} |"


HEADERS = [
    "capture",
    "phase",
    "load",
    "renders",
    "frames/render",
    "µs/render",
    "worst µs",
    "min queued",
    "max late frames",
    "overruns",
    "max wake late µs",
    "drive overruns",
    "in frames",
    "out frames",
    "lost frames",
    "usb irq",
    "in stops",
    "in queued",
]


def report(paths: list[str]) -> None:
    print(f"| {' | '.join(HEADERS)} |")
    print("|---|---|" + "---:|" * (len(HEADERS) - 2))
    for path in paths:
        for name, p in read(path).items():
            print(row(Path(path).parent.name, name, p))


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = ap.add_subparsers(dest="command", required=True)
    r = sub.add_parser("report")
    r.add_argument("captures", nargs="+")
    o = sub.add_parser("overhead")
    o.add_argument("--small", required=True)
    o.add_argument("--large", required=True)
    o.add_argument("--phase", default="steady")
    args = ap.parse_args(argv)
    try:
        if args.command == "report":
            report(args.captures)
            return 0
        fixed, per_frame = overhead(
            read(args.small)[args.phase], read(args.large)[args.phase]
        )
    except (OSError, ValueError) as exc:
        print(f"audio_timing: {exc}", file=sys.stderr)
        return 2
    print(
        f"phase {args.phase}: {fixed:.0f} µs per render + {per_frame:.2f} µs per frame"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
