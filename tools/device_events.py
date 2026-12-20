# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The device events the tools read, by name: each is a site whose format starts with its name (or, with `rust`, a
Rust `log` message that does), and the fields a tool reads from it. tools/check_device_events.py holds the sources to
this list, so a renamed site or field fails a gate rather than a rig run. A tool that reads a new event or field adds
it here with the site."""

from __future__ import annotations

from dataclasses import dataclass


@dataclass(frozen=True)
class Event:
    """An event: its name, the fields every site of it carries, those some sites carry, and whether it is a Rust
    message (whose text has no named fields)."""

    name: str
    required: frozenset[str]
    optional: frozenset[str] = frozenset()
    rust: bool = False


def _event(
    name: str, required: str = "", optional: str = "", rust: bool = False
) -> Event:
    return Event(name, frozenset(required.split()), frozenset(optional.split()), rust)


DECLARED: tuple[Event, ...] = (
    # The DSP bench (src/deluge/bench/app_bench.cpp, fft_cases.cpp), read by tools/dsp_bench.py.
    _event(
        "BENCH", "case n k cycles l1d_refill inst dc_stall issue_empty neon", "lanes"
    ),
    _event("BENCH-INFO", "key value"),
    _event("BENCH-DONE", "cases"),
    _event("BENCH-ERROR", "direction size"),
    _event("BENCH-PARKED", rust=True),
)

EVENTS: dict[str, Event] = {e.name: e for e in DECLARED}


def fields(event: dict, name: str) -> dict:
    """@p event's fields, once it is the event @p name."""
    if event.get("event") != name:
        raise ValueError(f"expected a {name} event, got {event.get('event')!r}")
    return event.get("fields", {})
