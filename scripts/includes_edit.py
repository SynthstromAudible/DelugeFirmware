# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Applies the include gate's combined edits to a file, at the offsets the engine gave against the file as it stood,
then formats what changed with the pinned clang-format hook."""

from __future__ import annotations

import subprocess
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
