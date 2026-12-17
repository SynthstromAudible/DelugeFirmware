# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Applies the include gate's combined edits to a file, at the offsets the engine gave against the file as it stood,
then formats what changed with the pinned clang-format hook."""

from __future__ import annotations

import re
import subprocess
from collections import Counter
from collections.abc import Callable
from pathlib import Path

from includes_engine import Insertion, Removal


def apply(
    text: bytes, remove: tuple[Removal, ...], insert: tuple[Insertion, ...]
) -> bytes:
    """@p text with @p remove's lines deleted and @p insert's includes added; ValueError when a removal's line is no
    longer where the engine saw it."""
    for r in remove:
        if text[r.offset : r.offset + r.length].decode().rstrip("\n") != r.line:
            raise ValueError(f"{r.line!r} is no longer at byte {r.offset}")
    # Back to front, so earlier offsets stay valid. At one offset a removal goes first (an insertion there must not be
    # deleted with it), and insertions go in reverse order so that they read sorted.
    edits = [(r.offset, 1, "", r.length, b"") for r in remove] + [
        (i.offset, 0, i.header, 0, f"#include {i.header}\n".encode()) for i in insert
    ]
    edits.sort(key=lambda e: (e[0], e[1], e[2]), reverse=True)
    out = bytearray(text)
    for offset, _, _, length, new in edits:
        out[offset : offset + length] = new
    return bytes(out)


def format_files(repo: Path, rel_paths: list[str]) -> None:
    """Formats @p rel_paths with the clang-format pre-commit hook (the pinned version, not the one on PATH)."""
    if not rel_paths:
        return
    result = subprocess.run(
        ["pre-commit", "run", "clang-format", "--files", *rel_paths],
        cwd=repo,
        capture_output=True,
        text=True,
        check=False,
    )
    # 1 means the hook rewrote files, which is what was asked.
    if result.returncode not in (0, 1):
        raise RuntimeError(f"clang-format hook failed:\n{result.stdout}{result.stderr}")


# A compiler diagnostic's location and check name, around its message.
DIAGNOSTIC = re.compile(r"^.*?:\d+:\d+: (?:fatal )?error: (.*?)(?: \[[\w.-]+\])?$")
REASON_LIMIT = 110


def _message(error: str) -> str:
    match = DIAGNOSTIC.match(error)
    return (match.group(1) if match else error).strip()


def _reason(config: str, error: str) -> str:
    reason = f"{config}: {_message(error)}"
    return reason if len(reason) <= REASON_LIMIT else reason[: REASON_LIMIT - 1] + "…"


def settle(
    original: bytes,
    remove: tuple[Removal, ...],
    insert: tuple[Insertion, ...],
    errors_of: Callable[[bytes], dict[str, tuple[str, ...]]],
) -> tuple[bytes, list[tuple[Removal, str]]]:
    """@p original with @p remove and @p insert applied, except the removals it does not compile without: include-cleaner
    misses some uses (an enumerator of an opaquely declared enum, a conversion to a forward-declared base), and the
    compiler does not. @p errors_of gives a text's errors under each config that judges the file; an error @p original
    already had does not count. Each removal is tried in turn on top of the ones that held; one that breaks a
    config stays, marked keep with the error it caused. Returns the text and the removals kept, with their reasons."""
    out = apply(original, remove, insert)
    if not remove:
        return out, []
    before = {
        config: Counter(map(_message, errors))
        for config, errors in errors_of(original).items()
    }

    def broken(text: bytes) -> tuple[str, str] | None:
        """A config's first error that @p original did not have (by message: removals shift the lines)."""
        for config, errors in errors_of(text).items():
            old = Counter(before.get(config, Counter()))
            for error in errors:
                if old[_message(error)]:
                    old[_message(error)] -= 1
                else:
                    return config, error
        return None

    if broken(out) is None:
        return out, []
    removed: list[Removal] = []
    kept: list[tuple[Removal, str]] = []
    for r in remove:
        failure = broken(apply(original, (*removed, r), insert))
        if failure is None:
            removed.append(r)
        else:
            kept.append((r, _reason(*failure)))
    text = apply(original, tuple(removed), insert).decode()
    for r, reason in kept:
        include = r.line.split("//", 1)[0].rstrip()
        text = text.replace(
            r.line + "\n", f"{include} // IWYU pragma: keep — {reason}\n", 1
        )
    return text.encode(), kept
