#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Checks tools/device_events.py against the sources: every declared event is a site (`"NAME …"_f` in C++) or a Rust
log message (a string literal starting `NAME`), and each C++ format of it names every required field and no field the
declaration leaves out.

Usage: tools/check_device_events.py   (exit 0, or 1 with each problem on stderr)
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

import device_events

REPO = Path(__file__).resolve().parent.parent
LITERAL = r'"(?:[^"\\\n]|\\.)*"'
# A format: one or more adjacent string literals, then the `_f` suffix.
FORMAT = re.compile(rf"((?:{LITERAL}\s*)+)_f\b")
PIECE = re.compile(LITERAL)
PLACEHOLDER = re.compile(r"\{\{|\}\}|\{([A-Za-z_]\w*)?(?::[^}]*)?\}")


def formats_in(text: str) -> list[str]:
    """Every `"…"_f` format in @p text, adjacent literals joined."""
    return [
        "".join(p[1:-1] for p in PIECE.findall(m.group(1)))
        for m in FORMAT.finditer(text)
    ]


def placeholders(fmt: str) -> list[str]:
    """The named placeholders of @p fmt, in order; `{{` and `}}` are text."""
    return [m.group(1) for m in PLACEHOLDER.finditer(fmt) if m.group(1)]


def problems(
    events: dict[str, device_events.Event],
    cpp_sources: dict[str, str],
    rust_sources: dict[str, str],
) -> list[str]:
    """What in the sources breaks @p events, one line per problem."""
    found: list[str] = []
    formats = [
        (path, f) for path, text in cpp_sources.items() for f in formats_in(text)
    ]
    for name, ev in sorted(events.items()):
        if ev.decoder or ev.sdk:
            continue
        if ev.rust:
            starts = re.compile(rf'"{re.escape(name)}(?:[ "])')
            if not any(starts.search(text) for text in rust_sources.values()):
                found.append(f"{name}: no Rust log message starts with it")
            continue
        mine = [(path, f) for path, f in formats if f.split(" ", 1)[0] == name]
        if not mine:
            found.append(f"{name}: no site's format starts with it")
        for path, f in mine:
            names = set(placeholders(f))
            missing = ev.required - names
            extra = names - ev.required - ev.optional
            if missing:
                found.append(f"{name} ({path}): no field {', '.join(sorted(missing))}")
            if extra:
                found.append(
                    f"{name} ({path}): field {', '.join(sorted(extra))} is not declared"
                )
    return found


def sources(suffixes: tuple[str, ...]) -> dict[str, str]:
    """The text of every file under src/ with one of @p suffixes, by its path from the repository's root."""
    return {
        str(p.relative_to(REPO)): p.read_text(errors="replace")
        for p in sorted((REPO / "src").rglob("*"))
        if p.suffix in suffixes and p.is_file()
    }


def check() -> list[str]:
    """The repository's problems."""
    return problems(
        device_events.EVENTS, sources((".cpp", ".cppm", ".h")), sources((".rs",))
    )


def main() -> int:
    found = check()
    for p in found:
        print(f"check_device_events: {p}", file=sys.stderr)
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
