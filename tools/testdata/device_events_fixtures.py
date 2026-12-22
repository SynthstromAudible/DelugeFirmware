# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Device events as the decoder's --json prints them (tools/deluge-events), for the tools' tests: each builder gives
the keys, `display` included, that a capture of the device would."""

from __future__ import annotations

import re

NAME = re.compile(r"[A-Z][A-Z0-9-]+$")


def _text(value) -> str:
    if isinstance(value, bool):
        return "true" if value else "false"
    return str(value)


def log_event(
    name: str, /, t: float = 0.0, level: str = "info", channel: str = "bench", **fields
) -> dict:
    """A site's event; its text is `name` and the fields as `key=value`, in order."""
    text = " ".join([name, *(f"{k}={_text(v)}" for k, v in fields.items())])
    return {
        "t": t,
        "kind": "log",
        "site": 16,
        "channel": channel,
        "level": level,
        "event": name,
        "text": text,
        "fields": dict(fields),
        "display": f"{t:.6f} {level.upper():<5} [{channel}] {text}",
    }


def rust_event(
    message: str, t: float = 0.0, level: str = "info", target: str = "deluge"
) -> dict:
    """A Rust `log` record's event; it is named when its message's first word is a name."""
    event = {"t": t, "kind": "rust-log", "level": level}
    first = message.split(" ", 1)[0]
    if NAME.match(first):
        event["event"] = first
    event |= {
        "target": target,
        "line": 1,
        "text": message,
        "display": f"{level.upper():<5} [{target}] {message}",
    }
    return event


def text_event(text: str, t: float = 0.0) -> dict:
    """A line of text the device wrote."""
    return {"t": t, "kind": "text", "text": text, "display": text}


def panic_event(message: str, t: float = 0.0) -> dict:
    """A panic's event."""
    return {"t": t, "kind": "panic", "text": message, "display": f"PANIC: {message}"}


def stat_event(
    name: str,
    /,
    count: int,
    min: int,
    max: int,
    sum: int,
    t: float = 0.0,
    channel: str = "audio_timing",
) -> dict:
    """A stat's report as deluge-events writes it: its name, its text (the name and its figures), and its samples'
    count, min, max and sum."""
    mean = sum // count if count else 0
    return {
        "t": t,
        "kind": "stat",
        "site": 16,
        "name": name,
        "channel": channel,
        "level": "trace",
        "text": f"{name} count={count} min={min} max={max} mean={mean}",
        "fields": {"count": count, "min": min, "max": max, "sum": sum},
    }


def sb(name: str, /, t: float = 0.0, level: str = "info", **fields) -> dict:
    """A stream bench event (channel stream_bench)."""
    return log_event(name, t=t, level=level, channel="stream_bench", **fields)


def hist(
    phase: str, metric: str, unit: str, n: int, mean: int, max: int, buckets: list[int]
) -> list[dict]:
    """A stream bench histogram as the device reports it: its STREAM-BENCH-HIST, then a STREAM-BENCH-BUCKET for each
    bucket that counted anything."""
    head = sb(
        "STREAM-BENCH-HIST",
        phase=phase,
        metric=metric,
        unit=unit,
        n=n,
        mean=mean,
        max=max,
    )
    return [head] + [
        sb("STREAM-BENCH-BUCKET", phase=phase, metric=metric, i=i, count=c)
        for i, c in enumerate(buckets)
        if c
    ]
